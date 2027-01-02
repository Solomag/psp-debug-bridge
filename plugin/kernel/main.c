/*
 * PSP Debug Bridge - kernel part (pspdb.prx, loaded by ARK from SEPLUGINS).
 *
 *  - hooks the button-reading functions (sceCtrl syscalls and, in the XMB,
 *    vshCtrlReadBufferPositive) and ORs in buttons sent from the PC;
 *  - exports a small syscall library (PspdbLib) to the user-mode
 *    network module pspdb_net.prx: read the displayed frame, set input,
 *    HOME / exit game;
 *  - serves the same commands over USB itself (usb_link.c), no network
 *    modules needed;
 *  - loads the PSP network modules and pspdb_net.prx (in games only
 *    after a delay, so the game reserves its memory first; not at all when
 *    the USB cable is in by then and usb_skips_wifi=1).
 *
 * Remote input always has a deadline: buttons are released by time even if
 * the network module or the connection dies.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspdisplay_kernel.h>
#include <psppower.h>
#include <pspinit.h>
#include <pspmodulemgr.h>
#include <pspsysmem_kernel.h>
#include <psputilsforkernel.h>
#include <systemctrl.h>
#include <systemctrl_se.h>
#include <psploadexec_kernel.h>
#include <string.h>
#include <stdarg.h>
#include <zlib.h>

#include "rc_protocol.h"
#include "rc_lib.h"
#include "kpriv.h"
#include "crash.h"

PSP_MODULE_INFO("Pspdb", PSP_MODULE_KERNEL, 2, 0);

#define XMB_DELAY_US  (8 * 1000 * 1000)
#define MAX_PATH_LEN  128

char g_dir[MAX_PATH_LEN] = "ms0:/SEPLUGINS/pspdb/";
static char g_log[MAX_PATH_LEN + 16];

static struct {
    int game_delay;      /* s */
    int min_memory_kb;
    int partition;
    int enabled_game;
    int enabled_hbw;     /* network in homebrew */
    int hbw_delay;       /* s */
    int hbw_reserve_kb;  /* held from start until the network loads */
    int battery_log;     /* s between battery.csv lines, 0 = off */
    char exclude[160];   /* comma-separated parts of EBOOT paths where we stay off */
    int usb;             /* USB link on */
    int usb_skips_wifi;  /* game / homebrew: no Wi-Fi when the USB link is up by then */
    int crash_log;       /* 0 off, 1 on unless another debugger's handler is in place, 2 on anyway */
    int trace;           /* 1: record allocations from the start (meminfo.c) */
    int trace_kb;        /* trace buffer, in kernel memory */
    int watchdog;        /* a hung PSP turns off and back on (watchdog.c) */
    int stay_awake;      /* no automatic sleep */
    int output_log;      /* 1: capture the program's own stdout/stderr (output.c) */
    int output_kb;       /* that ring buffer's size, KB (1..16) */
    int bright_value;    /* LCD brightness applied at start: -1 = leave it as the system set it */
    int bright_raw;      /* 0: bright_value is a level 0..3; 1: a raw brightness 0..100 */
} cfg = { 20, 300, PSP_MEMORY_PARTITION_USER, 1, 1, 10, 700, 60, "", 1, 1, 1, 0, 256, 0, 0, 1, 8, -1, 0 };
static SceUID g_reserve = -1;

/* ------------------------------------------------------------------ */
/* small helpers (kernel libc is minimal)                              */
/* ------------------------------------------------------------------ */

static int fmt_uint(char *o, unsigned int v, int base, int width)
{
    char t[12];
    int n = 0, i, k = 0;
    do { int d = v % base; t[n++] = d < 10 ? '0' + d : 'A' + d - 10; v /= base; } while (v);
    for (i = n; i < width; i++) o[k++] = '0';
    while (n) o[k++] = t[--n];
    return k;
}

/* %s %c %d %u %x %X, optional width with 0 padding (as in net/mini.c) */
int kvformat(char *out, int max, const char *f, va_list ap)
{
    int n = 0;
    if (max <= 0) return 0;
    for (; *f; f++) {
        if (*f != '%') { if (n + 1 < max) out[n] = *f; n++; continue; }
        f++;
        int zero = 0, width = 0;
        if (*f == '0') { zero = 1; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        char tmp[16];
        const char *s = tmp;
        int k = 0, i;
        if (*f == 's') { s = va_arg(ap, const char *); if (!s) s = "(null)"; k = strlen(s); }
        else if (*f == 'c') { tmp[0] = (char)va_arg(ap, int); k = 1; }
        else if (*f == 'd' || *f == 'u' || *f == 'x' || *f == 'X') {
            unsigned int v;
            int neg = 0, base = (*f == 'x' || *f == 'X') ? 16 : 10;
            if (*f == 'd') { int iv = va_arg(ap, int); if (iv < 0) { neg = 1; v = -iv; } else v = iv; }
            else v = va_arg(ap, unsigned int);
            char r[12];
            int m = 0;
            do { int d = v % base; r[m++] = d < 10 ? '0' + d : (*f == 'x' ? 'a' : 'A') + d - 10; v /= base; } while (v);
            if (neg) tmp[k++] = '-';
            while (m + k < width) tmp[k++] = zero ? '0' : ' ';
            while (m) tmp[k++] = r[--m];
        } else { tmp[0] = *f; k = 1; if (!*f) break; }
        for (i = 0; i < k; i++) { if (n + 1 < max) out[n] = s[i]; n++; }
    }
    out[n < max ? n : max - 1] = 0;
    return n;
}

int kformat(char *out, int max, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    int n = kvformat(out, max, f, ap);
    va_end(ap);
    return n;
}

void log_msg(const char *f, ...)
{
    char line[160];
    va_list ap;
    if (ms_taken()) return;     /* the Memory Stick is the PC's now */
    va_start(ap, f);
    int n = kvformat(line, sizeof(line) - 2, f, ap);
    va_end(ap);
    if (n > (int)sizeof(line) - 3) n = sizeof(line) - 3;
    line[n++] = '\r';
    line[n++] = '\n';
    SceUID fd = sceIoOpen(g_log, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, "[k] ", 4);
        sceIoWrite(fd, line, n);
        sceIoClose(fd);
    }
}

static int parse_int(const char *s)
{
    int v = 0, neg = 0;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

static void read_config(void)
{
    static char buf[8192];   /* the shipped ini is ~3.6 KB with comments */
    char path[MAX_PATH_LEN + 16];
    strcpy(path, g_dir);
    strcat(path, "pspdb.ini");
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return;
    int n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (n <= 0)
        return;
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
            const char *v = eq + 1;
            if (!strcmp(line, "game_delay")) cfg.game_delay = parse_int(v);
            else if (!strcmp(line, "min_memory_kb")) cfg.min_memory_kb = parse_int(v);
            else if (!strcmp(line, "partition")) cfg.partition = parse_int(v);
            else if (!strcmp(line, "games")) cfg.enabled_game = parse_int(v);
            else if (!strcmp(line, "homebrew")) cfg.enabled_hbw = parse_int(v);
            else if (!strcmp(line, "homebrew_delay")) cfg.hbw_delay = parse_int(v);
            else if (!strcmp(line, "homebrew_reserve_kb")) cfg.hbw_reserve_kb = parse_int(v);
            else if (!strcmp(line, "battery_log")) cfg.battery_log = parse_int(v);
            else if (!strcmp(line, "usb")) cfg.usb = parse_int(v);
            else if (!strcmp(line, "usb_skips_wifi")) cfg.usb_skips_wifi = parse_int(v);
            else if (!strcmp(line, "crash_log")) cfg.crash_log = parse_int(v);
            else if (!strcmp(line, "trace")) cfg.trace = parse_int(v);
            else if (!strcmp(line, "trace_kb")) cfg.trace_kb = parse_int(v);
            else if (!strcmp(line, "watchdog")) cfg.watchdog = parse_int(v);
            else if (!strcmp(line, "stay_awake")) cfg.stay_awake = parse_int(v);
            else if (!strcmp(line, "output_log")) cfg.output_log = parse_int(v);
            else if (!strcmp(line, "output_kb")) cfg.output_kb = parse_int(v);
            else if (!strcmp(line, "brightness")) {
                /* a level 0..3 (as the brightness button), or NN% for a raw value 0..100;
                 * empty or -1 = leave the brightness as the system set it */
                const char *s = v;
                int pct = 0, has = 0, k;
                while (*s == ' ') s++;
                for (k = 0; s[k] && s[k] != '\r'; k++) {
                    if (s[k] == '%') pct = 1;
                    else if (s[k] >= '0' && s[k] <= '9') has = 1;
                }
                cfg.bright_value = has ? parse_int(s) : -1;
                cfg.bright_raw = pct;
            }
            else if (!strcmp(line, "exclude")) {
                int k = 0;
                while (v[k] && v[k] != '\r' && k < (int)sizeof(cfg.exclude) - 1) { cfg.exclude[k] = v[k]; k++; }
                cfg.exclude[k] = 0;
            }
        }
        line = next;
    }
}

/* ------------------------------------------------------------------ */
/* remote input                                                        */
/* ------------------------------------------------------------------ */

#define REMOTE_MASK (PSP_CTRL_SELECT | PSP_CTRL_START | PSP_CTRL_UP | PSP_CTRL_RIGHT | \
                     PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | \
                     PSP_CTRL_TRIANGLE | PSP_CTRL_CIRCLE | PSP_CTRL_CROSS | PSP_CTRL_SQUARE | \
                     PSP_CTRL_HOME | PSP_CTRL_NOTE | PSP_CTRL_SCREEN | \
                     PSP_CTRL_VOLUP | PSP_CTRL_VOLDOWN)

static volatile unsigned int r_buttons;      /* held by the PC until r_deadline */
static volatile unsigned int r_deadline;     /* sceKernelGetSystemTimeLow() */
static volatile int          r_active;
static volatile unsigned char r_lx = 128, r_ly = 128, r_analog;
static volatile unsigned int r_make, r_break; /* edges not yet seen by a latch read */
static int g_hooks;

/* Current remote buttons; expires the hold lazily. */
static unsigned int remote_now(void)
{
    if (!r_active)
        return 0;
    if ((int)(sceKernelGetSystemTimeLow() - r_deadline) >= 0) {
        r_break |= r_buttons;
        r_active = 0;
        return 0;
    }
    return r_buttons;
}

static void apply(SceCtrlData *pad, int n, int negative)
{
    int i;
    if (n <= 0)
        return;
    unsigned int b = remote_now();
    if (!r_active)
        return;
    for (i = 0; i < n && i < 64; i++) {
        if (negative) pad[i].Buttons &= ~b;
        else          pad[i].Buttons |= b;
        if (r_analog) {
            pad[i].Lx = r_lx;
            pad[i].Ly = r_ly;
        }
    }
}

static void apply_latch(SceCtrlLatch *l, int consume)
{
    unsigned int b = remote_now();
    l->uiMake    |= r_make;
    l->uiBreak   |= r_break;
    l->uiPress   |= b;
    l->uiRelease &= ~b;
    if (consume) {
        r_make = 0;
        r_break = 0;
    }
}

static int (*o_peek_pos)(SceCtrlData *, int);
static int (*o_peek_neg)(SceCtrlData *, int);
static int (*o_read_pos)(SceCtrlData *, int);
static int (*o_read_neg)(SceCtrlData *, int);
static int (*o_peek_latch)(SceCtrlLatch *);
static int (*o_read_latch)(SceCtrlLatch *);
static int (*o_vsh_read)(SceCtrlData *, int);

static int h_peek_pos(SceCtrlData *p, int c) { int r = o_peek_pos(p, c); apply(p, r, 0); return r; }
static int h_peek_neg(SceCtrlData *p, int c) { int r = o_peek_neg(p, c); apply(p, r, 1); return r; }
static int h_read_pos(SceCtrlData *p, int c) { int r = o_read_pos(p, c); apply(p, r, 0); return r; }
static int h_read_neg(SceCtrlData *p, int c) { int r = o_read_neg(p, c); apply(p, r, 1); return r; }
static int h_vsh_read(SceCtrlData *p, int c) { int r = o_vsh_read(p, c); apply(p, r, 0); return r; }
/*
 * With the hijack, kernel modules (the HOME menu) call these too. Edges
 * (make/break) are kept for the game: a kernel caller sees only the held
 * buttons and never consumes the edges.
 */
static int user_caller(void) { return (pspSdkGetK1() & 0x100000) != 0; }
static void apply_latch_any(SceCtrlLatch *l, int consume)
{
    if (user_caller()) {
        apply_latch(l, consume);
    } else {
        unsigned int b = remote_now();
        l->uiPress   |= b;
        l->uiRelease &= ~b;
    }
}
static int h_peek_latch(SceCtrlLatch *l) { int r = o_peek_latch(l); if (r >= 0) apply_latch_any(l, 0); return r; }
static int h_read_latch(SceCtrlLatch *l) { int r = o_read_latch(l); if (r >= 0) apply_latch_any(l, 1); return r; }

/* what a game would read now, remote buttons included (macro.c) */
int ctrl_sample(SceCtrlData *pad)
{
    if (!o_peek_pos)
        return -1;
    int r = o_peek_pos(pad, 1);
    apply(pad, r, 0);
    return r;
}

static int hook_in(const char *mod, const char *lib, u32 nid, void *repl, void **orig)
{
    u32 f = sctrlHENFindFunction(mod, lib, nid);
    if (!f)
        return 0;
    *orig = (void *)f;
    sctrlHENPatchSyscall((void *)f, repl);
    g_hooks++;
    return 1;
}

/*
 * Hijacking the function itself (ARK >= 5.0) catches every caller: games
 * through syscalls and kernel modules such as the HOME menu (impose), which
 * call the driver directly. Without it we patch the syscall only.
 */
typedef struct { unsigned int instr[5]; unsigned int extra[3]; } PatchData;  /* SctrlFunctionPatchData */
static void (*s_hijack)(PatchData *, void *, void *, void **);
static PatchData s_patch[6];
static int s_npatch, g_hijacked;

static int hook_ctrl(u32 nid, void *repl, void **orig)
{
    u32 f = sctrlHENFindFunction("sceController_Service", "sceCtrl", nid);
    if (!f)
        return 0;
    if (s_hijack && s_npatch < 6) {
        s_hijack(&s_patch[s_npatch++], (void *)f, repl, orig);
        if (*orig) {
            g_hooks++;
            g_hijacked++;
            return 1;
        }
    }
    *orig = (void *)f;
    sctrlHENPatchSyscall((void *)f, repl);
    g_hooks++;
    return 1;
}

static void install_ctrl_hooks(void)
{
    s_hijack = (void *)sctrlHENFindFunction("SystemControl", "SystemCtrlForKernel", 0xDB39A3EC);
    /* user NIDs of the sceCtrl library (stable across firmwares) */
    hook_ctrl(0x3A622550, h_peek_pos,   (void **)&o_peek_pos);
    hook_ctrl(0xC152080A, h_peek_neg,   (void **)&o_peek_neg);
    hook_ctrl(0x1F803938, h_read_pos,   (void **)&o_read_pos);
    hook_ctrl(0x60B81F86, h_read_neg,   (void **)&o_read_neg);
    hook_ctrl(0xB1D0E5CD, h_peek_latch, (void **)&o_peek_latch);
    hook_ctrl(0x0B588501, h_read_latch, (void **)&o_read_latch);
    sceKernelDcacheWritebackAll();
    sceKernelIcacheInvalidateAll();
}

static void install_vsh_hook(void)
{
    /*
     * The XMB reads buttons through sceVshBridge, which calls the hijacked
     * driver functions anyway. Patching that syscall as well replaced ARK's
     * own hook on it: ARK's VSH menu (SELECT) stopped opening. Only without
     * the hijack (older CFW) is it needed.
     */
    if (o_vsh_read || g_hijacked)
        return;
    if (hook_in("sceVshBridge_Driver", "sceVshBridge", 0xC6395C03, h_vsh_read, (void **)&o_vsh_read)) {
        sceKernelDcacheWritebackAll();
        sceKernelIcacheInvalidateAll();
    }
}

/* ------------------------------------------------------------------ */
/* syscall library for pspdb_net.prx                              */
/* ------------------------------------------------------------------ */

static int user_range_ok(const void *p, unsigned int len)
{
    unsigned int a = (unsigned int)p;
    return a && !(a & 0x80000000) && !((a + len) & 0x80000000) && a + len >= a;
}

/* a buffer from the caller: any address from a kernel caller (our USB link, k1 = 0), else user memory only */
int caller_buf_ok(int k1, const void *p, unsigned int len)
{
    return (k1 & 0x100000) ? user_range_ok(p, len) : p != NULL;
}

static unsigned short c8888_to_565(unsigned int c)
{
    return (unsigned short)(((c >> 3) & 0x1F) | (((c >> 10) & 0x3F) << 5) | (((c >> 19) & 0x1F) << 11));
}

/*
 * The frame actually on screen. Games draw at a low priority; the HOME menu
 * and system dialogs set a higher-priority frame buffer on top of it, which
 * sceDisplayGetFrameBuf does not report. Priority 0 is the highest; the first
 * one that is set wins. Looked up by the old NID (ARK maps it to 6.60).
 */
static void top_frame(void **top, int *bw, int *pf)
{
    static int (*get_internal)(int, void **, int *, int *, int *);
    static int looked;
    int pri, sync;
    if (!looked) {
        get_internal = (void *)sctrlHENFindFunction("sceDisplay_Service", "sceDisplay_driver", 0x5B5AEFAD);
        looked = 1;
        log_msg("GetFrameBufferInternal %X", (u32)get_internal);
    }
    if (get_internal) {
        for (pri = 0; pri <= 2; pri++) {
            void *t = NULL;
            int w = 0, f = 0;
            if (get_internal(pri, &t, &w, &f, &sync) >= 0 && t && w >= 480) {
                static int last = -1;
                if (pri != last) { log_msg("frame: priority %d (%X, w %d, fmt %d)", pri, (u32)t, w, f); last = pri; }
                *top = t; *bw = w; *pf = f;
                return;
            }
        }
    }
    sceDisplayGetFrameBuf(top, bw, pf, PSP_DISPLAY_SETBUF_IMMEDIATE);
}

/*
 * Copy rows [y, y+n) of the displayed frame (480 wide) into dst as 16-bit
 * pixels; step 2 takes every other row and pixel (n / 2 rows of 240).
 * Returns the format of dst (RC_FMT_*) | src format << 8, or < 0.
 */
static int read_rows(int y, int n, void *dst, int step)
{
    int ret;
    void *top = NULL;
    int bw = 0, pf = 0;
    if (y < 0 || n <= 0 || y + n > 272) {
        ret = -1;
        goto out;
    }
    /*
     * Right after vblank the displayed buffer was just flipped in and stays
     * untouched for a whole frame. Read it fast through the cache (after
     * dropping stale lines) so the copy ends long before the next flip; slow
     * uncached reads overran the frame and caught half-drawn sprites.
     */
    sceDisplayWaitVblankStart();
    top_frame(&top, &bw, &pf);
    if (!top || bw < 480 || bw > 1024) {
        ret = -2;
        goto out;
    }
    unsigned int base = ((unsigned int)top & 0x1FFFFFFF) | 0x80000000;
    int bpp = pf == PSP_DISPLAY_PIXEL_FORMAT_8888 ? 4 : 2;
    if (n * bw * bpp > 16 * 1024)
        sceKernelDcacheWritebackInvalidateAll();   /* range bigger than the 16 KB cache */
    else
        sceKernelDcacheWritebackInvalidateRange((void *)(base + y * bw * bpp), n * bw * bpp);
    unsigned short *d = (unsigned short *)dst;
    int row, x;
    if (pf == PSP_DISPLAY_PIXEL_FORMAT_8888) {
        for (row = 0; row < n; row += step) {
            const unsigned int *s = (const unsigned int *)(base + (y + row) * bw * 4);
            for (x = 0; x < 480; x += step)
                *d++ = c8888_to_565(s[x]);
        }
        ret = RC_FMT_565 | (pf << 8);
    } else if (step == 2) {
        for (row = 0; row < n; row += 2) {
            const unsigned short *s = (const unsigned short *)(base + (y + row) * bw * 2);
            for (x = 0; x < 480; x += 2)
                *d++ = s[x];
        }
        ret = pf | (pf << 8);
    } else {
        for (row = 0; row < n; row++) {
            memcpy(d, (const void *)(base + (y + row) * bw * 2), 480 * 2);
            d += 480;
        }
        ret = pf | (pf << 8);
    }
out:
    return ret;
}

int rcReadRows(int y, int n, void *dst)
{
    int k1 = pspSdkSetK1(0);
    int ret = caller_buf_ok(k1, dst, n * 480 * 2) ? read_rows(y, n, dst, 1) : -1;
    pspSdkSetK1(k1);
    return ret;
}

/*
 * Screenshot compressed here, in kernel memory: games leave too little user
 * memory for zlib and a frame copy. rcShotBegin grabs the frame (whole when
 * there is room, else strip by strip from the display), rcShotRead hands out
 * the zlib stream piece by piece, rcShotEnd frees everything.
 *
 * Delta shots (live view, video) send only the 16x16 screen tiles that changed
 * since the previous delta shot: a hash per tile is kept instead of a previous
 * frame, which a game often has no memory for.
 */
#define SHOT_W 480
#define SHOT_H 272
#define SHOT_STRIP 16
#define Z_ARENA_SIZE (48 * 1024)     /* deflate with a 4 KB window takes about 40 */
#define STRIP_BYTES (2 * SHOT_W * SHOT_STRIP * 2)
#define SHOT_KEEP_FREE (200 * 1024)   /* leave the game this much kernel memory */
#define TILE 16                       /* source pixels; a tile row is one strip */
#define TILES_X (SHOT_W / TILE)
#define TILES_Y (SHOT_H / TILE)
/* source rows read at once when there is no room for the whole frame: each read
 * waits for a vblank; the strip buffer holds two full bands or eight half-size ones */
#define STRIP_ROWS (s_half ? 8 * SHOT_STRIP : 2 * SHOT_STRIP)

static SceUID s_zblk = -1, s_fblk = -1;
static unsigned char *s_arena;
static unsigned int s_used;
static unsigned short *s_frame, *s_strip;
static z_stream s_z;
static int s_y, s_done, s_active, s_half, s_eof;

static unsigned int s_hash[TILES_Y][TILES_X];
static unsigned int s_seq;            /* the delta shot the hashes are of, 0: none */
static int s_delta, s_key, s_row, s_fmt, s_fmt0;
static unsigned int s_mask, s_mask_out;
static const unsigned short *s_rowp;
static unsigned short s_tile[TILE * TILE];

/* bytes of n source rows in the shot (half size: n / 2 rows of 240) */
static unsigned int shot_bytes(int n) { return s_half ? n / 2 * (SHOT_W / 2) * 2 : n * SHOT_W * 2; }

/* Next strip of the frame into s_strip and the deflate input */
static int next_strip(void)
{
    int n = SHOT_H - s_y < STRIP_ROWS ? SHOT_H - s_y : STRIP_ROWS;
    int r = read_rows(s_y, n, s_strip, s_half ? 2 : 1);
    if (r < 0)
        return r;
    s_z.next_in = (Bytef *)s_strip;
    s_z.avail_in = shot_bytes(n);
    s_y += n;
    return r;
}

/* The changed tiles of tile row s_row (pixels at s_rowp), and remember them */
static unsigned int row_mask(void)
{
    int w = s_half ? SHOT_W / 2 : SHOT_W, th = s_half ? TILE / 2 : TILE;
    unsigned int mask = 0;
    int t, y, x;
    for (t = 0; t < TILES_X; t++) {
        unsigned int h = 0x811C9DC5u ^ s_fmt ^ (s_half << 16);
        for (y = 0; y < th; y++) {
            const unsigned int *p = (const unsigned int *)(s_rowp + y * w + t * th);
            for (x = 0; x < th / 2; x++) {
                h += p[x] * 0x85EBCA77u;          /* an xxHash32 round */
                h = (h << 13 | h >> 19) * 0x9E3779B1u;
            }
        }
        if (s_key || h != s_hash[s_row][t]) mask |= 1u << t;
        s_hash[s_row][t] = h;
    }
    return mask;
}

/*
 * Next piece of a delta shot as the deflate input: for every tile row a 32-bit
 * mask of changed tiles, then those tiles left to right.
 */
static int delta_input(void)
{
    int w = s_half ? SHOT_W / 2 : SHOT_W, th = s_half ? TILE / 2 : TILE;
    if (s_mask == 0) {
        if (s_frame) {
            s_rowp = s_frame + s_row * th * w;
        } else {
            int bands = STRIP_ROWS / TILE;
            /* the first strip is already there (rcShotBegin) */
            if (s_row > 0 && s_row % bands == 0) {
                int y = s_row * TILE;
                int r = read_rows(y, SHOT_H - y < STRIP_ROWS ? SHOT_H - y : STRIP_ROWS,
                                  s_strip, s_half ? 2 : 1);
                if (r < 0) return r;
                s_fmt = r;
                /* the reply's header has the first strip's format: the PC draws
                 * these wrong once, so the next shot sends everything */
                if (r != s_fmt0) s_seq = 0;
            }
            s_rowp = s_strip + (s_row % bands) * th * w;
        }
        s_mask = s_mask_out = row_mask();
        s_z.next_in = (Bytef *)&s_mask_out;
        s_z.avail_in = sizeof(s_mask_out);
    } else {
        int t = 0, y;
        while (!(s_mask >> t & 1)) t++;
        for (y = 0; y < th; y++)
            memcpy(s_tile + y * th, s_rowp + y * w + t * th, th * 2);
        s_mask &= s_mask - 1;
        s_z.next_in = (Bytef *)s_tile;
        s_z.avail_in = th * th * 2;
    }
    if (s_mask == 0 && ++s_row == TILES_Y) s_eof = 1;
    return 0;
}

static voidpf s_zalloc(voidpf o, uInt items, uInt size)
{
    (void)o;
    unsigned int n = (items * size + 15) & ~15u;
    if (s_used + n > Z_ARENA_SIZE) return Z_NULL;
    voidpf r = s_arena + s_used;
    s_used += n;
    return r;
}
static void s_zfree(voidpf o, voidpf a) { (void)o; (void)a; }

static void shot_free(void)
{
    if (s_active) deflateEnd(&s_z);
    s_active = 0;
    if (s_fblk >= 0) sceKernelFreePartitionMemory(s_fblk);
    if (s_zblk >= 0) sceKernelFreePartitionMemory(s_zblk);
    s_fblk = s_zblk = -1;
    s_frame = NULL;
}

static SceUID kalloc(const char *name, unsigned int size, void **addr)
{
    SceUID b = sceKernelAllocPartitionMemory(1, name, PSP_SMEM_High, size, NULL);
    *addr = b >= 0 ? sceKernelGetBlockHeadAddr(b) : NULL;
    return b;
}

/*
 * flags: RC_SHOT_HALF 240 x 136 (live view), RC_SHOT_DELTA only the changed tiles.
 * A delta shot: have = the number of the delta shot the PC's picture is of (0: none),
 * next = the number of this one. Any other have than the last next sends every tile,
 * so a lost reply or a second viewer cannot leave stale tiles.
 */
int rcShotBegin(int flags, unsigned int have, unsigned int next)
{
    int k1 = pspSdkSetK1(0);
    int ret;
    void *a;
    shot_free();
    s_half = (flags & RC_SHOT_HALF) != 0;
    s_delta = (flags & RC_SHOT_DELTA) != 0;
    s_zblk = kalloc("rc_z", Z_ARENA_SIZE + STRIP_BYTES, &a);
    if (s_zblk < 0) {
        /* PSPLink and the trace buffer can leave the kernel partition without
         * room: borrow user memory until rcShotEnd */
        s_zblk = sceKernelAllocPartitionMemory(2, "rc_z", PSP_SMEM_High, Z_ARENA_SIZE + STRIP_BYTES, NULL);
        a = s_zblk >= 0 ? sceKernelGetBlockHeadAddr(s_zblk) : NULL;
    }
    if (s_zblk < 0) { ret = s_zblk; goto out; }
    s_arena = a;
    s_strip = (unsigned short *)(s_arena + Z_ARENA_SIZE);
    s_used = 0;
    /* the whole frame in one go when there is room (a half frame is 64 KB): strips wait a vblank each */
    if (sceKernelPartitionMaxFreeMemSize(1) > shot_bytes(SHOT_H) + SHOT_KEEP_FREE) {
        s_fblk = kalloc("rc_frame", shot_bytes(SHOT_H), &a);
        s_frame = s_fblk >= 0 ? a : NULL;
    }
    memset(&s_z, 0, sizeof(s_z));
    s_y = 0;
    s_eof = 0;
    if (s_frame) {
        ret = read_rows(0, SHOT_H, s_frame, s_half ? 2 : 1);
        s_z.next_in = (Bytef *)s_frame;
        s_z.avail_in = shot_bytes(SHOT_H);
        s_y = SHOT_H;
        s_eof = 1;
    } else {
        ret = next_strip();
    }
    if (ret < 0) { shot_free(); goto out; }
    s_z.zalloc = s_zalloc;
    s_z.zfree = s_zfree;
    int zr = deflateInit2(&s_z, 1, Z_DEFLATED, 12, 5, Z_DEFAULT_STRATEGY);
    if (zr != Z_OK) { log_msg("deflateInit2 %d", zr); shot_free(); ret = -100 + zr; goto out; }
    s_active = 1;
    s_done = 0;
    if (s_delta) {
        /* delta_input hands out the input itself; strips are read by it */
        s_z.avail_in = 0;
        s_eof = 0;
        s_row = 0;
        s_mask = 0;
        s_fmt = s_fmt0 = ret;
        s_key = !have || have != s_seq;
        s_seq = next;
    }
out:
    pspSdkSetK1(k1);
    return ret;
}

/* Next piece of the zlib stream into dst: bytes written, 0 at the end, < 0 error */
int rcShotRead(void *dst, int max)
{
    int k1 = pspSdkSetK1(0);
    int ret = 0;
    if (!s_active || max <= 0 || !caller_buf_ok(k1, dst, max)) { ret = s_done ? 0 : -1; goto out; }
    s_z.next_out = dst;
    s_z.avail_out = max;
    while (s_z.avail_out && !s_done) {
        if (s_z.avail_in == 0 && !s_eof) {
            if (s_delta) {
                if (delta_input() < 0) { s_seq = 0; ret = -2; goto out; }
            } else {
                if (next_strip() < 0) { ret = -2; goto out; }
                s_eof = s_y >= SHOT_H;
            }
        }
        int zr = deflate(&s_z, s_eof ? Z_FINISH : Z_NO_FLUSH);
        if (zr == Z_STREAM_END) s_done = 1;
        else if (zr != Z_OK && zr != Z_BUF_ERROR) { ret = -3; goto out; }
    }
    ret = max - s_z.avail_out;
out:
    pspSdkSetK1(k1);
    return ret;
}

int rcShotEnd(void)
{
    int k1 = pspSdkSetK1(0);
    shot_free();
    pspSdkSetK1(k1);
    return 0;
}

/* zlib's default allocator is never used (zalloc is always set) */
void *malloc(unsigned int n) { (void)n; return NULL; }
void *calloc(unsigned int a, unsigned int b) { (void)a; (void)b; return NULL; }
void free(void *p) { (void)p; }

/*
 * The hooks above only change what a button read returns. A button callback
 * (TempAR's menu key) is called by the driver itself from what it sampled, so
 * the same buttons are also given to the driver as emulated kernel buttons.
 * The driver never drops those by itself: an alarm does, on the deadline.
 */
#define EMU_SLOT 3
static int (*s_emulate)(unsigned char slot, unsigned int user, unsigned int kernel, unsigned int samples);
static SceUID s_emu_alarm;

static SceUInt emu_release(void *arg)
{
    (void)arg;
    s_emulate(EMU_SLOT, 0, 0, 0);
    s_emu_alarm = 0;
    return 0;
}

static void emulate_buttons(unsigned int buttons, unsigned int ms)
{
    if (!s_emulate) {
        s_emulate = (void *)sctrlHENFindFunction("sceController_Service", "sceCtrl_driver", 0x5130DAE3);
        if (!s_emulate)
            return;
    }
    unsigned int intr = sceKernelCpuSuspendIntr();
    if (s_emu_alarm > 0)
        sceKernelCancelAlarm(s_emu_alarm);
    s_emu_alarm = 0;
    if (!buttons || !ms) {
        s_emulate(EMU_SLOT, 0, 0, 0);
    } else {
        s_emulate(EMU_SLOT, 0, buttons, 1);
        s_emu_alarm = sceKernelSetAlarm(ms * 1000, emu_release, NULL);
        if (s_emu_alarm <= 0)             /* nothing would ever release them */
            s_emulate(EMU_SLOT, 0, 0, 0);
    }
    sceKernelCpuResumeIntr(intr);
}

/* Hold buttons for ms milliseconds. analog: lx | ly << 8 | on << 16. */
int rcInput(unsigned int buttons, unsigned int ms, unsigned int analog)
{
    int k1 = pspSdkSetK1(0);
    if (ms > RC_MAX_HOLD_MS)
        ms = RC_MAX_HOLD_MS;
    buttons &= REMOTE_MASK;
    /* in one piece: a read of the buttons in between would see them let go for a moment */
    int intr = sceKernelCpuSuspendIntr();
    unsigned int prev = remote_now();
    r_active = 0;
    r_buttons = buttons;
    r_lx = analog & 0xFF;
    r_ly = (analog >> 8) & 0xFF;
    r_analog = (analog >> 16) & 1;
    r_make |= buttons & ~prev;
    r_break |= prev & ~buttons;
    r_deadline = sceKernelGetSystemTimeLow() + ms * 1000;
    r_active = ms > 0;
    sceKernelCpuResumeIntr(intr);
    emulate_buttons(buttons, ms);
    scePowerTick(PSP_POWER_TICK_ALL);
    pspSdkSetK1(k1);
    return 0;
}

int rcPowerTick(void)
{
    int k1 = pspSdkSetK1(0);
    scePowerTick(PSP_POWER_TICK_ALL);
    pspSdkSetK1(k1);
    return 0;
}

/* Open the HOME menu (games). Returns < 0 if not available. */
int rcHome(void)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1;
    int (*home)(int) = (void *)sctrlHENFindFunction("sceImpose_Driver", "sceImpose_driver", 0x381BD9E7);
    if (home)
        ret = home(1);
    pspSdkSetK1(k1);
    return ret;
}

int rcExitGame(void)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1;
    if (sceKernelInitApitype() < 0x200)
        ret = sctrlKernelExitVSH(NULL);
    pspSdkSetK1(k1);
    return ret;
}

/*
 * scePower functions by their user NIDs (stable across firmwares; the SDK's
 * kernel stubs for 6.60 do not cover them all). -0x7FFF if not found.
 */
static int power_call(u32 nid)
{
    int (*f)(void) = (void *)sctrlHENFindFunction("scePower_Service", "scePower", nid);
    return f ? f() : -0x7FFF;
}

/*
 * Resolve a sceNet_lib function (module sceNet_Library) by its Sony NID, for the
 * Wi-Fi module to call in its own user context. 0 if the net stack is not up or
 * the export is not found (the caller then leaves WLAN power-save alone).
 *   which 0: sceNetConfig80211SetPowerSave(const char *ifname, int on)
 *   which 1: sceNetConfig80211GetPowerSave(const char *ifname, int *out)
 * Used only for wifi_fast=1, to drop infrastructure power-save while a client is
 * served: with it on, input waits on the beacon (p90 ~0.5 s, up to ~3 s).
 */
unsigned int rcNetFn(int which)
{
    /* The Config80211 exports live in pspnet.prx (module sceNet_Library). Its
     * library name is not certain across firmwares, so try the likely ones. */
    static const char *libs[] = { "sceNet_lib", "sceNet", "sceNetConfig" };
    u32 nid = which == 0 ? 0x891723D5u     /* sceNetConfig80211SetPowerSave */
            : which == 1 ? 0x0DFF67F9u     /* sceNetConfig80211GetPowerSave */
            : 0u;
    int i;
    unsigned int a;
    if (!nid)
        return 0;
    for (i = 0; i < (int)(sizeof(libs) / sizeof(libs[0])); i++) {
        a = (unsigned int)sctrlHENFindFunction("sceNet_Library", (char *)libs[i], nid);
        if (a)
            return a;
    }
    return 0;
}

/*
 * Reboot / launch run in a kernel thread after a short pause, so the
 * network module has time to send its reply first.
 */
static char s_run_path[MAX_PATH_LEN + 128];
static int s_run_kind;   /* RC_RUN_* or -1 - RC_REBOOT_* */

static int launch_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    sceKernelDelayThread(500 * 1000);
    int kind = s_run_kind, r = -1;
    if (kind == RC_RUN_EBOOT || kind == RC_RUN_ISO) {
        struct SceKernelLoadExecVSHParam param;
        memset(&param, 0, sizeof(param));
        param.size = sizeof(param);
        if (kind == RC_RUN_EBOOT) {
            param.args = strlen(s_run_path) + 1;
            param.argp = s_run_path;
            param.key = "game";
            log_msg("run eboot %s", s_run_path);
            r = sctrlKernelLoadExecVSHWithApitype(PSP_INIT_APITYPE_MS2, s_run_path, &param);
        } else {
            /* the way ARK's own menu starts an ISO: Inferno driver, UMD emulation */
            static char disc[] = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";
            param.args = sizeof(disc);
            param.argp = disc;
            param.key = "umdemu";
            log_msg("run iso %s", s_run_path);
            sctrlSESetBootConfFileIndex(MODE_INFERNO);
            sctrlSESetUmdFile(s_run_path);
            r = sctrlKernelLoadExecVSHWithApitype(PSP_INIT_APITYPE_UMD_EMU_MS1, s_run_path, &param);
        }
    } else if (kind == -1 - RC_REBOOT_XMB) {
        log_msg("exit to xmb");
        r = sctrlKernelExitVSH(NULL);
    } else if (kind == -1 - RC_REBOOT_COLD) {
        /* no kernel stub in the SDK: take it by its (stable) user NID */
        int (*cold)(int) = (void *)sctrlHENFindFunction("scePower_Service", "scePower", 0x0442D852);
        log_msg("cold reset %X", (u32)cold);
        r = cold ? cold(0) : -1;
    } else if (kind == -1 - RC_REBOOT_OFF) {
        log_msg("power off");
        r = power_call(0x2B7C7CF4);   /* scePowerRequestStandby */
    }
    log_msg("  -> %X", r);
    return sceKernelExitDeleteThread(0);
}

static int start_launch(int kind)
{
    SceUID th = sceKernelCreateThread("rc_launch", launch_thread, 0x10, 0x1000, 0, NULL);
    if (th < 0)
        return th;
    s_run_kind = kind;
    return sceKernelStartThread(th, 0, NULL);
}

/* Start an EBOOT (homebrew) or an ISO from the Memory Stick. */
int rcRun(const char *path, int kind)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1, i;
    if ((kind == RC_RUN_EBOOT || kind == RC_RUN_ISO) && caller_buf_ok(k1, path, 1)) {
        int ended = 0;
        for (i = 0; i < (int)sizeof(s_run_path) - 1 && caller_buf_ok(k1, path + i, 1); i++) {
            if (!path[i]) { ended = 1; break; }
            s_run_path[i] = path[i];
        }
        s_run_path[i] = 0;
        SceIoStat st;
        memset(&st, 0, sizeof(st));
        if (i == 0 || !ended)
            ret = -2;                       /* empty or too long */
        else if ((ret = sceIoGetstat(s_run_path, &st)) >= 0)
            ret = start_launch(kind);
    }
    pspSdkSetK1(k1);
    return ret;
}

int rcReboot(int mode)
{
    int k1 = pspSdkSetK1(0);
    int ret = (mode == RC_REBOOT_XMB || mode == RC_REBOOT_COLD || mode == RC_REBOOT_OFF)
              ? start_launch(-1 - mode) : -1;
    pspSdkSetK1(k1);
    return ret;
}

/* System info into out[0..n): see RC_INFO_* in rc_protocol.h. Returns count. */
int rcInfo(int *out, int n)
{
    int k1 = pspSdkSetK1(0);
    int v[RC_INFO_COUNT], i;
    v[RC_INFO_BATT_PERCENT] = power_call(0x2085D15D);   /* scePowerGetBatteryLifePercent */
    v[RC_INFO_BATT_MINUTES] = power_call(0x8EFB3FA2);   /* scePowerGetBatteryLifeTime */
    v[RC_INFO_BATT_MV]      = power_call(0x483CE86B);   /* scePowerGetBatteryVolt */
    v[RC_INFO_BATT_TEMP]    = power_call(0x28E12023);   /* scePowerGetBatteryTemp */
    v[RC_INFO_BATT_EXISTS]  = power_call(0x0AFD0D8B);   /* scePowerIsBatteryExist */
    v[RC_INFO_BATT_FULL_MAH]   = power_call(0xFD18A0FF); /* scePowerGetBatteryFullCapacity */
    v[RC_INFO_BATT_REMAIN_MAH] = power_call(0x94F5A53F); /* scePowerGetBatteryRemainCapacity */
    v[RC_INFO_CHARGING]     = power_call(0x1E490401);   /* scePowerIsBatteryCharging */
    v[RC_INFO_AC]           = power_call(0x87440F5E);   /* scePowerIsPowerOnline */
    v[RC_INFO_CPU_MHZ]      = power_call(0xFEE03A2F);   /* scePowerGetCpuClockFrequency */
    v[RC_INFO_BUS_MHZ]      = power_call(0x478FE6F5);   /* scePowerGetBusClockFrequency */
    v[RC_INFO_FW]           = sceKernelDevkitVersion();
    v[RC_INFO_HEN]          = sctrlHENGetVersion();
    v[RC_INFO_HEN_MINOR]    = sctrlHENGetMinorVersion();
    v[RC_INFO_APITYPE]      = sceKernelInitApitype();
    v[RC_INFO_KFREE_KB]     = (int)(sceKernelPartitionMaxFreeMemSize(PSP_MEMORY_PARTITION_KERNEL) / 1024);
    v[RC_INFO_USB_CHARGE]   = 0;                        /* usb_charge removed */
    v[RC_INFO_XMB_USB_CHARGE] = 0;
    v[RC_INFO_MODEL]        = sceKernelGetModel();
    {
        /* the Wi-Fi address from the PSP's idstorage (leaf 0x44), else from the WLAN driver */
        unsigned char mac[8];
        int (*look)(u16, u32, void *, u32) = (void *)sctrlHENFindFunction("sceIdStorage_Service", "sceIdStorage_driver", 0x6FE062D1);
        int (*wlan)(unsigned char *) = (void *)sctrlHENFindFunction("sceWlan_Driver", "sceWlanDrv", 0x0C622081);
        int r = -1;
        memset(mac, 0, sizeof(mac));
        if (look) r = look(0x44, 0, mac, 6);
        if (r < 0 && wlan) r = wlan(mac);
        if (r >= 0 && !(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5])) r = -1;
        v[RC_INFO_MAC_LO] = (int)(mac[0] | mac[1] << 8 | mac[2] << 16 | (u32)mac[3] << 24);
        v[RC_INFO_MAC_HI] = r < 0 ? -1 : (mac[4] | mac[5] << 8);
    }
    if (n > RC_INFO_COUNT) n = RC_INFO_COUNT;
    if (n <= 0 || !caller_buf_ok(k1, out, n * 4))
        n = -1;
    else
        for (i = 0; i < n; i++) out[i] = v[i];
    pspSdkSetK1(k1);
    return n;
}

/*
 * Screen on/off with Wi-Fi left on (the PSP cannot wake from sleep over the
 * network). Brightness 0 switches the backlight off. Looked up at run time
 * by the old NIDs (ARK's resolver maps them to 6.60): if missing, -1.
 */
static int s_saved_brightness = -1;

int rcScreen(int on)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1;
    void (*set)(int, int) = (void *)sctrlHENFindFunction("sceDisplay_Service", "sceDisplay_driver", 0x9E3C6DC6);
    void (*get)(int *, int *) = (void *)sctrlHENFindFunction("sceDisplay_Service", "sceDisplay_driver", 0x31C4BAA8);
    if (set) {
        int level = 0, unk = 0;
        if (get) get(&level, &unk);
        if (!on) {
            if (level > 0) s_saved_brightness = level;
            set(0, 0);
            ret = 0;
        } else if (get && level > 0) {
            ret = 1;   /* already on: keep the user's brightness, but wake an idle backlight */
            scePowerTick(PSP_POWER_TICK_ALL);
        } else {
            set(s_saved_brightness > 0 ? s_saved_brightness : 72, 0);
            ret = 1;
            scePowerTick(PSP_POWER_TICK_ALL);
        }
    }
    log_msg("screen %d: set %X get %X -> %d", on, (u32)set, (u32)get, ret);
    pspSdkSetK1(k1);
    return ret;
}

/*
 * LCD brightness. The 4 levels match the PSP's own brightness button (the impose
 * module maps them to these values; level 3, 100, is normally only reachable on AC
 * power, so the system caps it to 72 on battery). raw != 0: the value is a 0..100
 * percentage passed straight to the display driver, for fine control.
 */
static const int s_bright_levels[4] = { 24, 40, 72, 100 };

int rcBright(int value, int raw)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1, level = -1;
    void (*set)(int, int) = (void *)sctrlHENFindFunction("sceDisplay_Service", "sceDisplay_driver", 0x9E3C6DC6);
    if (raw) {
        level = value < 0 ? 0 : value > 100 ? 100 : value;
    } else if (value >= 0 && value <= 3) {
        level = s_bright_levels[value];
    }
    if (set && level >= 0) {
        set(level, 0);
        if (level > 0) s_saved_brightness = level;   /* so a later `screen on` restores this */
        scePowerTick(PSP_POWER_TICK_ALL);
        ret = level;
    }
    log_msg("bright %d raw %d: set %X level %d -> %d", value, raw, (u32)set, level, ret);
    pspSdkSetK1(k1);
    return ret;
}

/*
 * Turn the LCD panel itself off or on, with Wi-Fi and the rest of the system left
 * running. Unlike rcScreen (which only drops the backlight with brightness 0, the
 * panel still refreshing), this depowers the panel: sceDisplayDisable() clears the
 * display-enable flag and the driver's vblank handler then drops the panel's power
 * line (GPIO port bit 1), so a still image cannot burn in. We also take the backlight
 * to 0 for a fully dark, power-saving state, and restore it on wake. Looked up by the
 * old NIDs (ARK maps them to 6.60): if missing, -1. Returns the new state (1/0).
 */
int rcPanel(int on)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1;
    void (*set)(int, int) = (void *)sctrlHENFindFunction("sceDisplay_Service", "sceDisplay_driver", 0x9E3C6DC6);
    void (*get)(int *, int *) = (void *)sctrlHENFindFunction("sceDisplay_Service", "sceDisplay_driver", 0x31C4BAA8);
    int (*enable)(void)  = (void *)sctrlHENFindFunction("sceDisplay_Service", "sceDisplay_driver", 0x432D133F);
    int (*disable)(void) = (void *)sctrlHENFindFunction("sceDisplay_Service", "sceDisplay_driver", 0x681EE6A7);
    if (enable && disable) {
        if (!on) {
            if (set) {
                int level = 0, unk = 0;
                if (get) get(&level, &unk);
                if (level > 0) s_saved_brightness = level;
                set(0, 0);          /* backlight off */
            }
            disable();              /* depower the panel: nothing can burn in */
            ret = 0;
        } else {
            enable();               /* repower the panel */
            if (set) set(s_saved_brightness > 0 ? s_saved_brightness : 72, 0);   /* backlight back */
            scePowerTick(PSP_POWER_TICK_ALL);
            ret = 1;
        }
    }
    log_msg("panel %d: en %X dis %X set %X -> %d", on, (u32)enable, (u32)disable, (u32)set, ret);
    pspSdkSetK1(k1);
    return ret;
}

/*
 * Module and thread list for `psp ps`, one line per call (see rc_protocol.h).
 * idx 0 takes a fresh id list; later calls walk it.
 */
static int format(char *out, int max, const char *f, ...);
#define PS_MAX 256
static SceUID s_ps_ids[PS_MAX];
static int s_ps_n, s_ps_kind = -1;

static void copy_name(char *d, const char *s, int max)
{
    int i;
    for (i = 0; i < max - 1 && s[i]; i++)
        d[i] = (s[i] == '|' || s[i] < ' ') ? '_' : s[i];
    d[i] = 0;
}

int rcPsItem(int kind, int idx, char *out, int max)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1;
    char line[160];
    if ((kind != RC_PS_MODULES && kind != RC_PS_THREADS) || idx < 0 || max < 2 || !caller_buf_ok(k1, out, max))
        goto out;
    if (idx == 0) {
        int n = 0, i;
        s_ps_kind = kind;
        memset(s_ps_ids, 0, sizeof(s_ps_ids));
        if (kind == RC_PS_MODULES) {
            u32 cnt = 0;
            /* size in bytes here (64 ids came back for 256); cnt is the total, filled or not */
            ret = sceKernelGetModuleIdListForKernel(s_ps_ids, sizeof(s_ps_ids), &cnt, 0);
            n = (int)cnt;
        } else {
            /* entries here, per the SDK (if it is bytes too, fewer come back: still inside the buffer) */
            ret = sceKernelGetThreadmanIdList(SCE_KERNEL_TMID_Thread, s_ps_ids, PS_MAX, &n);
        }
        if (ret < 0) { s_ps_n = 0; goto out; }
        n = n < 0 ? 0 : n > PS_MAX ? PS_MAX : n;
        /* the count may be the total, not what was filled: stop at the first empty entry */
        for (i = 0; i < n && s_ps_ids[i] > 0; i++)
            ;
        s_ps_n = i;
    }
    if (kind != s_ps_kind) { ret = -1; goto out; }
    if (idx >= s_ps_n) { ret = 0; goto out; }
    SceUID id = s_ps_ids[idx];
    char name[33];
    int n;
    if (kind == RC_PS_MODULES) {
        SceKernelModuleInfo mi;
        memset(&mi, 0, sizeof(mi));
        mi.size = sizeof(mi);
        if (sceKernelQueryModuleInfo(id, &mi) < 0) {
            n = format(line, sizeof(line), "M|%x|(gone)|0|0|0|0|0\n", id);
        } else {
            char raw[29];
            memcpy(raw, mi.name, 28);
            raw[28] = 0;
            copy_name(name, raw, sizeof(name));
            n = format(line, sizeof(line), "M|%x|%s|%x|%x|%x|%x|%x\n", id, name, mi.text_addr, mi.text_size,
                       mi.data_size, mi.bss_size, mi.attribute);
        }
    } else {
        SceKernelThreadInfo ti;
        memset(&ti, 0, sizeof(ti));
        ti.size = sizeof(ti);
        if (sceKernelReferThreadStatus(id, &ti) < 0) {
            n = format(line, sizeof(line), "T|%x|(gone)|0|0|0|0|0|0|0|0|0\n", id);
        } else {
            char raw[33];
            memcpy(raw, ti.name, 32);
            raw[32] = 0;
            copy_name(name, raw, sizeof(name));
            n = format(line, sizeof(line), "T|%x|%s|%x|%x|%x|%x|%x|%x|%x|%x|%x\n", id, name, ti.currentPriority,
                       ti.status, ti.attr, ti.stackSize, ti.waitType, (u32)ti.stack, (u32)ti.gpReg,
                       (u32)ti.entry, ti.initPriority);
        }
    }
    if (n > max - 1) n = max - 1;
    memcpy(out, line, n);
    out[n] = 0;
    ret = n;
out:
    pspSdkSetK1(k1);
    return ret;
}

/*
 * Load / start or stop / unload a .prx from the Memory Stick. The work runs in
 * a kernel thread (module_start may take a while); the caller waits up to
 * 10 s. Only modules loaded here can be stopped here.
 */
#define LOADED_MAX 8
static struct { SceUID uid; char path[MAX_PATH_LEN + 128]; } s_loaded[LOADED_MAX];
static char s_load_path[MAX_PATH_LEN + 128];
static int s_load_op, s_load_slot;
static volatile int s_load_busy, s_load_result;

static int loaded_alive(int i)
{
    SceKernelModuleInfo mi;
    memset(&mi, 0, sizeof(mi));
    mi.size = sizeof(mi);
    return s_loaded[i].uid > 0 && sceKernelQueryModuleInfo(s_loaded[i].uid, &mi) >= 0;
}

static int load_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    int r, st = 0, slot = s_load_slot;
    /*
     * module_start / module_stop run in a thread the loader makes with the
     * stack the module asks for, else 256 KB: in a game that failed with "no
     * memory" (0x80020190). Only then try again with a 16 KB stack (the
     * option overrides the module's own size, which may be bigger).
     */
    SceKernelSMOption so;
    memset(&so, 0, sizeof(so));
    so.size = sizeof(so);
    so.stacksize = 16 * 1024;
    if (s_load_op == RC_LOAD_START) {
        SceUID m = sceKernelLoadModule(s_load_path, 0, NULL);
        r = m;
        if (m >= 0) {
            r = sceKernelStartModule(m, strlen(s_load_path) + 1, s_load_path, &st, NULL);
            if (r == (int)0x80020190)
                r = sceKernelStartModule(m, strlen(s_load_path) + 1, s_load_path, &st, &so);
            if (r < 0) {
                sceKernelUnloadModule(m);
            } else {
                s_loaded[slot].uid = m;
                strcpy(s_loaded[slot].path, s_load_path);
                r = m;
            }
        }
        log_msg("load %s -> %X (start status %X)", s_load_path, r, st);
    } else {
        SceUID m = s_loaded[slot].uid;
        r = sceKernelStopModule(m, 0, NULL, &st, NULL);
        if (r == (int)0x80020190)
            r = sceKernelStopModule(m, 0, NULL, &st, &so);
        /* stopped already (an earlier unload failed): just unload */
        if (r >= 0 || r == (int)0x80020134 || r == (int)0x80020135)
            r = sceKernelUnloadModule(m);
        if (r >= 0 || !loaded_alive(slot)) {
            s_loaded[slot].uid = 0;
            s_loaded[slot].path[0] = 0;
        }
        log_msg("unload %s (%X) -> %X (stop status %X)", s_load_path, m, r, st);
    }
    s_load_result = r;
    s_load_busy = 0;
    return sceKernelExitDeleteThread(0);
}

/* Memory Stick paths ignore case */
static int path_eq(const char *a, const char *b)
{
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

/* Copy a NUL-terminated user string; length, or < 0 if empty / too long / bad */
static int copy_user_path(int k1, char *dst, int max, const char *src)
{
    int i;
    for (i = 0; ; i++) {
        if (!caller_buf_ok(k1, src + i, 1)) { dst[0] = 0; return -1; }
        if (!src[i]) break;
        if (i == max - 1) { dst[0] = 0; return -2; }   /* no room for the end */
        dst[i] = src[i];
    }
    dst[i] = 0;
    return i ? i : -2;
}

int rcLoad(const char *path, int op)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1, i, slot = -1, t;
    char p[sizeof(s_load_path)];
    if (op != RC_LOAD_START && op != RC_LOAD_STOP)
        goto out;
    if (s_load_busy) { ret = RC_LOAD_ERR_BUSY; goto out; }
    if (copy_user_path(k1, p, sizeof(p), path) < 0) { ret = RC_LOAD_ERR_PATH; goto out; }
    for (i = 0; i < LOADED_MAX; i++) {
        if (s_loaded[i].uid > 0 && !loaded_alive(i)) {   /* unloaded itself meanwhile */
            s_loaded[i].uid = 0;
            s_loaded[i].path[0] = 0;
        }
        if (s_loaded[i].uid > 0 && path_eq(s_loaded[i].path, p))
            slot = i;
    }
    if (op == RC_LOAD_START) {
        if (slot >= 0) { ret = RC_LOAD_ERR_LOADED; goto out; }
        for (i = 0; i < LOADED_MAX && slot < 0; i++)
            if (s_loaded[i].uid <= 0) slot = i;
        if (slot < 0) { ret = RC_LOAD_ERR_FULL; goto out; }
    } else if (slot < 0) {
        ret = RC_LOAD_ERR_UNKNOWN;
        goto out;
    }
    strcpy(s_load_path, p);
    s_load_op = op;
    s_load_slot = slot;
    s_load_busy = 1;
    SceUID th = sceKernelCreateThread("rc_load", load_thread, 0x20, 0x2000, 0, NULL);
    if (th < 0 || (ret = sceKernelStartThread(th, 0, NULL)) < 0) {
        if (th >= 0) sceKernelDeleteThread(th);
        s_load_busy = 0;
        ret = th < 0 ? th : ret;
        goto out;
    }
    for (t = 0; t < 500 && s_load_busy; t++)
        sceKernelDelayThread(20 * 1000);
    ret = s_load_busy ? RC_LOAD_ERR_TIMEOUT : s_load_result;
out:
    pspSdkSetK1(k1);
    return ret;
}

/*
 * Battery log: one CSV line every battery_log seconds, in the XMB, games and
 * homebrew, PC or not, until the PSP switches off (the last line shows where
 * the battery gave out). Starts over in battery.old.csv past 256 KB.
 */
typedef struct { unsigned short year, month, day, hour, minute, second; unsigned int us; } RtcTime;
static int is_homebrew(void);

static int format(char *out, int max, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    int n = kvformat(out, max, f, ap);
    va_end(ap);
    return n > max - 1 ? max - 1 : n;
}

static int put2(char *p, int v) { p[0] = '0' + (v / 10) % 10; p[1] = '0' + v % 10; return 2; }

/* local time "YYYY-MM-DD HH:MM:SS" (zeros if the RTC function is not found); length */
int k_clock(char *out, int max)
{
    static int (*now)(RtcTime *);
    static int looked;
    char t20[20];
    RtcTime t;
    int n = 0;
    if (!looked) {
        now = (void *)sctrlHENFindFunction("sceRTC_Service", "sceRtc", 0xE7C27D1B);
        looked = 1;
        if (!now)
            log_msg("sceRtcGetCurrentClockLocalTime not found, times will be 0");
    }
    memset(&t, 0, sizeof(t));
    if (now) now(&t);
    n += fmt_uint(t20 + n, t.year % 10000, 10, 4); t20[n++] = '-';
    n += put2(t20 + n, t.month); t20[n++] = '-';
    n += put2(t20 + n, t.day);   t20[n++] = ' ';
    n += put2(t20 + n, t.hour);  t20[n++] = ':';
    n += put2(t20 + n, t.minute); t20[n++] = ':';
    n += put2(t20 + n, t.second);
    if (max <= 0) return 0;
    if (n > max - 1) n = max - 1;
    memcpy(out, t20, n);
    out[n] = 0;
    return n;
}

static int battery_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    char path[MAX_PATH_LEN + 24], old[MAX_PATH_LEN + 24], line[128];
    int api = sceKernelInitApitype();
    const char *mode = api >= 0x200 ? "xmb" : is_homebrew() ? "homebrew" : "game";
    strcpy(path, g_dir); strcat(path, "battery.csv");
    strcpy(old, g_dir);  strcat(old, "battery.old.csv");
    static const char h[] = "time,percent,minutes_left,mV,temp_C,charging,ac,mode,remain_mah\r\n";
    for (;;) {
        int n = k_clock(line, sizeof(line));
        n += format(line + n, sizeof(line) - n, ",%d,%d,%d,%d,%d,%d,%s,%d\r\n",
                    power_call(0x2085D15D), power_call(0x8EFB3FA2), power_call(0x483CE86B),
                    power_call(0x28E12023), power_call(0x1E490401), power_call(0x87440F5E), mode,
                    power_call(0x94F5A53F));    /* remaining mAh, as the pack reports it */

        if (ms_taken()) {               /* the Memory Stick is the PC's now */
            sceKernelDelayThread(cfg.battery_log * 1000 * 1000);
            continue;
        }
        SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
        int fresh = fd < 0;
        if (!fresh) {
            char head[sizeof(h) - 1];
            /* a log with other columns (an older plugin's) is put aside, not mixed */
            int other = sceIoRead(fd, head, sizeof(head)) != sizeof(head) ||
                        memcmp(head, h, sizeof(head));
            SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
            sceIoClose(fd);
            if (other || sz > 256 * 1024) {
                sceIoRemove(old);
                sceIoRename(path, old);
                fresh = 1;
            }
        }
        fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
        if (fd >= 0) {
            if (fresh)
                sceIoWrite(fd, h, sizeof(h) - 1);
            sceIoWrite(fd, line, n);
            sceIoClose(fd);
        }
        sceKernelDelayThread(cfg.battery_log * 1000 * 1000);
    }
    return 0;
}

/*
 * Game or homebrew: a program may shut the network down and unload the
 * network modules at any time, its own (shared) or the one it brought up after
 * ours was handed over to it (own at start). Closing them under our open sockets (and
 * unloading code our thread is waiting in) froze the PSP. So the network
 * module hooks the program's term calls: the hook (in pspdb_net.prx)
 * makes our thread close its sockets and step out first, then goes on to
 * the real function through a trampoline in that module.
 */
static const struct { const char *mod, *lib; u32 nid; } s_net_fn[] = {
    { "sceNetApctl_Library", "sceNetApctl", 0xB3EDD0EC },   /* sceNetApctlTerm */
    { "sceNetInet_Library",  "sceNetInet",  0xA9ED66B9 },   /* sceNetInetTerm */
    { "sceNet_Library",      "sceNet",      0x281928A9 },   /* sceNetTerm */
    { "sceNet_Library",      "sceNet",      0x39AF39A6 },   /* sceNetInit: a second init succeeds and resets the stack */
};

/* a jump or branch: cannot be moved into a trampoline */
static int is_branch(u32 i)
{
    u32 op = i >> 26;
    if (op == 0) return (i & 0x3F) == 8 || (i & 0x3F) == 9;           /* jr, jalr */
    if (op == 16 || op == 17 || op == 18) return ((i >> 21) & 0x1F) == 8;   /* bc0/bc1/bc2 */
    return op == 1 || (op >= 2 && op <= 7) || (op >= 20 && op <= 23);
}

static u32 s_init_jh;                   /* the jump to the net module's sceNetInit hook, once placed */

/*
 * Patch function `which` of s_net_fn to jump to `hook`; tramp (4 words, in
 * the caller's module) gets the 2 moved instructions and a jump back.
 * 0 = patched, 1 = already ours, < 0 = not possible (left alone).
 */
int rcHookNet(int which, void *hook, unsigned int *tramp)
{
    int k1 = pspSdkSetK1(0), ret;
    u32 h = (u32)hook, t = (u32)tramp, f = 0;
    if (which < 0 || which >= (int)(sizeof(s_net_fn) / sizeof(s_net_fn[0]))
        || !user_range_ok(hook, 4) || !user_range_ok(tramp, 16) || (h & 3) || (t & 3)) {
        ret = -1;
    } else if (!(f = sctrlHENFindFunction(s_net_fn[which].mod, s_net_fn[which].lib, s_net_fn[which].nid))) {
        ret = -2;
    } else if (!user_range_ok((void *)f, 8) || ((f ^ h) & 0xF0000000) || ((f ^ t) & 0xF0000000)) {
        ret = -3;
    } else {
        u32 jh = 0x08000000 | ((h >> 2) & 0x03FFFFFF);
        u32 i0 = _lw(f), i1 = _lw(f + 4);
        if (i0 == jh) {
            ret = 1;
        } else if (is_branch(i0) || is_branch(i1)) {
            ret = -4;
        } else {
            tramp[0] = i0;
            tramp[1] = i1;
            tramp[2] = 0x08000000 | (((f + 8) >> 2) & 0x03FFFFFF);
            tramp[3] = 0;                                   /* delay slot */
            sceKernelDcacheWritebackAll();
            sceKernelIcacheInvalidateAll();
            _sw(jh, f);
            _sw(0, f + 4);
            sceKernelDcacheWritebackAll();
            sceKernelIcacheInvalidateAll();
            ret = 0;
        }
    }
    if (which == 3 && (ret == 0 || ret == 1))
        s_init_jh = 0x08000000 | ((h >> 2) & 0x03FFFFFF);
    log_msg("net hook %d at %X: %d", which, f, ret);
    pspSdkSetK1(k1);
    return ret;
}

static const struct { const char *path, *name; } mods[] = {
    { "flash0:/kd/ifhandle.prx",        "sceNet_Service" },        /* ifhandle's module name */
    { "flash0:/kd/pspnet.prx",          "sceNet_Library" },
    { "flash0:/kd/pspnet_inet.prx",     "sceNetInet_Library" },
    { "flash0:/kd/pspnet_apctl.prx",    "sceNetApctl_Library" },
};
static SceUID s_sys_uid[4];             /* the ones we loaded (uid), see sys_net_ours */

/*
 * XMB: the system's network screens (netconf_plugin) and vsh_module use the
 * same network libraries as our net module. A connection of ours made Network
 * Settings fail ("internal error" on a scan, "not possible while connected"),
 * and a second sceNetInit resets the stack under our sockets. So their import
 * jumps of these functions are pointed at the net module: netconf adds its
 * apctl handler when such a screen opens and deletes it when it closes.
 */
#define XMB_FN_N 6
static const struct { const char *mod, *lib; u32 nid; } s_xmb_fn[XMB_FN_N] = {
    { "sceVshNetconf_Module", "sceNetApctl_lib", 0x7CFAB990 },  /* add handler */
    { "sceVshNetconf_Module", "sceNetApctl_lib", 0xE11BAFAB },  /* delete handler */
    { "vsh_module", "sceNet",      0x39AF39A6 },                /* sceNetInit */
    { "vsh_module", "sceNet",      0x281928A9 },                /* sceNetTerm */
    { "vsh_module", "sceNetApctl", 0xE2F91F9B },                /* sceNetApctlInit */
    { "vsh_module", "sceNetApctl", 0xB3EDD0EC },                /* sceNetApctlTerm */
};
static u32 s_xmb_hook[XMB_FN_N + 1];     /* the last one: launcher_patch */
static u32 *s_xmb_tramp;                /* 2 words each, in the net module */
static void launcher_patch(SceModule *mod);
static STMOD_HANDLER s_xmb_prev;

typedef struct {
    const char *name;
    u16 version, attr;
    u8 len, vars;
    u16 funcs;
    const u32 *nids;
    u32 *stubs;                         /* 2 words each */
} import_lib;

/* point the module's imports from the list at our hooks; the jump it had goes into the trampoline */
static void xmb_patch(SceModule *mod)
{
    int i, j;
    for (i = 0; i < XMB_FN_N; i++) {
        if (strcmp(mod->modname, s_xmb_fn[i].mod)) continue;
        u32 a = (u32)mod->stub_top, end = a + mod->stub_size;
        while (a < end) {
            const import_lib *l = (const import_lib *)a;
            if (!l->len) break;
            if (l->name && !strcmp(l->name, s_xmb_fn[i].lib)) {
                for (j = 0; j < l->funcs; j++) {
                    if (l->nids[j] != s_xmb_fn[i].nid) continue;
                    u32 *stub = l->stubs + j * 2, was = _lw((u32)stub);
                    u32 jh = 0x08000000 | ((s_xmb_hook[i] >> 2) & 0x03FFFFFF);
                    /* a plain jump (user library) only, within its reach */
                    if (was == jh || was >> 26 != 2 || (((u32)stub ^ s_xmb_hook[i]) & 0xF0000000)) continue;
                    s_xmb_tramp[i * 2] = was;
                    s_xmb_tramp[i * 2 + 1] = 0;             /* delay slot */
                    sceKernelDcacheWritebackAll();
                    sceKernelIcacheInvalidateAll();
                    _sw(jh, (u32)stub);
                    sceKernelDcacheWritebackAll();
                    sceKernelIcacheInvalidateAll();
                }
            }
            a += l->len * 4;
        }
    }
}

/*
 * XMB: before the network dialog of the RSS channel, launcher_plugin loads
 * ifhandle.prx to try and unloads it at once; with our net modules in, that
 * fails and the channel spins for ever. So the call of the load is pointed at
 * the net module, which takes our whole network down first and then goes on to
 * the launcher's own function. Found by its shape, not by its address:
 *     lui a0 / addiu a0   "flash0:/kd/ifhandle.prx"
 *     jal load ; li a1,1 ; bltz v0
 */
static void launcher_patch(SceModule *mod)
{
    static const char path[] = "flash0:/kd/ifhandle.prx";
    if (strcmp(mod->modname, "launcher_plugin_module")) return;
    u32 lo = mod->text_addr, hi = lo + mod->text_size + mod->data_size;
    u32 *w = (u32 *)lo + 2, *end = (u32 *)(lo + mod->text_size) - 2;
    u32 h = s_xmb_hook[XMB_FN_N];
    for (; w < end; w++) {
        if (w[0] >> 26 != 3 || w[1] != 0x24050001 || w[2] >> 16 != 0x0440
            || w[-2] >> 16 != 0x3C04 || w[-1] >> 16 != 0x2484) continue;
        u32 s = (w[-2] << 16) + (u32)(int)(short)w[-1];
        if (s < lo || s + sizeof(path) > hi || memcmp((const void *)s, path, sizeof(path))) continue;
        u32 jal = 0x0C000000 | ((h >> 2) & 0x03FFFFFF);
        if (w[0] == jal || (((u32)w ^ h) & 0xF0000000)) return;
        s_xmb_tramp[XMB_FN_N * 2] = 0x08000000 | (w[0] & 0x03FFFFFF);   /* j load */
        s_xmb_tramp[XMB_FN_N * 2 + 1] = 0;                              /* delay slot */
        sceKernelDcacheWritebackAll();
        sceKernelIcacheInvalidateAll();
        _sw(jal, (u32)w);
        sceKernelDcacheWritebackAll();
        sceKernelIcacheInvalidateAll();
        log_msg("launcher: network probe hooked");
        return;
    }
    log_msg("launcher: network probe not found");
}

/* XMB: stop and unload the system network modules we loaded, last one first */
int rcNetUnload(void)
{
    int k1 = pspSdkSetK1(0), i, ret = 0;
    for (i = (int)(sizeof(mods) / sizeof(mods[0])) - 1; i >= 0; i--) {
        SceModule *m = (SceModule *)sceKernelFindModuleByName(mods[i].name);
        if (!m) continue;
        if (s_sys_uid[i] <= 0 || m->modid != s_sys_uid[i]) {
            log_msg("unload %s: not ours, stays", mods[i].path);
            ret = -1;
            continue;
        }
        int st = 0, r = sceKernelStopModule(s_sys_uid[i], 0, NULL, &st, NULL);
        if (r >= 0) r = sceKernelUnloadModule(s_sys_uid[i]);
        log_msg("unload %s: %X", mods[i].path, r);
        if (r < 0) ret = r;
        else s_sys_uid[i] = 0;
    }
    pspSdkSetK1(k1);
    return ret;
}

static int xmb_module_start(SceModule *mod)
{
    launcher_patch(mod);
    xmb_patch(mod);
    return s_xmb_prev ? s_xmb_prev(mod) : 0;
}

/* hooks: XMB_FN_N + 1 functions of the net module; tramps: 2 words for each */
int rcXmbNet(void *const *hooks, unsigned int *tramps)
{
    int k1 = pspSdkSetK1(0), ret = 0, i;
    static int on;
    if (on || sceKernelInitApitype() < 0x200 || !user_range_ok(hooks, (XMB_FN_N + 1) * 4)
        || !user_range_ok(tramps, (XMB_FN_N + 1) * 8) || ((u32)tramps & 3)) {
        ret = -1;
    } else {
        for (i = 0; i <= XMB_FN_N; i++) {
            s_xmb_hook[i] = (u32)hooks[i];
            if (!user_range_ok(hooks[i], 4) || (s_xmb_hook[i] & 3)) ret = -1;
        }
    }
    if (ret == 0) {
        on = 1;
        s_xmb_tramp = (u32 *)tramps;
        s_xmb_prev = sctrlHENSetStartModuleHandler(xmb_module_start);
        /* already loaded: vsh_module always, netconf if such a screen was opened */
        for (i = 0; i < XMB_FN_N; i++) {
            SceModule *m = (SceModule *)sceKernelFindModuleByName(s_xmb_fn[i].mod);
            if (m) xmb_patch(m);
        }
        SceModule *lp = (SceModule *)sceKernelFindModuleByName("launcher_plugin_module");
        if (lp) launcher_patch(lp);
        sctrlFlushCache();
    }
    log_msg("xmb network hooks: %d", ret);
    pspSdkSetK1(k1);
    return ret;
}

/* uid of the loaded inet module (a new one after the program reloads it), or 0 */
int rcNetMod(int which)
{
    int k1 = pspSdkSetK1(0);
    SceModule *m = (SceModule *)sceKernelFindModuleByName(which ? "sceNet_Library" : "sceNetInet_Library");
    int r = m ? m->modid : 0;
    pspSdkSetK1(k1);
    return r;
}

/*
 * Frame rate: for ms milliseconds look at the frame buffer the game (or the
 * XMB) set, once per vblank, and count how often its address changes. A
 * double-buffered program flips once per frame drawn; a still screen or one
 * drawn in place counts 0. No hook: nothing in the program changes.
 * out = { flips, vblanks, elapsed us }. Returns 0 or < 0.
 */
int rcFps(int ms, int *out)
{
    int k1 = pspSdkSetK1(0);
    int ret = -1;
    if (ms < 100) ms = 100;
    if (ms > 10000) ms = 10000;
    if (caller_buf_ok(k1, out, 12)) {
        void *last = NULL;
        int bw, pf, flips = 0, vbl = 0;
        sceDisplayWaitVblankStart();
        sceDisplayGetFrameBuf(&last, &bw, &pf, PSP_DISPLAY_SETBUF_IMMEDIATE);
        unsigned int t0 = sceKernelGetSystemTimeLow(), dt;
        do {
            void *t = NULL;
            sceDisplayWaitVblankStart();
            sceDisplayGetFrameBuf(&t, &bw, &pf, PSP_DISPLAY_SETBUF_IMMEDIATE);
            if (t != last) flips++;
            last = t;
            vbl++;
            dt = sceKernelGetSystemTimeLow() - t0;
        } while (dt < (unsigned int)ms * 1000);
        out[0] = flips;
        out[1] = vbl;
        out[2] = (int)dt;
        ret = 0;
    }
    pspSdkSetK1(k1);
    return ret;
}

/* Kernel status for PING: hooks | (vsh hook << 8) */
int rcStatus(void)
{
    return g_hooks | ((o_vsh_read != NULL || g_hijacked) ? RC_STATUS_VSH : 0)
         | (ms_taken() ? RC_STATUS_STORAGE : 0) | (usb_link_attached() ? RC_STATUS_USB : 0)
         | (cfg.usb ? usb_link_state() << RC_STATUS_USB_SHIFT : 0);
}

/*
 * One command at a time across Wi-Fi and USB: a screenshot or a load in
 * progress is the kernel's only one. A command holds it for at most ~30 s
 * (a 30 s hold); a second link waits that long, then gets "busy".
 */
static SceUID s_lock = -1;
static SceUID s_lock_holder;

int rcLock(int on)
{
    int k1 = pspSdkSetK1(0), ret = 0;
    if (on) {
        SceUInt tmo = 35 * 1000 * 1000;
        ret = s_lock >= 0 ? sceKernelWaitSema(s_lock, 1, &tmo) : 0;
        if (ret < 0) ret = RC_ERR_BUSY;
        else s_lock_holder = sceKernelGetThreadId();
    } else if (s_lock >= 0 && s_lock_holder == sceKernelGetThreadId()) {
        s_lock_holder = 0;
        sceKernelSignalSema(s_lock, 1);
    }
    pspSdkSetK1(k1);
    return ret;
}

/* the Wi-Fi state, shown in ping / info over USB */
static char s_net_ip[16] = "?";
static int s_net_shared;

int rcSetNet(const char *ip, int shared)
{
    int k1 = pspSdkSetK1(0), i;
    for (i = 0; i < (int)sizeof(s_net_ip) - 1 && caller_buf_ok(k1, ip + i, 1) && ip[i]; i++)
        s_net_ip[i] = ip[i];
    s_net_ip[i] = 0;
    s_net_shared = shared;
    pspSdkSetK1(k1);
    return 0;
}

const char *k_net_ip(void) { return s_net_ip; }

int k_lock_init(void)
{
    s_lock = sceKernelCreateSema("pspdb_cmd", 0, 1, 1, NULL);
    return s_lock;
}

const char *k_mode(void)
{
    return sceKernelInitApitype() >= 0x200 ? "xmb" : is_homebrew() ? "homebrew" : "game";
}

/* the game's ID (UMD_DATA.BIN), the homebrew's folder, "-" in the XMB */
static char s_game[16] = "-";
static int s_game_read;

const char *k_game(void)
{
    if (!s_game_read && sceKernelInitApitype() < 0x200 && !is_homebrew()) {
        SceUID fd = sceIoOpen("disc0:/UMD_DATA.BIN", PSP_O_RDONLY, 0);
        s_game_read = 1;
        if (fd >= 0) {
            char id[11];
            int i;
            memset(id, 0, sizeof(id));
            if (sceIoRead(fd, id, 10) == 10) {
                for (i = 0; i < 10 && id[i] && id[i] != '|'; i++) s_game[i] = id[i];
                s_game[i] = 0;
            }
            sceIoClose(fd);
        }
    }
    return s_game;
}

unsigned int k_free_kb(void)
{
    int part = (cfg.partition <= 0 || cfg.partition == 5) ? PSP_MEMORY_PARTITION_USER : cfg.partition;
    return sceKernelPartitionMaxFreeMemSize(part) / 1024;
}
static int s_net_nomem;                 /* Wi-Fi not started: the program left too little memory */
const char *k_net_name(void)
{
    if (s_net_ip[0] != '?') return s_net_shared ? "shared" : "own";
    return s_net_nomem ? "no_memory" : "off";
}

/* ------------------------------------------------------------------ */
/* startup                                                             */
/* ------------------------------------------------------------------ */

/* Homebrew launched from the Memory Stick (not UMD/ISO/PSN, not PS1). */
static int is_homebrew(void)
{
    int t = sceKernelInitApitype();
    return t == 0x141 || t == 0x152;
}

/* Case-insensitive: does s contain the word w (w has length n)? */
static int contains_ci(const char *s, const char *w, int n)
{
    int i, j;
    if (n <= 0) return 0;
    for (i = 0; s[i]; i++) {
        for (j = 0; j < n && s[i + j]; j++) {
            char a = s[i + j], b = w[j];
            if (a >= 'a' && a <= 'z') a -= 32;
            if (b >= 'a' && b <= 'z') b -= 32;
            if (a != b) break;
        }
        if (j == n) return 1;
    }
    return 0;
}

/* Is the running EBOOT in the exclude list (e.g. ARK's launcher with its FTP)? */
static int is_excluded(const char *path)
{
    const char *p = cfg.exclude;
    while (*p) {
        const char *e = p;
        while (*e && *e != ',') e++;
        while (p < e && *p == ' ') p++;
        int n = e - p;
        while (n > 0 && p[n - 1] == ' ') n--;
        if (contains_ci(path, p, n)) return 1;
        p = *e ? e + 1 : e;
    }
    return 0;
}

/* Folder name of the EBOOT (".../GAME/CAT_x/SPD/EBOOT.PBP" -> "SPD"), max 15 chars */
static void eboot_name(const char *path, char *out)
{
    int n = strlen(path), end = -1, start = 0, i;
    for (i = n - 1; i >= 0; i--)
        if (path[i] == '/') { if (end < 0) end = i; else { start = i + 1; break; } }
    if (end <= start) { strcpy(out, "-"); return; }
    n = end - start;
    if (n > 15) n = 15;
    for (i = 0; i < n; i++) out[i] = (path[start + i] == '|' || path[start + i] == ' ') ? '_' : path[start + i];
    out[n] = 0;
}

/* pid 0 = default partition of the module */
static int load_and_start(const char *path, int pid, int argl, const void *args)
{
    SceKernelLMOption opt, *po = NULL;
    if (pid > 0 && pid != PSP_MEMORY_PARTITION_USER) {
        memset(&opt, 0, sizeof(opt));
        opt.size = sizeof(opt);
        opt.mpidtext = pid;
        opt.mpiddata = pid;
        opt.access = 1;
        po = &opt;
    }
    SceUID m = sceKernelLoadModule(path, 0, po);
    if (m < 0)
        return m;
    int st;
    int r = sceKernelStartModule(m, argl, (void *)args, &st, NULL);
    if (r < 0) { sceKernelUnloadModule(m); return r; }
    return m;
}

/*
 * Memory (KB) the network needs in the partition, as measured on a PSP-3000:
 * the system modules not loaded yet (pspnet 51, pspnet_inet 215, pspnet_apctl
 * 99; ifhandle goes to kernel memory), our module (28) and what the stack
 * takes when it starts (48 KB pool in games, thread stacks). A game that
 * leaves less (God of War: Ghost of Sparta, 384 KB) would get a half-loaded
 * stack that cannot connect and costs it the memory.
 */
static int net_need_kb(void)
{
    static const int kb[] = { 0, 52, 220, 100 };
    int need = 30 + 64, i;
    for (i = 0; i < (int)(sizeof(kb) / sizeof(kb[0])); i++)
        if (!sceKernelFindModuleByName(mods[i].name)) need += kb[i];
    return need > cfg.min_memory_kb ? need : cfg.min_memory_kb;
}

/*
 * System network modules: skip the ones already loaded (games with
 * multiplayer load them themselves: a second copy powered the PSP off), the
 * rest go to their default partition. Only our own module goes to the chosen
 * partition. Returns how many were loaded, or the first error if none was.
 * quiet: after a program (no line for the ones already loaded); stops when
 * a module the program loads meanwhile shows up (RC_NETLOAD_PROGRAM), rather
 * than load a second copy.
 */
static int load_sys_net(int quiet)
{
    unsigned int i;
    int loaded = 0, err = 0;
    unsigned int known = 0, j;          /* present at entry, or loaded by us */
    for (j = 0; j < sizeof(mods) / sizeof(mods[0]); j++)
        if (sceKernelFindModuleByName(mods[j].name)) known |= 1u << j;
    for (i = 0; i < sizeof(mods) / sizeof(mods[0]); i++) {
        if (quiet) {
            /* after a program: one it loads meanwhile means the network is its again */
            for (j = 0; j < sizeof(mods) / sizeof(mods[0]); j++)
                if (!(known & (1u << j)) && sceKernelFindModuleByName(mods[j].name)) {
                    log_msg("net modules: %s loaded by the program meanwhile", mods[j].name);
                    return RC_NETLOAD_PROGRAM;
                }
        }
        if (sceKernelFindModuleByName(mods[i].name)) {
            if (!quiet) log_msg("%s already loaded", mods[i].name);
            continue;
        }
        if (!quiet) log_msg("load %s ...", mods[i].path);
        int r = load_and_start(mods[i].path, 0, 0, NULL);
        /* the program loaded it between the check and the load: go on */
        if (r == (int)0x80020139 && quiet) continue;
        log_msg("  %s -> %X, p2 max free %d KB", quiet ? mods[i].path : "", r,
                (int)sceKernelPartitionMaxFreeMemSize(PSP_MEMORY_PARTITION_USER) / 1024);
        if (r == (int)0x80020139) continue;
        if (r < 0) { if (!err) err = r; continue; }   /* go on with the rest, as before 1.6 */
        s_sys_uid[i] = r;
        known |= 1u << i;
        loaded++;
    }
    return loaded ? loaded : err;
}

/*
 * Own network in a game or homebrew, and a program that brings its network
 * up later (ARK's FTP): it loads the network modules through the utility
 * library, which fails with 0x80020139 because we loaded them already, and
 * the program gives up. When the modules in question are the ones we loaded,
 * answer 0 instead: they are there, the same code. Its sceNetInit then hands
 * the network over (see pspdb_net.prx). The inet group also has the
 * resolver, which we never load: load it here. The matching unload answers 0
 * and keeps our modules (the resolver goes): we bring our network up on them
 * again afterwards.
 */
static int (*o_util_load)(int), (*o_util_unload)(int);
static int (*o_util_load_net)(int), (*o_util_unload_net)(int);
static int s_util_on;                   /* game or homebrew with our network */
static volatile int s_util_faked;       /* groups answered 0: 1 common, 2 inet */
static SceUID s_resolver = -1;          /* loaded for a program's inet group */

/* 1 = common (ifhandle, pspnet), 2 = inet (inet, apctl, resolver), 0 = other */
static int net_group(int id, int old)
{
    if (old) return id == 1 ? 1 : id == 3 ? 2 : 0;     /* PSP_NET_MODULE_COMMON, _INET */
    return id == 0x100 ? 1 : id == 0x102 ? 2 : 0;      /* PSP_MODULE_NET_COMMON, _INET */
}

/*
 * The group is ours: its main module (pspnet, pspnet_inet) is the one we
 * loaded, and the other one (ifhandle, apctl) is there too, or the program
 * would miss its imports.
 */
static int sys_net_ours(int g)
{
    int i = g == 1 ? 1 : 2, other = g == 1 ? 0 : 3;
    SceModule *m = (SceModule *)sceKernelFindModuleByName(mods[i].name);
    return m && s_sys_uid[i] > 0 && m->modid == s_sys_uid[i] &&
           sceKernelFindModuleByName(mods[other].name);
}

/*
 * The program's sceNetInit must reach the hand-over: answer 0 only while the
 * net module's hook is on it (patched to jump there). Before that (the net
 * module starting), or where it could not be placed, the program's init would
 * run over ours: let it fail as before.
 */
static int net_init_hooked(void)
{
    u32 f = sctrlHENFindFunction(s_net_fn[3].mod, s_net_fn[3].lib, s_net_fn[3].nid);
    return f && s_init_jh && user_range_ok((void *)f, 4) && _lw(f) == s_init_jh;   /* our j, not another plugin's */
}

static int util_load_any(int id, int old)
{
    int g = net_group(id, old), r;
    if (g && s_util_on) {
        /*
         * Ours are there: answer without the real call. The utility's own
         * load fails then (0x80020139) and keeps ~140 KB of the program's
         * memory each time (measured: ARK's FTP ran out after 7 starts).
         */
        int k1 = pspSdkSetK1(0), ok = sys_net_ours(g) && net_init_hooked();
        if (ok && g == 2 && s_resolver < 0 && !sceKernelFindModuleByName("sceNetResolver_Library")) {
            SceUID m = load_and_start("flash0:/kd/pspnet_resolver.prx", 0, 0, NULL);
            if (m >= 0) s_resolver = m;
            else { ok = 0; log_msg("program loads net modules %X: resolver %X, refused", id, m); }
        }
        if (ok) {
            s_util_faked |= g;
            log_msg("program loads net modules %X: ours are there, answered 0 (resolver %X)", id,
                    g == 2 ? s_resolver : 0);
        }
        pspSdkSetK1(k1);
        if (ok) return 0;
    }
    r = old ? o_util_load_net(id) : o_util_load(id);
    if (r == 0 && g) s_util_faked &= ~g;           /* loaded for real: its unload is real too */
    return r;
}

static int util_unload_any(int id, int old)
{
    int g = net_group(id, old);
    int k1 = pspSdkSetK1(0);
    int fake = g && (s_util_faked & g) && sys_net_ours(g);
    if (g && (s_util_faked & g)) {
        /* answered 0 at load: what we loaded for it goes either way */
        s_util_faked &= ~g;
        if (g == 2 && s_resolver >= 0) {
            int st;
            sceKernelStopModule(s_resolver, 0, NULL, &st, NULL);
            sceKernelUnloadModule(s_resolver);
            s_resolver = -1;
        }
    }
    pspSdkSetK1(k1);
    if (!fake)
        return old ? o_util_unload_net(id) : o_util_unload(id);
    k1 = pspSdkSetK1(0);
    log_msg("program unloads net modules %X: ours stay, answered 0", id);
    pspSdkSetK1(k1);
    return 0;
}

static int h_util_load(int id)       { return util_load_any(id, 0); }
static int h_util_unload(int id)     { return util_unload_any(id, 0); }
static int h_util_load_net(int id)   { return util_load_any(id, 1); }
static int h_util_unload_net(int id) { return util_unload_any(id, 1); }

static void install_util_hooks(void)
{
    int n = hook_in("sceUtility_Driver", "sceUtility", 0x2A2B3DE0, h_util_load, (void **)&o_util_load)
          + hook_in("sceUtility_Driver", "sceUtility", 0xE49BFE92, h_util_unload, (void **)&o_util_unload)
          + hook_in("sceUtility_Driver", "sceUtility", 0x1579A159, h_util_load_net, (void **)&o_util_load_net)
          + hook_in("sceUtility_Driver", "sceUtility", 0x64D50C56, h_util_unload_net, (void **)&o_util_unload_net);
    g_hooks -= n;               /* g_hooks counts the controller hooks (ping, info) */
    log_msg("utility hooks %d", n);
}

/*
 * Own network, after a program that used it shut it down and unloaded the
 * system network modules (ARK's FTP): load them again, as at start. In a
 * kernel thread like the first time; the caller waits up to 10 s.
 */
static volatile int s_netload_busy, s_netload_result, s_netload_unread;
static volatile unsigned int s_netload_done;   /* sceKernelGetSystemTimeLow() when it ended */

static int netload_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    s_netload_result = load_sys_net(1);
    s_netload_done = sceKernelGetSystemTimeLow();
    s_netload_unread = 1;
    s_netload_busy = 0;
    return sceKernelExitDeleteThread(0);
}

int rcNetLoad(void)
{
    int k1 = pspSdkSetK1(0), ret = 0, t;
    /*
     * Still busy after an earlier timeout, or done since: wait for that load
     * and give its result. One that ended over 5 s ago (the caller was called
     * away meanwhile) says nothing about now: load again.
     */
    if (s_netload_unread && !s_netload_busy && s_netload_result != RC_NETLOAD_PROGRAM   /* that one stays: shared is the safe side */
        && sceKernelGetSystemTimeLow() - s_netload_done > 5u * 1000 * 1000)
        s_netload_unread = 0;
    if (!s_netload_busy && !s_netload_unread) {
        s_netload_busy = 1;
        SceUID th = sceKernelCreateThread("rc_netload", netload_thread, 0x20, 0x2000, 0, NULL);
        if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0) {
            if (th >= 0) sceKernelDeleteThread(th);
            s_netload_busy = 0;
            ret = th < 0 ? th : -4;
        }
    }
    if (ret == 0) {
        for (t = 0; t < 1000 && s_netload_busy; t++)
            sceKernelDelayThread(10 * 1000);
        ret = s_netload_busy ? RC_NETLOAD_TIMEOUT : s_netload_result;
        if (!s_netload_busy) s_netload_unread = 0;
    }
    if (ret != 0) log_msg("net modules loaded again: %X", ret);
    pspSdkSetK1(k1);
    return ret;
}

static int init_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    read_config();
    if (cfg.bright_value >= 0)
        log_msg("brightness from ini: %d", rcBright(cfg.bright_value, cfg.bright_raw));
    int xmb = sceKernelInitApitype() >= 0x200;
    int hbw = !xmb && is_homebrew();
    const char *file = sceKernelInitFileName();
    char name[16] = "-";
    if (!file) file = "";
    if (hbw) {
        eboot_name(file, name);
        strcpy(s_game, name);
        s_game_read = 1;
    }
    /* loading a module into partition 5 (volatile memory) powered the PSP off */
    if (cfg.partition <= 0 || cfg.partition == 5)
        cfg.partition = PSP_MEMORY_PARTITION_USER;
    log_msg("apitype %x (%s), hooks %d, %s", sceKernelInitApitype(), xmb ? "xmb" : hbw ? "homebrew" : "game",
            g_hooks, file);

    if (hbw) {
        if (!cfg.enabled_hbw || is_excluded(file)) {
            if (g_reserve >= 0) { sceKernelFreePartitionMemory(g_reserve); g_reserve = -1; }
            log_msg("homebrew %s: network off (%s)", name, cfg.enabled_hbw ? "exclude list" : "homebrew=0");
            return sceKernelExitDeleteThread(0);
        }
        sceKernelDelayThread(cfg.hbw_delay * 1000 * 1000);
        if (g_reserve >= 0) {
            log_msg("free reserve: %X", sceKernelFreePartitionMemory(g_reserve));
            g_reserve = -1;
        }
        if (cfg.usb && cfg.usb_skips_wifi && usb_link_attached()) {
            log_msg("USB link is up: no Wi-Fi in this homebrew (usb_skips_wifi=1)");
            return sceKernelExitDeleteThread(0);
        }
        unsigned int fr = sceKernelPartitionMaxFreeMemSize(cfg.partition);
        int need = net_need_kb();
        log_msg("partition %d max free %u KB, Wi-Fi needs %d KB", cfg.partition, fr / 1024, need);
        if (fr < (unsigned int)need * 1024) {
            s_net_nomem = 1;
            log_msg("not enough memory, network off in this homebrew (buttons hook and USB link stay)");
            return sceKernelExitDeleteThread(0);
        }
    } else if (xmb) {
        int i;
        for (i = 0; i < 600 && !sceKernelFindModuleByName("vsh_module"); i++)
            sceKernelDelayThread(100 * 1000);
        install_vsh_hook();
        log_msg("vsh hook %d (hijack %d)", o_vsh_read != NULL, g_hijacked);
        sceKernelDelayThread(XMB_DELAY_US);
    } else {
        if (!cfg.enabled_game) {
            log_msg("games=0: network not started in games");
            return sceKernelExitDeleteThread(0);
        }
        sceKernelDelayThread(cfg.game_delay * 1000 * 1000);
        if (cfg.usb && cfg.usb_skips_wifi && usb_link_attached()) {
            log_msg("USB link is up: no Wi-Fi in this game (usb_skips_wifi=1)");
            return sceKernelExitDeleteThread(0);
        }
        unsigned int fr = sceKernelPartitionMaxFreeMemSize(cfg.partition);
        int need = net_need_kb();
        log_msg("partition %d max free %u KB, Wi-Fi needs %d KB", cfg.partition, fr / 1024, need);
        if (fr < (unsigned int)need * 1024) {
            s_net_nomem = 1;
            log_msg("not enough memory, network off in this game (buttons hook and USB link stay)");
            return sceKernelExitDeleteThread(0);
        }
    }

    /*
     * Did the program load the Wi-Fi (access point) library itself? Then the
     * network module must not init or connect: it only uses a connection the
     * program brings up (see pspdb_net.prx). Ad-hoc is only logged.
     */
    int app_net = 0;
    if (!xmb) {
        if (sceKernelFindModuleByName("sceNetApctl_Library")) app_net |= 1;
        if (sceKernelFindModuleByName("sceNetAdhocctl_Library")) app_net |= 2;
        log_msg("program's own network: apctl %d, adhoc %d", app_net & 1, app_net >> 1);
    }

    load_sys_net(0);
    if (!xmb && !(app_net & 1)) { install_util_hooks(); s_util_on = 1; }   /* our network (own mode) */

    char path[MAX_PATH_LEN + 32], arg[MAX_PATH_LEN + 48];
    strcpy(path, g_dir);
    strcat(path, "pspdb_net.prx");
    strcpy(arg, g_dir);
    strcat(arg, xmb ? "|xmb|" : hbw ? "|hbw|" : "|game|");
    {
        char t[4] = { '0' + cfg.partition / 10, '0' + cfg.partition % 10, 0, 0 };
        strcat(arg, t);
    }
    strcat(arg, "|");
    strcat(arg, name);
    {
        char t[3] = { '|', '0' + app_net, 0 };
        strcat(arg, t);
    }
    log_msg("load net into partition %d ...", cfg.partition);
    log_msg("  -> %X, p2 max free %d KB", load_and_start(path, cfg.partition, strlen(arg) + 1, arg),
            (int)sceKernelPartitionMaxFreeMemSize(PSP_MEMORY_PARTITION_USER) / 1024);
    return sceKernelExitDeleteThread(0);
}

int module_start(SceSize args, void *argp)
{
    if (args > 0 && argp) {
        /* ARK passes the path of this prx: keep its folder */
        const char *p = (const char *)argp;
        int n = strlen(p), cut = -1, i;
        for (i = 0; i < n && i < MAX_PATH_LEN - 1; i++)
            if (p[i] == '/') cut = i;
        if (cut > 0) {
            memcpy(g_dir, p, cut + 1);
            g_dir[cut + 1] = 0;
        }
    }
    strcpy(g_log, g_dir);
    strcat(g_log, "pspdb.log");

    /* keep the log small: start over when it grows past 32 KB */
    SceUID fd = sceIoOpen(g_log, PSP_O_RDONLY, 0);
    if (fd >= 0) {
        SceOff sz = sceIoLseek(fd, 0, PSP_SEEK_END);
        sceIoClose(fd);
        if (sz > 32 * 1024) {
            /* the full one is kept as pspdb.old.log: what led to a hang is often just before the cut */
            static char old[MAX_PATH_LEN + 16];
            strcpy(old, g_dir);
            strcat(old, "pspdb.old.log");
            sceIoRemove(old);
            if (sceIoRename(g_log, old) < 0) {
                fd = sceIoOpen(g_log, PSP_O_WRONLY | PSP_O_TRUNC, 0777);
                if (fd >= 0) sceIoClose(fd);
            }
        }
    }
    log_msg("=== %s %s ===", RC_PRODUCT, RC_VERSION);
    modlog_boot();
    guard_boot();

    install_ctrl_hooks();
    log_msg("ctrl hooks %d, hijacked %d (hijack %X)", g_hooks, g_hijacked, (u32)s_hijack);
    install_vsh_hook();   /* usually too early in the XMB; retried in init_thread */

    /*
     * Homebrew often take all free user memory for their heap at start
     * (SPD left 256 KB). We start before the homebrew does, so hold some
     * memory now and give it to the network modules after homebrew_delay.
     */
    read_config();
    if (cfg.trace && sceKernelInitApitype() < 0x200)    /* games and homebrew, not the XMB */
        trace_boot(cfg.trace_kb);
    if (cfg.output_log && sceKernelInitApitype() < 0x200) /* capture the program's stdout/stderr, not the XMB's */
        output_init(cfg.output_kb);
    crash_init(cfg.crash_log);
    {
        /*
         * No watchdog in a program that writes the PSP's flash (firmware and CFW
         * installers, the system update), nor in one of the exclude list: switching
         * the PSP off in the middle of such a write could leave it unable to start.
         */
        static const char *const flashers[] = { "/UPDATE/", "ARK_LOADER", "ARK_CIPL", "ARK_FULL", "FASTERARK", "/CIPL", "CIPL_",
            "FLASHER", "CHRONOSWITCH", "INFINITY", "DOWNGRADE", "RECOVERY", "DESPERTAR", "PANDORA", "PROUPDATE", 0 };
        const char *file = sceKernelInitApitype() < 0x200 ? sceKernelInitFileName() : NULL;
        int wd = cfg.watchdog, i;
        if (wd && file) {
            int off = is_excluded(file);
            for (i = 0; !off && flashers[i]; i++)
                off = contains_ci(file, flashers[i], strlen(flashers[i]));
            if (off) {
                wd = 0;
                log_msg("watchdog: off in this program (it may write the flash, or is in the exclude list)");
            }
        }
        watchdog_start(wd, cfg.stay_awake, cfg.watchdog && !wd);
    }
    if (sceKernelInitApitype() < 0x200 && is_homebrew() && cfg.enabled_hbw && cfg.hbw_reserve_kb > 0) {
        const char *file = sceKernelInitFileName();
        int part = (cfg.partition <= 0 || cfg.partition == 5) ? PSP_MEMORY_PARTITION_USER : cfg.partition;
        if (!is_excluded(file ? file : "")) {
            g_reserve = sceKernelAllocPartitionMemory(part, "rc_reserve", PSP_SMEM_High,
                                                      cfg.hbw_reserve_kb * 1024, NULL);
            log_msg("reserve %d KB for the network: %X", cfg.hbw_reserve_kb, g_reserve);
        }
    }

    k_lock_init();
    if (cfg.usb) {
        log_msg("usb: register %X", usb_link_register());
        usb_link_start();
    }

    SceUID th = sceKernelCreateThread("rc_init", init_thread, 0x40, 0x1000, 0, NULL);
    if (th >= 0)
        sceKernelStartThread(th, 0, NULL);
    else if (g_reserve >= 0) {
        sceKernelFreePartitionMemory(g_reserve);
        g_reserve = -1;
    }

    if (cfg.battery_log > 0) {
        SceUID bt = sceKernelCreateThread("rc_battery", battery_thread, 0x70, 0x1000, 0, NULL);
        if (bt >= 0)
            sceKernelStartThread(bt, 0, NULL);
    }
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args; (void)argp;
    r_active = 0;
    /* the driver functions stay hijacked into this module: refuse to unload */
    return 1;
}
