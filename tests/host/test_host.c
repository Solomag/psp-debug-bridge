/*
 * plugin/kernel/guard.c and plugin/common/filecmds.c on the PC, with a Memory Stick in memory:
 *     sh tests/host/run.sh        (Linux or WSL, gcc)
 * Every sequence of boots is repeated with the power lost at each write to the card in turn.
 */
#include <pspkernel.h>
#include <psppower.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 64-bit PC: function addresses do not fit the PSP's 32; guard.c only calls what it gets back */
#define NFILES 16
static struct { char name[100]; char data[4096]; int size, used; } fs[NFILES];
static struct { int file, pos, open; } fd[8];
static jmp_buf power;
static int writes, cut_at, xmb_ok, api, threads, failing, away;
static int (*thread)(SceSize, void *);
static int pc, pc_after_fps, pc_writes;     /* the PC has the stick for so many waits; writes of ours meanwhile */
int ms_taken(void) { return pc > 0; }

static void tick(void) { if (pc > 0) pc_writes++; if (++writes == cut_at) longjmp(power, 1); }
static int look(const char *n)
{
    for (int i = 0; i < NFILES; i++) if (fs[i].used && !strcasecmp(fs[i].name, n)) return i;
    return -1;
}
static void put(const char *n, const char *text)
{
    int i = look(n);
    if (i < 0) for (i = 0; fs[i].used; i++) ;
    fs[i].used = 1;
    snprintf(fs[i].name, sizeof(fs[i].name), "%s", n);
    fs[i].size = snprintf(fs[i].data, sizeof(fs[i].data), "%s", text);
}
static int is(const char *n, const char *text)
{
    int i = look(n);
    return text ? i >= 0 && fs[i].size == (int)strlen(text) && !memcmp(fs[i].data, text, fs[i].size) : i < 0;
}

int sceIoGetstat(const char *n, SceIoStat *s) { int i = look(n); if (i < 0) return -1; s->st_size = fs[i].size; return 0; }
int sceIoOpen(const char *n, int flags, int mode)
{
    int i = look(n), f;
    (void)mode;
    if (flags & PSP_O_TRUNC) { tick(); put(n, ""); i = look(n); }
    if (i < 0) return -1;
    for (f = 1; fd[f].open; f++) ;
    fd[f].file = i; fd[f].pos = 0; fd[f].open = 1;
    return f;
}
int sceIoRead(int f, void *b, int n)
{
    int left = fs[fd[f].file].size - fd[f].pos;
    if (n > left) n = left;
    memcpy(b, fs[fd[f].file].data + fd[f].pos, n);
    fd[f].pos += n;
    return n;
}
int sceIoWrite(int f, const void *b, int n)
{
    tick();
    if (failing) n /= 2;            /* card full */
    memcpy(fs[fd[f].file].data + fd[f].pos, b, n);
    fd[f].pos += n;
    fs[fd[f].file].size = fd[f].pos;
    return n;
}
int sceIoClose(int f) { fd[f].open = 0; return 0; }
int sceIoLseek32(int f, int o, int w) { (void)w; return fd[f].pos = o; }
int sceIoRemove(const char *n) { int i = look(n); if (away) { away--; return -5; } if (i < 0) return 0x80010002; tick(); fs[i].used = 0; return 0; }
int sceIoRename(const char *a, const char *b)
{
    int i = look(a), j = look(b);
    if (i < 0 || (j >= 0 && j != i)) return -1;
    tick();
    snprintf(fs[i].name, sizeof(fs[i].name), "%s", b);
    return 0;
}
int sceKernelDelayThread(int us) { (void)us; if (pc > 0) pc--; if (!xmb_ok && thread) longjmp(power, 3); return 0; }
/* the user at the power switch: after so many waits of the guard thread, with the screen drawing or black */
static int off_after, black, sleeps, cb_slot, cb_made;
static int (*power_cb_fn)(int, int, void *);
SceUID sceKernelCreateCallback(const char *n, int (*f)(int, int, void *), void *c) { (void)n; (void)c; power_cb_fn = f; cb_made++; return 7; }
int sceKernelDeleteCallback(SceUID u) { (void)u; cb_made--; power_cb_fn = 0; return 0; }
static int power_reg(int slot, SceUID cb) { (void)cb; if (slot > 29) return -1; cb_slot = slot; return 0; }
static int power_unreg(int slot) { if (slot == cb_slot) cb_slot = 0; return 0; }
static int asleep_armed, awake_trying;
static int marker_is_armed(void);
int sceKernelDelayThreadCB(int us)
{
    if (off_after > 0 && !--off_after && cb_slot) {
        power_cb_fn(0, PSP_POWER_CB_POWER_SWITCH, 0);
        power_cb_fn(0, sleeps ? PSP_POWER_CB_SUSPENDING : PSP_POWER_CB_STANDBY, 0);
        if (!sleeps) longjmp(power, 2);
        asleep_armed = marker_is_armed();
        power_cb_fn(0, PSP_POWER_CB_RESUME_COMPLETE, 0);
        awake_trying = !marker_is_armed();
        if (sleeps == 2) {          /* it wakes up to a black screen and is switched off for good */
            black = 1;
            sleeps = 0;
            off_after = 3;
        }
    }
    return sceKernelDelayThread(us);
}
int sceKernelExitDeleteThread(int r) { return r; }
int sceKernelInitApitype(void) { return api; }
void *sceKernelFindModuleByName(const char *n) { (void)n; return xmb_ok ? fs : 0; }
int sceKernelCreateThread(const char *n, int (*f)(SceSize, void *), int p, int s, int a, void *o)
{ (void)n; (void)p; (void)s; (void)a; (void)o; thread = f; return 1; }
int sceKernelStartThread(int t, int n, void *a) { (void)t; (void)n; (void)a; threads++; return 0; }
int rcFps(int ms, int *v) { v[0] = black ? 0 : 60 * ms / 1000; if (pc_after_fps) { pc = pc_after_fps; pc_after_fps = 0; } return 0; }
void log_msg(const char *f, ...) { (void)f; }
static int held;
static void *set_handler(void *h) { held = ((int (*)(const char *, int))h)("x", 1) < 0; return 0; }
/* the pointer goes through 32 bits in guard.c: hand out a small number, turned back by the macro there */
unsigned int sctrlHENFindFunction(const char *m, const char *l, unsigned int nid) { (void)m; (void)l; return nid == 0x77E68D5F; }

#define sctrlHENFindFunction(m, l, n) \
    ((n) == 0x04B7766E ? (uintptr_t)power_reg : (n) == 0xDFA8BAF8 ? (uintptr_t)power_unreg : \
     sctrlHENFindFunction(m, l, n) ? (uintptr_t)set_handler : 0)
#include "../../plugin/kernel/guard.c"
static int marker_is_armed(void) { return is(ARMED, "OLD") && is(TRYING, 0); }

/* filecmds.c needs a few things of cmds.c */
typedef struct { unsigned int magic, cmd, a, b, c; } rc_req;
#define CMD_PATH_MAX 200
#define CMD_IO_CHUNK 1000
#define CMD_IO_BUF(b) static char b[CMD_IO_CHUNK]
#define RC_ERR_PROTECTED (-99)
static const char *rx;
static unsigned char tx[64];
static int status;
static int send_resp(int st, unsigned int len) { (void)len; status = st; return 0; }
static int tx_send(const void *p, int n) { memcpy(tx, p, n); return 0; }
static int recv_path(const rc_req *q, char *p, int max) { (void)max; memcpy(p, rx, q->a); p[q->a] = 0; rx += q->a; return 0; }
static int flash_path(const char *p) { return !strncmp(p, "flash", 5); }
static void cmd_log(const char *f, ...) { (void)f; }
#define PUT_OLD ".pspdb-old"
static char g_put_old[CMD_PATH_MAX + 12];
static int cmd_fmt(char *o, int max, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(o, max, f, ap);
    va_end(ap);
    return n;
}
static int cmd_is_file(const char *p) { return look(p) >= 0; }
#include "../../plugin/common/filecmds.c"
#include "../../plugin/common/wifi_profiles.h"

static int bad, checks;
#define CHECK(x) do { checks++; if (!(x)) { bad++; printf("line %d (power lost at write %d): %s\n", __LINE__, cut_at, #x); } } while (0)

/* one boot; hangs: with the list "NEW" the XMB never comes. -> the list it ran with worked */
static int boot(void)
{
    int list_bad = is(LIST, "NEW hangs");
    memset(fd, 0, sizeof(fd));
    thread = 0;
    xmb_ok = 1;
    held = 0;
    s_frames = s_rearmed = 0;                   /* a boot: the module's memory is new */
    cb_slot = cb_made = 0;
    switch (setjmp(power)) {
    case 0: break;
    default: return -1;                         /* power lost, or stuck */
    }
    if (look(LIST) < 0) return 1;               /* no list: ARK starts no plugins, us neither */
    guard_boot();
    if (list_bad && !held) return 0;           /* hangs after us: the guard thread never sees an XMB */
    if (thread) thread(0, 0);
    return 1;
}

static void start(const char *list)
{
    memset(fs, 0, sizeof(fs));
    writes = threads = failing = away = 0;
    pc = pc_after_fps = pc_writes = 0;
    off_after = black = sleeps = 0;
    api = 0x210;                                /* the XMB */
    put(LIST, list);
    put(ARMED, "OLD");
}

/* several ssid= lines: each saved one in turn, in the ini's order */
static void profiles(void)
{
    char ssid[RC_PROFILES][33] = { "home", "cafe", "PSP-Pi" }, name[RC_PROFILES][33] = { "a", "b", "phone" };
    int saved[RC_PROFILES] = { 1, 1, 1 };
    rc_ssids l = { 0 };
    CHECK(rc_pick_profile(&l, ssid, name, saved, 0) == 1);          /* none named */
    rc_ssid_add(&l, "\r");
    CHECK(l.n == 0);
    rc_ssid_add(&l, "away\r");
    CHECK(rc_pick_profile(&l, ssid, name, saved, 3) == 1);          /* named, not saved */
    rc_ssid_add(&l, "phone");                                      /* by the connection's name */
    rc_ssid_add(&l, "home\r");
    rc_ssid_add(&l, "home");
    CHECK(l.n == 3);
    CHECK(rc_pick_profile(&l, ssid, name, saved, 0) == 3);
    CHECK(rc_pick_profile(&l, ssid, name, saved, 1) == 1);
    CHECK(rc_pick_profile(&l, ssid, name, saved, 2) == 3);
    rc_ssid_add(&l, "cafe");
    rc_ssid_add(&l, "one too many");
    CHECK(l.n == RC_SSIDS);
    saved[0] = saved[2] = 0;
    CHECK(rc_pick_profile(&l, ssid, name, saved, 5) == 2);
    saved[1] = 0;
    CHECK(rc_pick_profile(&l, ssid, name, saved, 0) == 1);          /* nothing saved at all */
}

int main(void)
{
    int i, n, total, none = 0;
    profiles();

    /* a good list: kept after the first boot */
    cut_at = 0;
    start("NEW");
    CHECK(boot() == 1 && is(LIST, "NEW") && is(ARMED, 0) && is(TRYING, 0) && threads == 1);
    CHECK(boot() == 1 && threads == 1 && is(LIST, "NEW"));

    /* a PC takes the stick (the XMB's USB Connection) before the check is over: no write until it is back */
    start("NEW");
    pc_after_fps = 3;
    CHECK(boot() == 1 && pc == 0 && pc_writes == 0 && is(LIST, "NEW") && is(TRYING, 0));

    /* a list that hangs: taken back on the second boot, which goes on without the other plugins */
    start("NEW hangs");
    CHECK(boot() == 0 && is(LIST, "NEW hangs") && is(TRYING, "OLD"));
    CHECK(boot() == 1 && held && is(LIST, "OLD") && is(FAILED, "NEW hangs") && is(TRYING, 0) && is(ARMED, 0) && is(NEWLIST, 0));
    CHECK(boot() == 1 && !held && is(LIST, "OLD"));
    total = writes;

    /* the same with the power lost at every write in turn: the PSP ends up on the old list, or
     * (between the two renames) without one, which boots too */
    for (n = 1; n <= total; n++) {
        cut_at = n;
        start("NEW hangs");
        for (i = 0; i < 8; i++) boot();
        CHECK(boot() == 1);
        CHECK((is(LIST, "OLD") || is(LIST, 0)));
        if (is(LIST, 0)) none++;
    }

    CHECK(none == 1);                           /* only that one moment */

    /* a good list and the power lost at every write: one of the two, never a broken one */
    for (n = 1; n <= 3; n++) {
        cut_at = n;
        start("NEW");
        for (i = 0; i < 6; i++) boot();
        CHECK(boot() == 1 && (is(LIST, "NEW") || is(LIST, "OLD")) && is(TRYING, 0));
    }

    /* card full: the bad list stays but its plugins are held, and the way back is not lost */
    cut_at = 0;
    start("NEW hangs");
    boot();
    failing = 1;
    CHECK(boot() == 1 && held && is(LIST, "NEW hangs") && is(TRYING, "OLD"));
    failing = 0;
    CHECK(boot() == 1 && held && is(LIST, "OLD"));

    /* a game before the XMB was checked: checked at the next XMB */
    start("NEW");
    CHECK(sceIoRename(ARMED, TRYING) == 0);
    api = 0x120;
    CHECK(boot() == 1 && is(TRYING, 0) && is(ARMED, "OLD") && is(LIST, "NEW"));
    api = 0x210;
    CHECK(boot() == 1 && is(TRYING, 0) && is(ARMED, 0) && is(LIST, "NEW"));

    /* hangs; then a boot without plugins (START) and a game: not taken for a good list */
    start("NEW hangs");
    CHECK(boot() == 0 && is(TRYING, "OLD"));
    api = 0x120;
    guard_boot();
    api = 0x210;
    CHECK(boot() == 0 && boot() == 1 && held && is(LIST, "OLD"));

    /* the stick is away when the XMB is found working: tried until it is back */
    start("NEW");
    away = 3;
    CHECK(boot() == 1 && is(TRYING, 0) && !away);

    /* switched off by its user a few seconds into a working XMB: not a hang, checked again at the next boot */
    start("NEW");
    off_after = 4;
    CHECK(boot() == -1 && is(TRYING, 0) && is(ARMED, "OLD") && is(LIST, "NEW"));
    CHECK(boot() == 1 && !held && is(LIST, "NEW") && is(ARMED, 0) && is(TRYING, 0) && !cb_slot && !cb_made);

    /* the same switch with a black screen: that is the hang, and the list is taken back */
    start("NEW hangs");
    black = 1;
    off_after = 4;
    xmb_ok = 1;
    memset(fd, 0, sizeof(fd));
    s_frames = s_rearmed = 0;
    if (!setjmp(power)) { guard_boot(); thread(0, 0); }
    CHECK(is(TRYING, "OLD") && is(ARMED, 0));
    black = 0;
    CHECK(boot() == 1 && held && is(LIST, "OLD") && is(FAILED, "NEW hangs"));

    /* switched off while the PC has the stick: nothing of ours is written */
    start("NEW");
    pc_after_fps = 50;
    off_after = 4;
    CHECK(boot() == -1 && pc_writes == 0 && is(TRYING, "OLD"));

    /* put to sleep and woken up: the check goes on and ends as usual */
    start("NEW");
    off_after = 4;
    sleeps = 1;
    asleep_armed = awake_trying = 0;
    CHECK(boot() == 1 && is(LIST, "NEW") && is(ARMED, 0) && is(TRYING, 0) && !cb_slot);
    CHECK(asleep_armed && awake_trying);

    /* it wakes up to a black screen and is switched off: a hang like any other, the list is taken back */
    start("NEW hangs");
    off_after = 4;
    sleeps = 2;
    xmb_ok = 1;
    memset(fd, 0, sizeof(fd));
    s_frames = s_rearmed = cb_slot = cb_made = 0;
    if (!setjmp(power)) { guard_boot(); thread(0, 0); }
    CHECK(asleep_armed && is(TRYING, "OLD") && is(ARMED, 0));
    black = 0;
    CHECK(boot() == 1 && held && is(LIST, "OLD") && is(FAILED, "NEW hangs"));

    /* nothing armed: nothing touched */
    start("NEW");
    sceIoRemove(ARMED);
    writes = 0;
    CHECK(boot() == 1 && !writes && !threads);

    /* SHA-1: known answers around the block size */
    static const struct { const char *unit; int times; const char *hex; } sha[] = {
        { "", 0, "da39a3ee5e6b4b0d3255bfef95601890afd80709" },
        { "abc", 1, "a9993e364706816aba3e25717850c26c9cd0d89d" },
        { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1, "84983e441c3bd26ebaae4aa1f95129e5e54670f1" },
        { "0123456701234567012345670123456701234567012345670123456701234567", 10, "dea356a2cddd90c7a7ecedc5ebb563934f460452" },
        { "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1, "c1c8bbdc22796e28c0e15163d20899b65621d65a" },
    };
    for (i = 0; i < 5; i++) {
        char text[4096] = "", hex[41];
        for (n = 0; n < sha[i].times; n++) strcat(text, sha[i].unit);
        put("ms0:/f", text);
        rc_req q = { 0, 46, 6, 0, 0 };
        rx = "ms0:/f";
        cmd_hash(&q);
        for (n = 0; n < 20; n++) sprintf(hex + 2 * n, "%02x", tx[n]);
        CHECK(status == (int)strlen(text) && !strcmp(hex, sha[i].hex));
    }

    /* RENAME */
    rc_req ask = { 0, 45, 0, 0, 0 };
    cmd_rename(&ask);
    CHECK(status == -2);
    rc_req r = { 0, 45, 6, 6, 0 };
    put("ms0:/f", "one"); put("ms0:/g", "two");
    rx = "ms0:/fms0:/g"; cmd_rename(&r);
    CHECK(status < 0 && is("ms0:/g", "two"));
    r.c = 1;
    rx = "ms0:/fms0:/g"; cmd_rename(&r);
    CHECK(status == 0 && is("ms0:/g", "one") && is("ms0:/f", 0));
    rx = "ms0:/fms0:/g"; cmd_rename(&r);
    CHECK(status < 0 && is("ms0:/g", "one"));       /* no source: the target stays */
    rx = "ms0:/gms0:/G"; cmd_rename(&r);
    CHECK(status == 0 && is("ms0:/g", "one"));      /* the same file, another case */

    /* SWAP */
    const char *names = "ms0:/n\nms0:/g\nms0:/o";
    rc_req w = { 0, 47, 20, 0, 0 };
    put("ms0:/n", "new");
    rx = names; cmd_swap(&w);
    CHECK(status == 0 && is("ms0:/g", "new") && is("ms0:/o", "one") && is("ms0:/n", 0));
    rx = names; cmd_swap(&w);
    CHECK(status < 0 && is("ms0:/g", "new") && is("ms0:/o", "one"));     /* nothing new: nothing moves */
    w.a = 13;
    rx = names; cmd_swap(&w);
    CHECK(status < 0 && is("ms0:/g", "new"));

    printf("%d checks, %d failed\n", checks, bad);
    return bad != 0;
}
