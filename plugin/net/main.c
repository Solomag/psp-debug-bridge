/*
 * PSP Debug Bridge - Wi-Fi part (pspdb_net.prx), loaded by pspdb.prx.
 *
 * Connects to a saved Wi-Fi profile and serves one TCP client at a time
 * (protocol in rc_protocol.h). The frame and the button injection come from
 * the kernel part through the PspdbLib syscalls.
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

PSP_MODULE_INFO("PspdbNet", 0, 2, 0);

/* kernel part (PspdbLib.S stubs) */
#include "rc_lib.h"
#include "wifi_profiles.h"
#include "rc_auth.h"


static char g_dir[128] = "ms0:/SEPLUGINS/pspdb/";
static char g_log[160];
static int  g_in_game;
static int  g_pool_kb;          /* the sceNet pool we actually got (open_listen sizes buffers by it) */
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
static int g_xmb_hooked;        /* XMB: the system's network calls come to us (rcXmbNet) */
static volatile int g_sys_ui;   /* XMB: a system network screen is open: hands off the Wi-Fi ... */
static volatile int g_sys_idle; /* ... and our thread has let go of it */
static volatile int g_rss;      /* XMB: the RSS channel asks for the whole network ... */
static volatile int g_rss_done; /* ... and has it, until the XMB restarts */
static int g_we_connected;      /* the access point connection is one we asked for */

static struct {
    int wifi;          /* profile number, 0 = first saved one */
    int port;
    int priority;
    int net_priority;
    int pool_kb;
    int wifi_fast;     /* 1 = drop WLAN power-save while a client is served (lower input lag) */
    rc_ssids ssids;    /* try the profiles with these SSIDs (or profile names) */
    rc_allow allow;    /* the addresses that may connect; none named: any */
    char password[RC_PASSWORD_MAX + 1];    /* "" = none asked */
} cfg = { 0, RC_TCP_PORT, 0x30, 0x30, 128, 0, { 0 }, { { 0 }, { 0 }, 0, 0, 0 }, "" };

/* ------------------------------------------------------------------ */

static void log_msg(const char *f, ...)
{
    char line[192];
    va_list ap;
    if (rcStatus() & RC_STATUS_STORAGE) return;   /* the Memory Stick is the PC's now */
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
    static char buf[8192];   /* the shipped ini is ~3.6 KB with comments */
    char path[160];
    snprintf(path, sizeof(path), "%spspdb.ini", g_dir);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) return;
    int n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (n <= 0) return;
    if (n == (int)sizeof(buf) - 1)
        log_msg("pspdb.ini is longer than %d bytes: the settings past that are not read", n);
    buf[n] = 0;
    char *line = buf;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (line[0] != '#' && eq) {
            *eq = 0;
            int v = atoi(eq + 1);
            if (!strcmp(line, "ssid")) rc_ssid_add(&cfg.ssids, eq + 1);
            else if (rc_key_is(line, "allow")) {
                int bad = cfg.allow.bad;
                rc_allow_add(&cfg.allow, eq + 1);
                if (cfg.allow.bad != bad)
                    log_msg("pspdb.ini: allow=%.40s not understood (a.b.c.d or a.b.c.d/bits, %d lines at most): "
                            "only the other allow= lines let anybody in", eq + 1, RC_ALLOW_MAX);
            } else if (rc_key_is(line, "password")) {
                if (rc_password_set(cfg.password, eq + 1) < 0)
                    log_msg("pspdb.ini: password= is longer than %d bytes: nobody can log in", RC_PASSWORD_MAX);
            }
            else if (!strcmp(line, "wifi")) cfg.wifi = v;
            else if (!strcmp(line, "port") && v > 0) cfg.port = v;
            else if (!strcmp(line, "priority") && v > 0) cfg.priority = v;
            else if (!strcmp(line, "net_priority") && v > 0) cfg.net_priority = v;
            else if (!strcmp(line, "pool_kb") && v >= 64) cfg.pool_kb = v;
            else if (!strcmp(line, "wifi_fast")) cfg.wifi_fast = v;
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

/*
 * XMB: the system's network screens. netconf adds its apctl handler when one
 * opens (Network Settings, a connection dialog of the browser, ...): our thread
 * drops its sockets and our connection first, so a scan or a connect of the
 * system's finds the Wi-Fi free. It deletes the handler when the screen closes:
 * we connect again, or serve on the connection the system kept.
 */
typedef int (*fn5)(int, int, int, int, int);
static unsigned int g_xtramp[7][2] __attribute__((aligned(16)));
#define XMB_REAL(i) ((fn5)(void *)g_xtramp[i])(a, b, c, d, e)
#define XMB_ARGS int a, int b, int c, int d, int e

static int xk_ui_open(XMB_ARGS)
{
    int t;
    if (g_rss_done) return XMB_REAL(0);
    g_sys_ui = 1;
    g_leaving = 1;
    for (t = 0; t < 1200 && !g_sys_idle; t++)   /* a command in progress (fps) ends first */
        sceKernelDelayThread(10 * 1000);
    if (!g_sys_idle) log_msg("system network screen: not released in time");
    t = XMB_REAL(0);
    if (t < 0) g_sys_ui = 0;    /* no handler, so no delete would follow: don't stay off for good */
    return t;
}

static int xk_ui_close(XMB_ARGS)
{
    int r = XMB_REAL(1);
    g_sys_ui = 0;
    return r;
}

/*
 * vsh_module's own init / term while our stack is up: a second sceNetInit
 * would reset it under us, and a term would take it from us. Answer 0.
 */
static int xk_keep(int i, const char *what, XMB_ARGS)
{
    int r = 0;
    if (!g_net_mine) r = XMB_REAL(i);
    log_msg("system %s: %s%08X", what, g_net_mine ? "ours stays, answered " : "", r);
    return r;
}
static int xk_net_init(XMB_ARGS)   { return xk_keep(2, "sceNetInit", a, b, c, d, e); }
static int xk_net_term(XMB_ARGS)   { return xk_keep(3, "sceNetTerm", a, b, c, d, e); }
static int xk_apctl_init(XMB_ARGS) { return xk_keep(4, "sceNetApctlInit", a, b, c, d, e); }
static int xk_apctl_term(XMB_ARGS) { return xk_keep(5, "sceNetApctlTerm", a, b, c, d, e); }

/*
 * launcher_plugin is about to try the network modules (RSS channel): wait until
 * our thread has shut our network down, then let the launcher go on.
 */
static int xk_rss(XMB_ARGS)
{
    int t;
    g_rss = 1;
    g_leaving = 1;
    for (t = 0; t < 1500 && !g_rss_done; t++)
        sceKernelDelayThread(10 * 1000);
    if (!g_rss_done) log_msg("RSS channel: the network was not released in time");
    return XMB_REAL(6);
}

static void install_xmb_hooks(void)
{
    static void *const h[7] = { (void *)xk_ui_open, (void *)xk_ui_close, (void *)xk_net_init,
                                (void *)xk_net_term, (void *)xk_apctl_init, (void *)xk_apctl_term,
                                (void *)xk_rss };
    g_xmb_hooked = rcXmbNet(h, &g_xtramp[0][0]) == 0;
}

/*
 * RSS channel: our sockets are closed. Take the network down and unload its
 * modules, as if the plugin were off; nothing of it is touched again before the
 * XMB restarts (the USB link is the kernel part's and stays).
 */
static void rss_release(void)
{
    int t, r;
    log_msg("RSS channel: network off until the XMB restarts");
    if (g_we_connected) {
        sceNetApctlDisconnect();
        for (t = 0; t < 50 && net_state() > 0; t++)
            sceKernelDelayThread(100 * 1000);
        g_we_connected = 0;
    }
    r = sceNetApctlTerm();
    log_msg("apctl term %08X", r);
    r = sceNetInetTerm();
    log_msg("inet term %08X", r);
    r = sceNetTerm();
    log_msg("net term %08X", r);
    g_net_mine = 0;
    r = rcNetUnload();
    log_msg("network modules unloaded: %08X", r);
    g_rss_done = 1;
    for (;;)
        sceKernelDelayThread(1000 * 1000);
}

/* a system screen has the Wi-Fi: our sockets are closed, let the connection go and wait */
static void system_aside(void)
{
    int t;
    log_msg("system network screen: releasing the Wi-Fi");
    if (g_we_connected) {
        sceNetApctlDisconnect();
        for (t = 0; t < 50 && net_state() > 0; t++)
            sceKernelDelayThread(100 * 1000);
        g_we_connected = 0;
    }
    g_sys_idle = 1;
    while (g_sys_ui && !g_rss)
        sceKernelDelayThread(200 * 1000);
    g_sys_idle = 0;
    g_leaving = 0;
    if (g_sys_ui || g_rss) g_leaving = 1;   /* opened again while we decided, or RSS */
    log_msg("system network screen closed");
}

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
    int kb = g_in_game ? 48 : cfg.pool_kb;
    int r = sceNetInit(kb * 1024, cfg.net_priority, 0x1000, cfg.net_priority, 0x1000);
    if (r < 0 && !g_in_game && kb > 64) {
        /* a loaded XMB may not spare the larger pool: fall back so Wi-Fi still comes up */
        log_msg("sceNetInit %08X at %d KB, retrying at 64", r, kb);
        kb = 64;
        r = sceNetInit(kb * 1024, cfg.net_priority, 0x1000, cfg.net_priority, 0x1000);
    }
    log_msg("sceNetInit %08X", r);
    if (r < 0 && !start) return r;
    g_net_mine = r >= 0;
    if (r >= 0) g_pool_kb = kb;         /* the pool we actually got, 64 if the fallback ran */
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

static int g_attempt;           /* failed connects since the last good one */

static int pick_profile(void)
{
    static char ssids[RC_PROFILES][33], names[RC_PROFILES][33];
    int i, saved[RC_PROFILES];
    if (cfg.wifi > 0) return cfg.wifi;
    for (i = 0; i < RC_PROFILES; i++) {
        saved[i] = sceUtilityCheckNetParam(i + 1) == 0;
        ssids[i][0] = names[i][0] = 0;
        if (!saved[i]) continue;
        netData ssid, name;
        memset(&ssid, 0, sizeof(ssid));
        memset(&name, 0, sizeof(name));
        sceUtilityGetNetParam(i + 1, PSP_NETPARAM_SSID, &ssid);
        sceUtilityGetNetParam(i + 1, PSP_NETPARAM_NAME, &name);
        snprintf(ssids[i], sizeof(ssids[i]), "%s", ssid.asString);
        snprintf(names[i], sizeof(names[i]), "%s", name.asString);
        if (!g_attempt) log_msg("wifi: profile %d \"%s\" ssid \"%s\"", i + 1, names[i], ssids[i]);
    }
    return rc_pick_profile(&cfg.ssids, (const char (*)[33])ssids, (const char (*)[33])names, saved, g_attempt / 2);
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
    g_we_connected = 1;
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
        if (wifi_connect() == 0) { g_attempt = 0; return; }
        if (!g_leaving) g_attempt++;                /* two tries each, then the next of the list */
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
        int step = ((g_hooked || g_xmb_hooked) && ms > 200) ? 200 : ms;
        SceNetInetPollfd p;
        p.fd = s; p.events = ev; p.revents = 0;
        int r = sceNetInetPoll(&p, 1, step);
        if (r < 0) return r;
        if (r > 0) return (p.revents & (ev | SCE_NET_INET_POLLHUP | SCE_NET_INET_POLLERR)) ? 1 : 0;
        ms -= step;
        if (ms <= 0) return 0;
    }
}

#define NET_ENOBUFS 105

static __attribute__((noinline)) int send_all(int s, const void *buf, int len)
{
    const char *p = buf;
    int stuck = 0;
    while (len > 0) {
        if (wait_fd(s, SCE_NET_INET_POLLOUT, 15000) <= 0) return -1;
        int n = (int)sceNetInetSend(s, p, len, 0);
        if (n <= 0) {
            /* a game's small network pool runs out under a long transfer: it
             * frees up as packets go out, so wait instead of dropping the PC */
            if (n == 0 || sceNetInetGetErrno() != NET_ENOBUFS || ++stuck > 1500 || g_leaving)
                return -1;
            sceKernelDelayThread(10 * 1000);
            continue;
        }
        stuck = 0;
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

/* ------------------------------------------------------------------ */
/* commands (plugin/common/cmds.c) over the TCP client                 */
/* ------------------------------------------------------------------ */

static int g_client = -1;

static int tx_send(const void *p, int n) { return send_all(g_client, p, n); }
static int tx_recv(void *p, int n, int ms) { return recv_all(g_client, p, n, ms); }
static int tx_nap(int ms)
{
    if (ms < 100) { sceKernelDelayThread(ms * 1000); return g_leaving; }
    return nap(ms);
}
#define cmd_log log_msg
#define cmd_fmt snprintf
static unsigned cmd_free_kb(void) { return (unsigned)(sceKernelMaxFreeMemSize() / 1024); }

static const char *cmd_mode(void)
{
    return g_in_game == 2 ? "homebrew" : g_in_game ? "game" : "xmb";
}
static const char *cmd_game(void) { return g_game; }
static const char *cmd_ip(void) { return g_ip; }
static const char *cmd_net(void) { return g_shared ? "shared" : "own"; }
static const char *cmd_link(void) { return "wifi"; }

static int cmd_status_text(char *buf, int max)
{
    int st = rcStatus();
    return snprintf(buf, max, "%s %s link=wifi mode=%s game=%s ip=%s net=%s hooks=%d vsh=%d part=%d free=%uKB usb=%s%s",
                    RC_PRODUCT, RC_VERSION, cmd_mode(), g_game, g_ip, cmd_net(), st & 0xFF, (st & RC_STATUS_VSH) != 0,
                    g_partition, cmd_free_kb(), rc_usb_state_name(st >> RC_STATUS_USB_SHIFT & 15),
                    cfg.password[0] ? " auth=1" : "");
}

static int cmd_usb(int mode) { return rcUsbMode(mode); }

/* net pool numbers for `pspdb info` (point 3): total given, high-water used, free now */
static int cmd_net_info(char *buf, int max)
{
    SceNetMallocStat ms;
    if (!g_net_mine || sceNetGetMallocStat(&ms) < 0) return 0;
    return cmd_fmt(buf, max, "net_pool=%d\nnet_pool_max=%d\nnet_pool_free=%d\n", ms.pool, ms.maximum, ms.free);
}
#define CMD_INFO_EXTRA cmd_net_info

#include "cmds.c"

/* ------------------------------------------------------------------ */
/* who may connect (rc_auth.h)                                         */
/* ------------------------------------------------------------------ */

#define AUTH_WINDOW_S 15u       /* from connecting to logged in */

static void auth_sha1(const unsigned char *data, unsigned int size, unsigned char digest[20])
{
    sceKernelUtilsSha1Digest((u8 *)data, size, digest);
}

/* 16 bytes nobody saw before: the clock to the microsecond, a count, and all the earlier ones */
static void auth_nonce(unsigned char out[RC_AUTH_NONCE])
{
    static struct { unsigned char last[20]; SceInt64 now; unsigned int count, tick; } seed;
    seed.now = sceKernelGetSystemTimeWide();
    seed.tick = sceKernelGetSystemTimeLow() ^ (unsigned int)sceKernelMaxFreeMemSize();
    seed.count++;
    auth_sha1((const unsigned char *)&seed, sizeof(seed), seed.last);
    memcpy(out, seed.last, RC_AUTH_NONCE);
    auth_sha1(seed.last, sizeof(seed.last), seed.last);     /* what went out does not tell the next one */
}

/* a stranger's tries must not fill the log: one line a minute */
static void auth_log(const char *what, unsigned int addr)
{
    static unsigned int last;
    unsigned int now = sceKernelGetSystemTimeLow();
    if (last && now - last < 60u * 1000 * 1000) return;
    last = now | 1;
    log_msg("%s %d.%d.%d.%d", what, addr >> 24, addr >> 16 & 255, addr >> 8 & 255, addr & 255);
}

/* RC_CMD_AUTH. 1: this connection is let in now, 0: not (yet), < 0: drop it */
static int auth_cmd(const rc_req *q, unsigned char nonce[RC_AUTH_NONCE], int *asked, unsigned int from)
{
    unsigned char got[RC_AUTH_DIGEST], want[RC_AUTH_DIGEST];
    if (q->a == RC_AUTH_HELLO) {
        if (!cfg.password[0]) return send_resp(RC_AUTH_NONE, 0) < 0 ? -1 : 1;
        auth_nonce(nonce);
        *asked = 1;
        if (send_resp(0, RC_AUTH_NONCE) < 0 || tx_send(nonce, RC_AUTH_NONCE) < 0) return -1;
        return 0;
    }
    if (q->a != RC_AUTH_PROOF || q->b != RC_AUTH_DIGEST) { send_resp(-2, 0); return -1; }
    if (tx_recv(got, sizeof(got), 2000) < 0) return -1;
    if (!cfg.password[0]) return send_resp(RC_AUTH_NONE, 0) < 0 ? -1 : 1;
    rc_auth_proof(cfg.password, nonce, RC_AUTH_NONCE, want, auth_sha1);
    if (*asked && rc_auth_same(got, want, sizeof(got))) {
        *asked = 0;
        return send_resp(0, 0) < 0 ? -1 : 1;
    }
    *asked = 0;                     /* one try for each 16 bytes, and a second's wait for each try */
    auth_log("wrong password from", from);
    nap(1000);
    send_resp(RC_ERR_AUTH, 0);
    return -1;
}

/*
 * WLAN power-save (wifi_fast): while a client is served, drop infrastructure
 * power-save so input does not wait on the beacon. Baseline by `pspdb bench`:
 * with PS on, ping p90 ~540 ms (max ~3 s) at realistic input gaps; with it off,
 * p90 ~13 ms. The setter/getter are sceNet_lib exports with no SDK stub; the
 * kernel hands us their user addresses (rcNetFn) and we call them here, in user
 * context. Restored on disconnect, so it is off only during an active session.
 */
static int (*g_ps_set)(const char *, int);   /* sceNetConfig80211SetPowerSave */
static int g_ps_saved = -1;   /* the system PS setting to restore (0/1); -1 = untouched */

static void wifi_ps_off(void)
{
    int want = 1, r;
    if (!cfg.wifi_fast || g_ps_saved >= 0) return;
    if (!g_ps_set) g_ps_set = (void *)rcNetFn(0);
    if (!g_ps_set) return;
    /* The chip joins with power-save from the system setting; GetPowerSave only
     * reports the session override (0 by default), so we cannot read the live
     * state. Force a transition to off (1 then 0, in case an unchanged value is
     * a no-op) and restore to the user's system setting on disconnect. */
    if (sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_WLAN_POWERSAVE, &want) < 0)
        want = 1;
    g_ps_set("wlan", 1);
    r = g_ps_set("wlan", 0);
    log_msg("wifi_fast: PS off (sysparam=%d, set=%x ret=%d)", want, (unsigned)g_ps_set, r);
    if (r >= 0) g_ps_saved = want;
}

static void wifi_ps_restore(void)
{
    if (g_ps_saved < 0 || !g_ps_set) return;
    g_ps_set("wlan", g_ps_saved);
    g_ps_saved = -1;
}

static void serve_client(int c, unsigned int from)
{
    rc_req q;
    unsigned char nonce[RC_AUTH_NONCE];
    int authed = !cfg.password[0], asked = 0;
    unsigned int born = sceKernelGetSystemTimeLow();
    g_client = c;
    wifi_ps_off();
    for (;;) {
        /*
         * One client at a time: somebody who does not log in must not keep the others out. They
         * get AUTH_WINDOW_S in all, pings or not, and a request arrives whole in 2 s or not at all.
         */
        int idle_s = 30;
        if (!authed) {
            unsigned int age_s = (sceKernelGetSystemTimeLow() - born) / 1000000u;
            if (age_s >= AUTH_WINDOW_S) break;
            idle_s = AUTH_WINDOW_S - age_s < 5 ? (int)(AUTH_WINDOW_S - age_s) : 5;
        }
        if (g_shared) {
            /* the program may take its network down: check each second, let go at once */
            int t, ready = 0;
            for (t = 0; t < idle_s && !ready && shared_up(); t++)
                ready = wait_fd(c, SCE_NET_INET_POLLIN, 1000);
            if (ready <= 0) break;
        } else if (!authed && wait_fd(c, SCE_NET_INET_POLLIN, idle_s * 1000) <= 0) {
            break;
        }
        if (recv_all(c, &q, sizeof(q), authed ? 30000 : 2000) < 0) break;
        if (q.magic != RC_REQ_MAGIC) { send_resp(-2, 0); break; }
        if (q.cmd == RC_CMD_AUTH) {
            int r = auth_cmd(&q, nonce, &asked, from);
            if (r < 0) break;
            if (r > 0) authed = 1;
            continue;
        }
        if (!authed && q.cmd != RC_CMD_PING) {
            /* a path is read past, so that the answer arrives; a file is not waited for */
            if (payload_size(&q) > 2 * CMD_PATH_MAX) { send_resp(RC_ERR_AUTH, 0); break; }
            if (skip_payload(&q) < 0 || send_resp(RC_ERR_AUTH, 0) < 0) break;
            continue;
        }
        int r = cmd_dispatch(&q);
        if (r < 0) break;
    }
    wifi_ps_restore();
    rcInput(0, 0, 0);
}

/* pool the net stack was given, its high-water use and what is free now (point 3 diagnostics) */
static void log_mallocstat(const char *when)
{
    SceNetMallocStat ms;
    if (!g_net_mine) return;
    if (sceNetGetMallocStat(&ms) < 0) return;
    log_msg("net pool %s: total=%d max=%d free=%d", when, ms.pool, ms.maximum, ms.free);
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
         * XMB 70 KB transfers broke the connection too. So in a game keep the
         * buffers tiny (inherited by accepted sockets) to stay inside the pool.
         * Only a 128 KB pool (XMB default) has room for larger buffers, which
         * hold more than the Wi-Fi bandwidth-delay product (~16 KB) so the
         * transfer does not stall on ACKs. 16 KB is the ceiling that stays
         * safe: mbuf overhead multiplies each buffer KB, and 32 KB drove the
         * pool high-water to ~130 KB and killed the connection (see pspdb.log).
         * Keyed to the pool actually in use (g_pool_kb), so a game's 48 KB and
         * a configured or fallback 64 KB XMB pool keep the tiny 8 KB buffers.
         */
        int sz = (g_pool_kb >= 128 ? 16 : 8) * 1024;
        log_msg("tcp buffers %d: %d %d", sz,
                sceNetInetSetsockopt(s, SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz)),
                sceNetInetSetsockopt(s, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz)));
    }
    log_mallocstat("at listen");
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
    if (n >= 6 && !memcmp(buf, "RCFIND", 6) && rc_allowed(&cfg.allow, ntohl(from.sin_addr.s_addr))) {
        char t[240];
        int k = cmd_status_text(t, sizeof(t));
        sceNetInetSendto(u, t, k, 0, (struct sockaddr *)&from, fl);
    }
}

static int server_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    g_rc_thid = sceKernelGetThreadId();
    read_config();
    if (g_in_game == 1) read_game_id();
    log_msg("start: mode=%s game=%s partition=%d wifi=%d port=%d free=%uKB", cmd_mode(),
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
        else install_xmb_hooks();
    }

    for (;;) {
        if (g_leaving) {
            if (g_rss) rss_release();
            if (g_xmb_hooked) { system_aside(); continue; }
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
        rcSetNet(g_ip, g_shared);
        int poll_errors = 0;
        while (!g_leaving && (g_hooked ? shared_up() : wifi_up())) {
            SceNetInetPollfd p[2];
            int np = 1;
            p[0].fd = l; p[0].events = SCE_NET_INET_POLLIN; p[0].revents = 0;
            if (u >= 0) { p[1].fd = u; p[1].events = SCE_NET_INET_POLLIN; p[1].revents = 0; np = 2; }
            int r = sceNetInetPoll(p, np, g_hooked || g_xmb_hooked ? 200 : 5000);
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
                    unsigned int who = ntohl(from.sin_addr.s_addr);
                    if (rc_allowed(&cfg.allow, who)) {
                        int one = 1;
                        sceNetInetSetsockopt(c, IPPROTO_TCP, 1 /* TCP_NODELAY */, &one, sizeof(one));
                        serve_client(c, who);
                    } else {
                        auth_log("not in the allow= list, turned away:", who);
                    }
                    sceNetInetClose(c);
                    log_mallocstat("after client");
                }
            }
        }
        sceNetInetClose(l);
        if (u >= 0) sceNetInetClose(u);
        rcSetNet("?", g_shared);
        if (!g_leaving) {
            g_we_connected = 0;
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
    snprintf(g_log, sizeof(g_log), "%spspdb.log", g_dir);
    SceUID th = sceKernelCreateThread("rc_net", server_thread, cfg.priority, 0x2000, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args; (void)argp;
    return 0;
}
