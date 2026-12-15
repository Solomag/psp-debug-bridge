/*
 * RemoteControl - user part (remotectrl_net.prx), loaded by remotectrl.prx.
 *
 * Connects to a saved Wi-Fi profile and serves one TCP client at a time
 * (protocol in rc_protocol.h). The frame and the button injection come from
 * the kernel part through the RemoteCtrlLib syscalls.
 */
#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <pspnet_apctl.h>
#include <psputility.h>
#include <psputility_netparam.h>
#include <pspwlan.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

#include "rc_protocol.h"

PSP_MODULE_INFO("RemoteCtrlNet", 0, 1, 0);

/* kernel part (RemoteCtrlLib.S stubs) */
int rcReadRows(int y, int n, void *dst);
int rcInput(unsigned int buttons, unsigned int ms, unsigned int analog);
int rcPowerTick(void);
int rcHome(void);
int rcExitGame(void);
int rcStatus(void);
int rcShotBegin(int half);
int rcShotRead(void *dst, int max);
int rcShotEnd(void);
int rcRun(const char *path, int kind);
int rcReboot(int mode);
int rcInfo(int *out, int n);
int rcScreen(int on);
int rcPsItem(int kind, int idx, char *out, int max);
int rcLoad(const char *path, int op);
int rcFps(int ms, int *out);
int rcHookNet(int which, void *hook, unsigned int *tramp);
int rcNetMod(int which);       /* modid of inet (0) or sceNet (1), 0 if not loaded */
int rcNetLoad(void);

#define W 480
#define H 272
#define STRIP 16
#define RELEASE_GAP_MS 70

static char g_dir[128] = "ms0:/SEPLUGINS/RemoteControl/";
static char g_log[160];
static int  g_in_game;
static int  g_partition = PSP_MEMORY_PARTITION_USER;
static char g_game[16] = "-";
static char g_ip[16] = "?";
static int  g_app_net;     /* from the kernel part: 1 = program loaded apctl, 2 = ad-hoc (log only) */
static int  g_shared;      /* the program owns the Wi-Fi: never init / connect / disconnect */
static volatile int g_leaving;  /* game or homebrew: the program is shutting the network down */
static volatile int g_idle;     /* ... and our thread holds no sockets and stays out */
static int g_hooked;            /* game or homebrew: the term hooks are on (own network too) */
static int g_core;              /* the sceNet module hooked last: one we never hooked may hold an init we never saw */
static volatile int g_load_pending; /* our module load timed out and goes on (across a step aside too) */
static int g_own_first;         /* game or homebrew: the network was ours at start */

static struct {
    int wifi;          /* profile number, 0 = first saved one */
    int port;
    int priority;
    int net_priority;
    int pool_kb;
    char ssid[33];     /* pick the profile with this SSID (or profile name) */
} cfg = { 0, RC_TCP_PORT, 0x30, 0x30, 64, "" };

/* ------------------------------------------------------------------ */

static void log_msg(const char *f, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(line, sizeof(line) - 2, f, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(line) - 3) n = sizeof(line) - 3;
    line[n++] = '\r';
    line[n++] = '\n';
    SceUID fd = sceIoOpen(g_log, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, "[n] ", 4);
        sceIoWrite(fd, line, n);
        sceIoClose(fd);
    }
}

static void read_config(void)
{
    static char buf[4096];   /* the shipped ini is ~1.4 KB with comments */
    char path[160];
    snprintf(path, sizeof(path), "%sremotectrl.ini", g_dir);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) return;
    int n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (n <= 0) return;
    buf[n] = 0;
    char *line = buf;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (line[0] != '#' && eq) {
            *eq = 0;
            int v = atoi(eq + 1);
            if (!strcmp(line, "ssid")) {
                char *e = eq + 1;
                int k = 0;
                while (e[k] && e[k] != '\r' && k < 32) { cfg.ssid[k] = e[k]; k++; }
                cfg.ssid[k] = 0;
            }
            else if (!strcmp(line, "wifi")) cfg.wifi = v;
            else if (!strcmp(line, "port") && v > 0) cfg.port = v;
            else if (!strcmp(line, "priority") && v > 0) cfg.priority = v;
            else if (!strcmp(line, "net_priority") && v > 0) cfg.net_priority = v;
            else if (!strcmp(line, "pool_kb") && v >= 64) cfg.pool_kb = v;
        }
        line = next;
    }
}

static void read_game_id(void)
{
    SceUID fd = sceIoOpen("disc0:/UMD_DATA.BIN", PSP_O_RDONLY, 0);
    if (fd < 0) return;
    char id[11] = {0};
    if (sceIoRead(fd, id, 10) == 10) {
        int i;
        for (i = 0; i < 10 && id[i] && id[i] != '|'; i++) g_game[i] = id[i];
        g_game[i] = 0;
    }
    sceIoClose(fd);
}

/* ------------------------------------------------------------------ */
/* Wi-Fi                                                               */
/* ------------------------------------------------------------------ */

/* apctl state, or -1 if apctl is not initialized (by us or the program) */
static int net_state(void)
{
    int st = 0;
    return sceNetApctlGetState(&st) == 0 ? st : -1;
}

static int wifi_up(void)
{
    return net_state() == PSP_NET_APCTL_STATE_GOT_IP;
}

static void read_ip(void)
{
    SceNetApctlInfo info;
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info) == 0) {
        strncpy(g_ip, info.ip, sizeof(g_ip) - 1);
        g_ip[sizeof(g_ip) - 1] = 0;
    }
}

/*
 * Game or homebrew (shared, or own with the hooks on): is the connection
 * still up? While a program uses apctl, GetState from our thread mostly fails
 * (80410005 under ARK's FTP) although the link is fine: a failed call tells
 * nothing. Only a state
 * read as other than GOT_IP counts as gone; when the program shuts its
 * network down, our socket calls fail as well (see the callers).
 */
static int shared_up(void)
{
    static int logged;
    int st = 0, r = sceNetApctlGetState(&st);
    if (r == 0)
        return st == PSP_NET_APCTL_STATE_GOT_IP;
    if (!logged) { log_msg("wifi: GetState %08X (ignored)", r); logged = 1; }
    return 1;
}

/*
 * Game or homebrew: when the program shuts the network down (apctl, inet or
 * net term) and maybe unloads the modules, our sockets must be closed and our
 * thread out of that code first: closing them under us froze the PSP. That
 * holds for the program's own network (shared), also the one it brought up
 * after ours was handed over to it (ARK's FTP, see hk_net_init), and for
 * ours. The kernel part patches the
 * three term functions to jump here; the program's thread waits until ours
 * lets go, then runs the real function through the trampoline (the 2 moved
 * instructions and a jump back).
 */
static unsigned int g_tramp[4][4] __attribute__((aligned(16)));
static volatile int g_net_mine; /* our own sceNetInit is in force (no term since) */
static volatile int g_net_prog; /* a program's own sceNetInit is in force (no term since) */
static SceUID g_rc_thid;        /* our server thread (its sceNetInit is not the program's) */
static volatile int g_terms;    /* term calls seen by the hooks */
static volatile int g_term_waits;   /* program term calls in progress (let_go .. term_done) */
static volatile int g_term_running; /* ... of them past let_go: the real term runs */
static volatile int g_ho_gen;       /* counts the asks: a failure belongs to one */
static volatile int g_ho_failed;    /* the ask (g_ho_gen) whose hand_over could not shut ours down */
static volatile int g_handover; /* a program's sceNetInit waits for our network to go down: */
#define HO_ASKED 1              /* ... asked */
#define HO_TAKEN 2              /* ... our thread is shutting ours down */
static SceUID g_ho_sema = -1;
static int g_hook_ok[4];        /* hook i is on: its trampoline holds the real function */

static void let_go(void)
{
    int t;
    if (g_ho_sema >= 0) sceKernelWaitSema(g_ho_sema, 1, NULL);   /* program threads may race here */
    g_term_waits++;
    g_terms++;
    g_leaving = 1;
    if (g_ho_sema >= 0) sceKernelSignalSema(g_ho_sema, 1);
    /* up to 12 s: a command in progress (fps takes up to 10 s) ends first;
     * a hand-over asked or in progress (our own terms) ends first in any case */
    for (;;) {
        for (t = 0; (t < 1200 && !g_idle) || g_handover; t++)
            sceKernelDelayThread(10 * 1000);
        if (g_ho_sema < 0) break;
        sceKernelWaitSema(g_ho_sema, 1, NULL);
        if (!g_handover) { g_term_running++; sceKernelSignalSema(g_ho_sema, 1); break; }
        sceKernelSignalSema(g_ho_sema, 1);   /* a hand-over was asked meanwhile: it goes first */
    }
}
/* the real term has run: a program's init waiting after a hand-over may go on */
static int term_done(int r)
{
    if (g_ho_sema >= 0) sceKernelWaitSema(g_ho_sema, 1, NULL);
    g_term_waits--;
    if (g_term_running > 0) g_term_running--;
    if (g_ho_sema >= 0) sceKernelSignalSema(g_ho_sema, 1);
    return r;
}
static int hk_apctl_term(void) { let_go(); return term_done(((int (*)(void))g_tramp[0])()); }
static int hk_inet_term(void)  { let_go(); return term_done(((int (*)(void))g_tramp[1])()); }
static int hk_net_term(void)
{
    let_go();
    g_net_mine = 0;
    g_net_prog = 0;
    return term_done(((int (*)(void))g_tramp[2])());
}

/*
 * A second sceNetInit does not fail: it succeeded (0) for a program started
 * on top of our network and reset the stack under our sockets, and the PSP
 * died seconds later. So a program that brings its network up while ours is
 * up (ARK's FTP, a game's online mode) gets it handed over: our thread closes
 * its sockets and shuts our network down (the hand_over below), then the
 * program's init runs on a clean stack and the network is the program's
 * (shared) until it terms it; then ours comes up again. Should that not
 * happen within 15 s, refuse as inet and apctl do themselves: already
 * initialized. A second program thread that finds a hand-over asked waits
 * for it (up to 30 s); if that ask was withdrawn, it asks once more.
 */
#define NET_ERR_ALREADY_INIT 0x80410001
/*
 * sceNetInit of anyone (the program's or ours), one at a time: a second init
 * succeeds and resets the stack, so it never runs over one in force; a
 * program's waits for the hand-over first, and is refused only if that fails.
 */
static SceUID g_init_sema = -1;

/* g_handover from -> to, if it is still from: the program's thread and ours both change it */
static int ho_swap(int from, int to)
{
    int ok;
    sceKernelWaitSema(g_ho_sema, 1, NULL);
    ok = g_handover == from;
    if (ok) g_handover = to;
    sceKernelSignalSema(g_ho_sema, 1);
    return ok;
}

static volatile int g_init_pending;  /* handed over: the program's init has not run yet */
static volatile int g_ho_terms;      /* g_terms when the hand-over was asked */

/* ask for the hand-over, if nobody has: with the term count and the wake-up, in one go */
static int ho_ask(void)
{
    int ok;
    sceKernelWaitSema(g_ho_sema, 1, NULL);
    ok = g_handover == 0;
    if (ok) { g_handover = HO_ASKED; g_ho_terms = g_terms; g_leaving = 1; g_ho_gen++; }
    sceKernelSignalSema(g_ho_sema, 1);
    return ok;
}

/* withdraw the ask, if our thread has not taken it; keep the wake-up if a term came */
static int ho_cancel(void)
{
    int ok;
    sceKernelWaitSema(g_ho_sema, 1, NULL);
    ok = g_handover == HO_ASKED;
    if (ok) {
        g_handover = 0;
        if (g_terms == g_ho_terms && !g_term_waits) g_leaving = 0;
    }
    sceKernelSignalSema(g_ho_sema, 1);
    return ok;
}

static int hk_net_init(int pool, int cprio, int cstack, int iprio, int istack)
{
    int ours = sceKernelGetThreadId() == g_rc_thid, r, t, handed = 0, tries = 0, timed_out = 0, quiet, gen;
again:
    if (!ours && !timed_out && g_net_mine && g_own_first && g_ho_sema >= 0 && tries++ < 2) {
        int asked = ho_ask();
        gen = g_ho_gen;             /* ours, or the one asked already */
        if (!asked) {
            /* another thread of the program asked already: wait for that hand-over */
            for (t = 0; g_handover && t < 3000; t++)
                sceKernelDelayThread(10 * 1000);
        } else {
            log_msg("a program brings its own network up: handing ours over");
            /* our thread ends a command first (fps takes up to 10 s), then shuts ours down;
             * once it has begun, wait for it to end (a few seconds) */
            for (t = 0; g_handover; t++) {
                if (t >= 1500 && ho_cancel()) {
                    timed_out = 1;
                    log_msg("hand over: timed out");
                    break;
                }
                sceKernelDelayThread(10 * 1000);
            }
        }
        if (g_ho_failed == gen) timed_out = 1;   /* that hand-over failed: refused below */
        handed = !g_net_mine;
        /* terms the program called before (other threads, held in let_go)
         * run to their end first, on our stack already shut down, not after
         * this init; quiet for 100 ms, so a thread's next term call is not
         * cut off between two */
        for (t = 0, quiet = 0; handed && quiet < 10 && t < 1200; t++) {
            quiet = g_term_waits ? 0 : quiet + 1;
            sceKernelDelayThread(10 * 1000);
        }
    }
    if (g_init_sema >= 0) sceKernelWaitSema(g_init_sema, 1, NULL);
    if (!ours && !timed_out && g_net_mine && g_own_first && g_ho_sema >= 0 && tries < 2) {
        /* our own init ran meanwhile (we waited for it): hand that one over */
        if (g_init_sema >= 0) sceKernelSignalSema(g_init_sema, 1);
        goto again;
    }
    if (ours ? g_net_prog : g_net_mine) {
        if (!ours) { g_init_pending = 0; log_msg("a program's sceNetInit refused: the network is ours"); }
        r = (int)NET_ERR_ALREADY_INIT;
    } else {
        r = ((int (*)(int, int, int, int, int))g_tramp[3])(pool, cprio, cstack, iprio, istack);
        if (!ours) g_init_pending = 0;
        if (r == 0) { if (ours) g_net_mine = 1; else g_net_prog = 1; }
        else if (handed) {
            /* nothing of the program's is up: wait_shared brings ours up again */
            g_net_prog = 0;
            log_msg("the program's sceNetInit failed after the hand over: %08X", r);
        }
    }
    if (g_init_sema >= 0) sceKernelSignalSema(g_init_sema, 1);
    return r;
}

/* Returns 0 while a function is missing (a program may still be loading its modules), else 1 */
static int install_hooks(void)
{
    static void *const h[4] = { (void *)hk_apctl_term, (void *)hk_inet_term, (void *)hk_net_term,
                                (void *)hk_net_init };
    static int done_for;                /* the inet module hooked last: a kept one keeps its hooks */
    int i, m = rcNetMod(0), ok = 1;
    if (g_hooked && m > 0 && m == done_for) return 1;
    if (g_init_sema < 0) g_init_sema = sceKernelCreateSema("rc_netinit", 0, 1, 1, NULL);
    if (g_ho_sema < 0) g_ho_sema = sceKernelCreateSema("rc_handover", 0, 1, 1, NULL);
    for (i = 0; i < 4; i++) {
        int r = rcHookNet(i, h[i], g_tramp[i]);
        g_hook_ok[i] = r == 0 || r == 1;
        if (r == -2) ok = 0;            /* not found: try again */
    }
    g_hooked = 1;
    done_for = ok ? m : 0;
    if (ok) g_core = rcNetMod(1);
    return ok;
}

/* sleep ms, but return early (1) once the program starts shutting the network down */
static int nap(int ms)
{
    for (; ms > 0 && !g_leaving; ms -= 100)
        sceKernelDelayThread((ms < 100 ? ms : 100) * 1000);
    return g_leaving;
}

#define ASIDE_KEPT   0   /* the modules stayed loaded (20 s quiet) */
#define ASIDE_ANEW   1   /* the program loaded them anew */
#define ASIDE_GONE   2   /* ours at start: unloaded and not back within 30 s */

/*
 * Our sockets are closed: tell the waiting hook, then touch nothing of the
 * network while the program terms and maybe unloads it. Resume when the
 * modules are loaded anew, or after 20 s when the program keeps them. When
 * the network was ours at start, modules unloaded for 30 s are not coming
 * back: the caller loads them itself (on a network that was the program's
 * from the start they are its business). A hand-over asked meanwhile ends it
 * within a pass (1-3 s); the caller hands over next.
 */
static int step_aside(void)
{
    int uid = rcNetMod(0), t, gone = 0, res = ASIDE_KEPT;
    log_msg("program shuts the network down: sockets closed, waiting");
    g_idle = 1;
    int last;                   /* term calls counted before this pass: a later one means step aside again */
    for (t = 0; ; t++) {
        last = g_terms;
        if (g_handover == HO_ASKED) break;  /* the program brings its network up: the caller hands ours over */
        sceKernelDelayThread(1000 * 1000);
        int m = rcNetMod(0);
        if (m == 0) {                                /* unloaded: wait for it to come back */
            uid = 0;
            /* nothing is initialized any more, unless sceNet stays (ad-hoc needs no inet) */
            if (!rcNetMod(1)) g_net_mine = g_net_prog = 0;
            if (g_own_first && ++gone >= 30) { res = ASIDE_GONE; break; }
            continue;
        }
        gone = 0;
        if (m != uid && g_load_pending) {
            /* our own late load, not the program's: it is the one to expect from now on */
            uid = m;
            g_load_pending = 0;
            continue;
        }
        if (m != uid) {
            /* loaded anew; a term call while we wait means it is going away again */
            int seen = g_terms;
            sceKernelDelayThread(2 * 1000 * 1000);
            if (g_terms != seen) { uid = m; continue; }
            last = g_terms;
            res = ASIDE_ANEW;
            break;
        }
        if (t >= 20) break;
    }
    log_msg("network modules: %s (free %u KB, max %u KB)", res == ASIDE_ANEW ? "loaded again" : res == ASIDE_GONE ? "unloaded" : "kept",
            (unsigned)(sceKernelTotalFreeMemSize() / 1024), (unsigned)(sceKernelMaxFreeMemSize() / 1024));
    g_idle = 0;                 /* a term from now on waits for us */
    g_leaving = 0;
    if (g_terms != last || g_handover == HO_ASKED) g_leaving = 1;   /* one came while we decided: step aside again */
    return res;
}

/*
 * Our own network: init the stack (at start, and again after a program termed
 * it). At start a failed sceNetInit ("already initialized" when the system
 * did it) still goes on with inet and apctl, as before 1.6.
 */
static int own_init(int start)
{
    if (g_net_mine) {
        /* the program termed only apctl / inet: sceNet is still ours (a second init would reset it) */
        log_msg("sceNetInit: still ours");
        log_msg("sceNetInetInit %08X", sceNetInetInit());
        log_msg("sceNetApctlInit %08X", sceNetApctlInit(0x1800, 48));
        return 0;
    }
    int r = sceNetInit((g_in_game ? 48 : cfg.pool_kb) * 1024, cfg.net_priority, 0x1000, cfg.net_priority, 0x1000);
    log_msg("sceNetInit %08X", r);
    if (r < 0 && !start) return r;
    g_net_mine = r >= 0;
    log_msg("sceNetInetInit %08X", sceNetInetInit());
    log_msg("sceNetApctlInit %08X", sceNetApctlInit(0x1800, 48));
    return r < 0 ? r : 0;
}

/*
 * Network ours at start (game or homebrew), after the program shut it down
 * (its term ends ours too; or it shut down the network it brought up itself
 * meanwhile). If the program brought the modules back itself, the network
 * is its own now: shared; so if it initialized the network while we waited
 * (seen by the init hook). Otherwise load what is missing and init ours
 * again (own); an init that fails while apctl answers means the program
 * holds it: shared as well.
 */
/* the network is the program's now: never init over it until it terms or unloads it */
static void go_shared(const char *why)
{
    g_shared = 1;
    g_net_mine = 0;
    g_net_prog = 1;     /* its init may have run on modules not hooked yet */
    log_msg("%s: shared mode", why);
}
static void own_restart(int aside)
{
    if (aside != ASIDE_KEPT) g_net_mine = 0;   /* new modules: nothing of ours is initialized */
    if (aside == ASIDE_ANEW) { go_shared("the program brought the network up itself"); return; }
    /* the inet module we expect: the one the program termed, then the one we load */
    int tries, expect = aside == ASIDE_KEPT ? rcNetMod(0) : 0;
    for (tries = 0; ; tries++) {
        if (tries == 3) log_msg("own network: init keeps failing, trying every 30 s");
        int m = rcNetMod(0);
        /* while our own load is still going on, a new module is ours: rcNetLoad tells */
        if (g_net_prog || (!g_load_pending && m && m != expect)) {
            /* the program initialized the network, or loaded the modules, while we waited (a second init resets it) */
            go_shared("the program brought the network up itself");
            return;
        }
        if (g_leaving) return;
        int c = rcNetMod(1);
        if (!g_load_pending && c && c != g_core) {
            /* a sceNet we never hooked: the program's (ad-hoc), its init unseen */
            go_shared("the program loaded the network itself");
            return;
        }
        int n = rcNetLoad();
        if (n == RC_NETLOAD_PROGRAM) { go_shared("the program brings the network up itself"); return; }
        g_load_pending = n == RC_NETLOAD_TIMEOUT;
        if (g_load_pending) {
            /* still loading: the next rcNetLoad waits for it (and gives its result); touch nothing meanwhile */
            if (g_leaving) return;
            continue;
        }
        if (n > 0) g_net_mine = 0;
        expect = rcNetMod(0);
        install_hooks();                /* before our init: the modules may be new ones */
        if (g_leaving) return;
        if (own_init(0) == 0) {
            g_shared = 0;
            log_msg("own network: init again (free %u KB, max %u KB)",
                    (unsigned)(sceKernelTotalFreeMemSize() / 1024), (unsigned)(sceKernelMaxFreeMemSize() / 1024));
            return;
        }
        if (net_state() >= 0) { go_shared("the program holds the network now"); return; }
        if (nap(tries < 3 ? 5000 : 30000)) return;   /* the caller steps aside again */
    }
}

/*
 * A program's sceNetInit waits (hk_net_init): our sockets are closed; shut
 * our network down through the real term functions (not the hooks: those
 * wait for us), then the network is the program's until it terms it.
 */
static void hand_over(void)
{
    /* in the order of the hooks (g_tramp 0..2) */
    static int (*const plain[3])(void) = { sceNetApctlTerm, sceNetInetTerm, sceNetTerm };
    int i, t, r = 0;
    /* a program term already running (another thread) ends first: never two
     * terms of one module at once; new ones wait in let_go (g_handover) */
    for (t = 0; g_term_running && t < 1000; t++)
        sceKernelDelayThread(10 * 1000);
    if (g_net_mine) {
        sceNetApctlDisconnect();
        for (t = 0; t < 30 && net_state() > 0; t++)
            sceKernelDelayThread(100 * 1000);
        for (i = 0; i < 3; i++) {
            r = g_hook_ok[i] ? ((int (*)(void))g_tramp[i])() : plain[i]();
            if (i == 2 && r < 0) {
                sceKernelDelayThread(500 * 1000);
                r = g_hook_ok[i] ? ((int (*)(void))g_tramp[i])() : plain[i]();
            }
            log_msg("hand over: term %d %08X", i, r);
        }
    }
    if (r < 0) {
        /* sceNet still up: the program's init would reset it. Refuse it, as
         * before; ours comes up again after a step aside (own_restart) */
        log_msg("hand over: failed, the program is refused");
        sceKernelWaitSema(g_ho_sema, 1, NULL);
        g_ho_failed = g_ho_gen;
        g_leaving = 1;
        g_handover = 0;
        sceKernelSignalSema(g_ho_sema, 1);
        return;
    }
    log_msg("hand over: free %u KB, max %u KB", (unsigned)(sceKernelTotalFreeMemSize() / 1024),
            (unsigned)(sceKernelMaxFreeMemSize() / 1024));
    go_shared("network handed over to the program");
    g_init_pending = 1;
    /* a term since the ask, or one still waiting (let_go): step aside for it */
    sceKernelWaitSema(g_ho_sema, 1, NULL);
    g_leaving = g_terms != g_ho_terms || g_term_waits;
    g_handover = 0;             /* the program's init goes on (after g_net_mine = 0) */
    sceKernelSignalSema(g_ho_sema, 1);
}

/*
 * Shared network: the program brings Wi-Fi up and down itself. Wait for its
 * access point connection; touch nothing (no init, connect or disconnect).
 */
static void wait_shared(void)
{
    int last = -2, hooked = 0, hook_tries = 0, pending = 0;
    for (;;) {
        if (g_leaving) {
            if (g_own_first) return;    /* the caller steps aside and inits ours again */
            step_aside(); last = -2; hooked = hook_tries = 0; continue;
        }
        if (g_own_first && g_init_pending && ++pending >= 10) {
            /* handed over, but the program's init never came (its thread gone): ours again */
            log_msg("hand over: the program's init never came");
            g_init_pending = 0;
            g_net_prog = 0;
        }
        if (!g_init_pending) pending = 0;
        if (g_own_first && !g_net_prog) {
            /* handed over, and the program's init failed: nothing to wait for, ours again */
            g_leaving = 1;
            return;
        }
        if (g_own_first && rcNetMod(0) == 0 && rcNetMod(1) == 0) {
            /* the program unloaded its modules without a term: step aside, then ours again
             * (sceNet alone stays for ad-hoc: still the program's) */
            g_leaving = 1;
            return;
        }
        /* hook before the program connects: it may give up and shut down first;
         * again until the program has loaded all (a missing one may never come: 30 tries) */
        if (!hooked) hooked = install_hooks() || ++hook_tries >= 30;
        int st = net_state();
        if (st != last) { log_msg("shared wifi: state %d", st); last = st; }
        if (st == PSP_NET_APCTL_STATE_GOT_IP) {
            read_ip();
            log_msg("shared wifi: up, ip %s", g_ip);
            return;
        }
        sceKernelDelayThread(1000 * 1000);
    }
}

static int pick_profile(void)
{
    int i, first = 0;
    if (cfg.wifi > 0) return cfg.wifi;
    for (i = 1; i <= 10; i++) {
        if (sceUtilityCheckNetParam(i) != 0) continue;
        netData ssid, name;
        memset(&ssid, 0, sizeof(ssid));
        memset(&name, 0, sizeof(name));
        sceUtilityGetNetParam(i, PSP_NETPARAM_SSID, &ssid);
        sceUtilityGetNetParam(i, PSP_NETPARAM_NAME, &name);
        log_msg("wifi: profile %d \"%s\" ssid \"%s\"", i, name.asString, ssid.asString);
        if (!first) first = i;
        if (cfg.ssid[0] && (!strcmp(ssid.asString, cfg.ssid) || !strcmp(name.asString, cfg.ssid)))
            return i;
    }
    return first ? first : 1;
}

/* 0 = up, < 0 = failed; on a program's term call it stops at once (no disconnect) */
static int wifi_connect(void)
{
    int prof = pick_profile();
    netData name;
    memset(&name, 0, sizeof(name));
    sceUtilityGetNetParam(prof, PSP_NETPARAM_NAME, &name);
    log_msg("wifi: connecting profile %d \"%s\"", prof, name.asString);
    int r = sceNetApctlConnect(prof);
    if (r < 0) {
        log_msg("wifi: connect -> %08X", r);
        return r;
    }
    int t, last = -1, seen_busy = 0;
    for (t = 0; t < 60 * 20; t++) {           /* 60 s */
        int st = 0;
        if (g_leaving) return -1;
        if (sceNetApctlGetState(&st) < 0) {
            /* under a program GetState may fail although the link is up: leave it alone */
            if (g_hooked) { log_msg("wifi: state unknown"); return -1; }
            break;
        }
        if (st != last) { log_msg("wifi: state %d", st); last = st; }
        if (st == PSP_NET_APCTL_STATE_GOT_IP) {
            read_ip();
            log_msg("wifi: up, ip %s", g_ip);
            return 0;
        }
        if (st != 0) seen_busy = 1;
        else if (seen_busy) break;             /* went back to disconnected */
        sceKernelDelayThread(50 * 1000);
    }
    log_msg("wifi: failed");
    sceNetApctlDisconnect();
    return -1;
}

/* returns when up, or at once when a program starts shutting the network down */
static void wifi_ensure(void)
{
    /* with a program on our link (hooks on) a failed GetState is not "down" */
    while (!g_leaving && !(g_hooked ? shared_up() : wifi_up())) {
        while (!sceWlanGetSwitchState())
            if (nap(2000)) return;
        if (wifi_connect() == 0) return;
        /* the first try right after a homebrew starts often fails: retry soon */
        nap(3000);
    }
}

/* ------------------------------------------------------------------ */
/* socket helpers                                                      */
/* ------------------------------------------------------------------ */

/* 1 = ready, 0 = timeout, < 0 = error or the program takes the network down */
static int wait_fd(int s, short ev, int ms)
{
    for (;;) {
        if (g_leaving) return -1;
        int step = (g_hooked && ms > 200) ? 200 : ms;
        SceNetInetPollfd p;
        p.fd = s; p.events = ev; p.revents = 0;
        int r = sceNetInetPoll(&p, 1, step);
        if (r < 0) return r;
        if (r > 0) return (p.revents & (ev | SCE_NET_INET_POLLHUP | SCE_NET_INET_POLLERR)) ? 1 : 0;
        ms -= step;
        if (ms <= 0) return 0;
    }
}

static int send_all(int s, const void *buf, int len)
{
    const char *p = buf;
    while (len > 0) {
        if (wait_fd(s, SCE_NET_INET_POLLOUT, 15000) <= 0) return -1;
        int n = (int)sceNetInetSend(s, p, len, 0);
        if (n <= 0) return -1;
        p += n; len -= n;
    }
    return 0;
}

static int recv_all(int s, void *buf, int len, int timeout_ms)
{
    char *p = buf;
    while (len > 0) {
        if (wait_fd(s, SCE_NET_INET_POLLIN, timeout_ms) <= 0) return -1;
        int n = (int)sceNetInetRecv(s, p, len, 0);
        if (n <= 0) return -1;
        p += n; len -= n;
    }
    return 0;
}

static int send_resp(int s, int status, unsigned int len)
{
    rc_resp r = { RC_RESP_MAGIC, status, len };
    return send_all(s, &r, sizeof(r));
}

static int send_chunk(int s, const void *data, unsigned int n)
{
    if (send_all(s, &n, 4) < 0) return -1;
    return n ? send_all(s, data, n) : 0;
}

/* ------------------------------------------------------------------ */
/* commands                                                            */
/* ------------------------------------------------------------------ */

static const char *mode_name(void)
{
    return g_in_game == 2 ? "homebrew" : g_in_game ? "game" : "xmb";
}

static int info_text(char *buf, int max)
{
    int st = rcStatus();
    return snprintf(buf, max, "RemoteControl %s mode=%s game=%s ip=%s net=%s hooks=%d vsh=%d part=%d free=%uKB",
                    RC_VERSION, mode_name(), g_game, g_ip, g_shared ? "shared" : "own", st & 0xFF, (st >> 8) & 1, g_partition,
                    (unsigned)(sceKernelMaxFreeMemSize() / 1024));
}

/* the kernel module grabs and compresses the frame; we only send it */
static int cmd_shot(int s, const rc_req *q)
{
    int half = q->a == 1;
    rcPowerTick();
    int fmt = rcShotBegin(half);
    if (fmt < 0) {
        log_msg("shot: %08X", fmt);
        return send_resp(s, fmt, 0);
    }
    char buf[2048];
    int ok = send_resp(s, 0, RC_LEN_CHUNKED) == 0;
    rc_shot_hdr hdr = { half ? W / 2 : W, half ? H / 2 : H, fmt & 0xFF, (fmt >> 8) & 0xFF };
    if (ok) ok = send_chunk(s, &hdr, sizeof(hdr)) == 0;
    while (ok) {
        int n = rcShotRead(buf, sizeof(buf));
        if (n < 0) { log_msg("shot read %d", n); ok = 0; break; }
        if (n == 0) break;
        ok = send_chunk(s, buf, n) == 0;
    }
    rcShotEnd();
    if (ok) ok = send_chunk(s, NULL, 0) == 0;
    return ok ? 0 : -1;
}

/* path of a.length bytes follows the request */
static int recv_path(int s, const rc_req *q, char *path, int max)
{
    if (q->a == 0 || q->a >= (unsigned)max) return -1;
    if (recv_all(s, path, q->a, 10000) < 0) return -1;
    path[q->a] = 0;
    return 0;
}

/* GET: status = file size, then the bytes chunked */
static int cmd_getfile(int s, const rc_req *q)
{
    char path[200], buf[1024];
    if (recv_path(s, q, path, sizeof(path)) < 0) return -1;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) return send_resp(s, fd, 0);
    int size = (int)sceIoLseek(fd, 0, PSP_SEEK_END);
    sceIoLseek(fd, 0, PSP_SEEK_SET);
    int ok = send_resp(s, size, RC_LEN_CHUNKED) == 0;
    int n;
    while (ok && (n = sceIoRead(fd, buf, sizeof(buf))) > 0)
        ok = send_chunk(s, buf, n) == 0;
    sceIoClose(fd);
    if (ok) ok = send_chunk(s, NULL, 0) == 0;
    return ok ? 0 : -1;
}

/* PUT: b = size; the bytes follow the path; status = bytes written */
static int cmd_putfile(int s, const rc_req *q)
{
    char path[200], buf[1024];
    if (recv_path(s, q, path, sizeof(path)) < 0) return -1;
    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    unsigned int left = q->b;
    int written = 0;
    while (left) {
        int n = left > sizeof(buf) ? (int)sizeof(buf) : (int)left;
        if (recv_all(s, buf, n, 30000) < 0) { if (fd >= 0) sceIoClose(fd); return -1; }
        if (fd >= 0 && sceIoWrite(fd, buf, n) == n) written += n;
        left -= n;
    }
    if (fd < 0) return send_resp(s, fd, 0);
    sceIoClose(fd);
    log_msg("put %s: %d bytes", path, written);
    return send_resp(s, written == (int)q->b ? written : -4, 0);
}

/* DELETE: a file, or an empty folder; status = result of sceIoRemove / sceIoRmdir */
static int cmd_delete(int s, const rc_req *q)
{
    char path[200];
    if (recv_path(s, q, path, sizeof(path)) < 0) return -1;
    int r = sceIoRemove(path);
    if (r < 0) {
        int r2 = sceIoRmdir(path);
        if (r2 >= 0) r = r2;
    }
    log_msg("delete %s: %08X", path, r);
    return send_resp(s, r, 0);
}

/* LIST: status = entries, then chunked text lines "D|F <size> <name>\n" */
static SceIoDirent g_dent;
static int cmd_list(int s, const rc_req *q)
{
    char path[200], line[300];
    if (recv_path(s, q, path, sizeof(path)) < 0) return -1;
    SceUID d = sceIoDopen(path);
    if (d < 0) return send_resp(s, d, 0);
    int ok = send_resp(s, 0, RC_LEN_CHUNKED) == 0;
    for (;;) {
        memset(&g_dent, 0, sizeof(g_dent));
        if (!ok || sceIoDread(d, &g_dent) <= 0) break;
        if (!strcmp(g_dent.d_name, ".") || !strcmp(g_dent.d_name, "..")) continue;
        int n = snprintf(line, sizeof(line), "%c %u %s\n", FIO_S_ISDIR(g_dent.d_stat.st_mode) ? 'D' : 'F',
                         (unsigned)g_dent.d_stat.st_size, g_dent.d_name);
        if (n > (int)sizeof(line) - 1) n = sizeof(line) - 1;
        ok = send_chunk(s, line, n) == 0;
    }
    sceIoDclose(d);
    if (ok) ok = send_chunk(s, NULL, 0) == 0;
    return ok ? 0 : -1;
}

static int cmd_mkdir(int s, const rc_req *q)
{
    char path[200];
    if (recv_path(s, q, path, sizeof(path)) < 0) return -1;
    int r = sceIoMkdir(path, 0777);
    if (r == (int)0x80010011) r = 0;   /* already exists */
    return send_resp(s, r, 0);
}

static int cmd_run(int s, const rc_req *q)
{
    char path[200];
    if (recv_path(s, q, path, sizeof(path)) < 0) return -1;
    int r = rcRun(path, q->b);
    log_msg("run %s (%d): %08X", path, q->b, r);
    return send_resp(s, r, 0);
}

/* INFO: key=value lines (battery, clocks, firmware, ARK, Memory Stick, memory) */
static int cmd_info(int s)
{
    int v[RC_INFO_COUNT];
    char t[512];
    memset(v, 0, sizeof(v));
    rcInfo(v, RC_INFO_COUNT);
    /* Memory Stick space: devctl 0x02425818 fills cluster counts */
    struct { u32 max_clusters, free_clusters, max_sectors, sector_size, sectors_per_cluster; } ms;
    void *pms = &ms;
    unsigned int ms_free_mb = 0, ms_total_mb = 0;
    memset(&ms, 0, sizeof(ms));
    if (sceIoDevctl("ms0:", 0x02425818, &pms, sizeof(pms), NULL, 0) >= 0) {
        unsigned int cl_kb = ms.sector_size * ms.sectors_per_cluster / 1024;
        ms_free_mb = ms.free_clusters / 1024 * cl_kb + (ms.free_clusters % 1024) * cl_kb / 1024;
        ms_total_mb = ms.max_clusters / 1024 * cl_kb + (ms.max_clusters % 1024) * cl_kb / 1024;
    }
    int n = snprintf(t, sizeof(t),
        "version=%s\nmode=%s\ngame=%s\nip=%s\nnet=%s\n"
        "battery=%d%%\nbattery_minutes=%d\nbattery_mv=%d\nbattery_temp=%d\nbattery_present=%d\n"
        "charging=%d\nac=%d\ncpu_mhz=%d\nbus_mhz=%d\nfirmware=%X\nhen_api=%X\nhen_api_minor=%X\napitype=%X\n"
        "ms_free_mb=%u\nms_total_mb=%u\nram_free_kb=%u\n",
        RC_VERSION, mode_name(), g_game, g_ip, g_shared ? "shared" : "own",
        v[RC_INFO_BATT_PERCENT], v[RC_INFO_BATT_MINUTES], v[RC_INFO_BATT_MV], v[RC_INFO_BATT_TEMP],
        v[RC_INFO_BATT_EXISTS], v[RC_INFO_CHARGING], v[RC_INFO_AC], v[RC_INFO_CPU_MHZ], v[RC_INFO_BUS_MHZ],
        v[RC_INFO_FW], v[RC_INFO_HEN], v[RC_INFO_HEN_MINOR], v[RC_INFO_APITYPE],
        ms_free_mb, ms_total_mb, (unsigned)(sceKernelMaxFreeMemSize() / 1024));
    if (n > (int)sizeof(t) - 1) n = sizeof(t) - 1;
    int r = send_resp(s, 0, n);
    return r == 0 ? send_all(s, t, n) : r;
}

/* PS: modules, then threads, as text lines batched into chunks */
static int cmd_ps(int s)
{
    char buf[1024], line[160];
    int used = 0, kind, idx;
    int ok = send_resp(s, 0, RC_LEN_CHUNKED) == 0;
    for (kind = RC_PS_MODULES; ok && kind <= RC_PS_THREADS; kind++) {
        for (idx = 0; ok; idx++) {
            int n = rcPsItem(kind, idx, line, sizeof(line)), err = n < 0;
            if (n == 0) break;
            if (err) {
                /* "E|kind|code": the PC shows it instead of an empty list */
                log_msg("ps %d/%d: %08X", kind, idx, n);
                n = snprintf(line, sizeof(line), "E|%d|%08X\n", kind, n);
            }
            if (used + n > (int)sizeof(buf)) {
                ok = send_chunk(s, buf, used) == 0;
                used = 0;
            }
            memcpy(buf + used, line, n);
            used += n;
            if (err) break;
        }
    }
    if (ok && used) ok = send_chunk(s, buf, used) == 0;
    if (ok) ok = send_chunk(s, NULL, 0) == 0;
    return ok ? 0 : -1;
}

static int cmd_load(int s, const rc_req *q)
{
    char path[200];
    if (recv_path(s, q, path, sizeof(path)) < 0) return -1;
    int r = rcLoad(path, q->b);
    log_msg("load %s (%d): %08X", path, q->b, r);
    return send_resp(s, r, 0);
}

/* PAD: hold buttons until b ms from now and answer at once (live view sends it again while keys are down) */
static int cmd_pad(int s, const rc_req *q)
{
    rcInput(q->a, q->b > RC_MAX_HOLD_MS ? RC_MAX_HOLD_MS : q->b, q->c);
    return send_resp(s, 0, 0);
}

static int cmd_input(int s, const rc_req *q)
{
    unsigned int ms = q->b > RC_MAX_HOLD_MS ? RC_MAX_HOLD_MS : q->b;
    rcInput(q->a, ms, q->c);
    /* the program shuts the network down: release and drop the client (no answer) */
    if (ms && nap(ms)) { rcInput(0, 0, 0); return -1; }
    rcInput(0, 0, 0);
    sceKernelDelayThread(RELEASE_GAP_MS * 1000);  /* let the game see the release */
    return send_resp(s, 0, 0);
}

/* FPS: a = window ms; payload flips, vblanks, elapsed us */
static int cmd_fps(int s, const rc_req *q)
{
    int v[3] = { 0, 0, 0 };
    int r = rcFps((int)(q->a ? q->a : 1000), v);
    if (r < 0) return send_resp(s, r, 0);
    r = send_resp(s, 0, sizeof(v));
    return r == 0 ? send_all(s, v, sizeof(v)) : r;
}

static void serve_client(int c)
{
    rc_req q;
    for (;;) {
        if (g_shared) {
            /* the program may take its network down: check each second, let go at once */
            int t, ready = 0;
            for (t = 0; t < 30 && !ready && shared_up(); t++)
                ready = wait_fd(c, SCE_NET_INET_POLLIN, 1000);
            if (ready <= 0) break;
        }
        if (recv_all(c, &q, sizeof(q), 30000) < 0) break;
        if (q.magic != RC_REQ_MAGIC) { send_resp(c, -2, 0); break; }
        int r = 0;
        switch (q.cmd) {
        case RC_CMD_PING: {
            char t[200];
            int n = info_text(t, sizeof(t));
            rcPowerTick();
            r = send_resp(c, 0, n);
            if (r == 0) r = send_all(c, t, n);
            break;
        }
        case RC_CMD_SHOT:  r = cmd_shot(c, &q); break;
        case RC_CMD_INPUT: r = cmd_input(c, &q); break;
        case RC_CMD_HOME:  r = send_resp(c, rcHome(), 0); break;
        case RC_CMD_EXIT:  r = send_resp(c, rcExitGame(), 0); break;
        case RC_CMD_GETFILE: r = cmd_getfile(c, &q); break;
        case RC_CMD_PUTFILE: r = cmd_putfile(c, &q); break;
        case RC_CMD_DELETE:  r = cmd_delete(c, &q); break;
        case RC_CMD_LIST:    r = cmd_list(c, &q); break;
        case RC_CMD_MKDIR:   r = cmd_mkdir(c, &q); break;
        case RC_CMD_INFO:    r = cmd_info(c); break;
        case RC_CMD_REBOOT:  r = send_resp(c, rcReboot(q.a), 0); break;
        case RC_CMD_RUN:     r = cmd_run(c, &q); break;
        case RC_CMD_SCREEN:  r = send_resp(c, rcScreen(q.a), 0); break;
        case RC_CMD_PS:      r = cmd_ps(c); break;
        case RC_CMD_LOAD:    r = cmd_load(c, &q); break;
        case RC_CMD_PAD:     r = cmd_pad(c, &q); break;
        case RC_CMD_FPS:     r = cmd_fps(c, &q); break;
        default:           r = send_resp(c, -1, 0); break;
        }
        if (r < 0) break;
    }
    rcInput(0, 0, 0);
}

static int open_listen(void)
{
    int s = sceNetInetSocket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return s;
    int one = 1;
    sceNetInetSetsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    {
        /*
         * A game leaves the stack a 48 KB pool; default TCP buffers let ~40 KB
         * of a file upload pile up in it and the stack died for good. In the
         * XMB 70 KB transfers broke the connection too. Small buffers
         * (inherited by accepted sockets) keep transfers inside the pool.
         */
        int sz = 8 * 1024;
        log_msg("small tcp buffers: %d %d",
                sceNetInetSetsockopt(s, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz)),
                sceNetInetSetsockopt(s, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz)));
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons(cfg.port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (sceNetInetBind(s, (struct sockaddr *)&a, sizeof(a)) < 0 || sceNetInetListen(s, 2) < 0) {
        log_msg("tcp bind/listen failed, errno %d", sceNetInetGetErrno());
        sceNetInetClose(s);
        return -1;
    }
    return s;
}

static int open_udp(void)
{
    int s = sceNetInetSocket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return s;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons(RC_UDP_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (sceNetInetBind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
        sceNetInetClose(s);
        return -1;
    }
    return s;
}

static void answer_discovery(int u)
{
    char buf[64];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    int n = (int)sceNetInetRecvfrom(u, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fl);
    if (n >= 6 && !memcmp(buf, "RCFIND", 6)) {
        char t[200];
        int k = info_text(t, sizeof(t));
        sceNetInetSendto(u, t, k, 0, (struct sockaddr *)&from, fl);
    }
}

static int server_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    g_rc_thid = sceKernelGetThreadId();
    read_config();
    if (g_in_game == 1) read_game_id();
    log_msg("start: mode=%s game=%s partition=%d wifi=%d port=%d free=%uKB", mode_name(),
            g_game, g_partition, cfg.wifi, cfg.port, (unsigned)(sceKernelMaxFreeMemSize() / 1024));

    /*
     * In a game or homebrew that loaded the Wi-Fi (access point) library
     * itself (the kernel part looked before loading it), the network is the
     * program's: our own init would make its init fail, our connect would
     * take its Wi-Fi. A program cannot have initialized apctl without having
     * loaded it, so the flag is enough. The ad-hoc flag alone does not count:
     * games with ad-hoc multiplayer (Patapon 2) load that library at start
     * and mostly play offline. Ad-hoc play is not supported.
     */
    log_msg("apctl state before init: %d", net_state());
    if (g_in_game && (g_app_net & 1)) {
        g_shared = 1;
        log_msg("network belongs to the program (flags %d, state %d): shared mode", g_app_net, net_state());
    } else {
        /* "already initialized" if the XMB brought the network up */
        own_init(1);
        /*
         * A program may bring its network up later (ARK's FTP): hook its init
         * (hand-over) and term calls here too. Not in the XMB: there the
         * system's network is left as it was.
         */
        if (g_in_game) { install_hooks(); g_own_first = 1; }
    }

    for (;;) {
        if (g_leaving) {
            if (g_handover && ho_swap(HO_ASKED, HO_TAKEN)) { hand_over(); continue; }
            int aside = step_aside();
            if (g_handover == HO_ASKED) continue;   /* g_leaving stays set: hand over next */
            if (g_own_first) own_restart(aside);
            continue;
        }
        if (g_shared) wait_shared(); else wifi_ensure();
        if (g_leaving) continue;
        int l = open_listen();
        int u = open_udp();
        if (l < 0) {
            if (u >= 0) sceNetInetClose(u);
            /* the program may be bringing the network down; check often */
            nap((g_shared ? 1 : 5) * 1000);
            continue;
        }
        log_msg("listening on %s:%d", g_ip, cfg.port);
        int poll_errors = 0;
        while (!g_leaving && (g_hooked ? shared_up() : wifi_up())) {
            SceNetInetPollfd p[2];
            int np = 1;
            p[0].fd = l; p[0].events = SCE_NET_INET_POLLIN; p[0].revents = 0;
            if (u >= 0) { p[1].fd = u; p[1].events = SCE_NET_INET_POLLIN; p[1].revents = 0; np = 2; }
            int r = sceNetInetPoll(p, np, g_hooked ? 200 : 5000);
            if (r < 0) {
                /* game or homebrew: the stack may have gone away under our sockets */
                if (g_hooked && ++poll_errors >= 3) break;
                nap(500);
                continue;
            }
            poll_errors = 0;
            if (np == 2 && (p[1].revents & SCE_NET_INET_POLLIN)) answer_discovery(u);
            if (p[0].revents & SCE_NET_INET_POLLIN) {
                struct sockaddr_in from;
                socklen_t fl = sizeof(from);
                int c = sceNetInetAccept(l, (struct sockaddr *)&from, &fl);
                if (c >= 0) {
                    int one = 1;
                    sceNetInetSetsockopt(c, IPPROTO_TCP, 1 /* TCP_NODELAY */, &one, sizeof(one));
                    serve_client(c);
                    sceNetInetClose(c);
                }
            }
        }
        sceNetInetClose(l);
        if (u >= 0) sceNetInetClose(u);
        if (!g_leaving) {
            log_msg(g_shared ? "wifi gone, waiting for the program" : "wifi lost, reconnecting");
            /*
             * Own network in a game or homebrew: a program that disconnected
             * our link is likely about to term the network; let it, rather
             * than connect again under it.
             */
            if (!g_shared && g_hooked) nap(5000);
        }
    }
    return 0;
}

/* argument: "<folder>|xmb|game|hbw|<partition>|<name>|<program net flags>" */
/*
 * Without this the loader gives module_start a 256 KB stack: more than a game
 * leaves free, so loading failed with "no memory" even for a 9 KB module.
 */
unsigned int module_start_thread_parameter[4] = { 4, 0x20, 0x1000, 0 };

int module_start(SceSize args, void *argp)
{
    if (args > 0 && argp) {
        char a[160];
        strncpy(a, (const char *)argp, sizeof(a) - 1);
        a[sizeof(a) - 1] = 0;
        char *bar = strchr(a, '|');
        if (bar) {
            *bar = 0;
            char *mode = bar + 1;
            char *bar2 = strchr(mode, '|');
            if (bar2) {
                *bar2 = 0;
                char *bar3 = strchr(bar2 + 1, '|');
                if (bar3) {
                    *bar3 = 0;
                    char *bar4 = strchr(bar3 + 1, '|');
                    if (bar4) {
                        *bar4 = 0;
                        g_app_net = atoi(bar4 + 1);
                    }
                    if (bar3[1] && bar3[1] != '-') {
                        strncpy(g_game, bar3 + 1, sizeof(g_game) - 1);
                        g_game[sizeof(g_game) - 1] = 0;
                    }
                }
                int pid = atoi(bar2 + 1);
                if (pid > 0) g_partition = pid;
            }
            g_in_game = !strcmp(mode, "game") ? 1 : !strcmp(mode, "hbw") ? 2 : 0;
        }
        if (a[0]) strncpy(g_dir, a, sizeof(g_dir) - 1);
    }
    snprintf(g_log, sizeof(g_log), "%sremotectrl.log", g_dir);
    SceUID th = sceKernelCreateThread("rc_net", server_thread, cfg.priority, 0x2000, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args; (void)argp;
    return 0;
}
