/*
 * PSP Debug Bridge: capture a program's own output (stdout and stderr), so the
 * PC can read a homebrew's printf live (`pspdb output`). `pspdb log` is the
 * plugin's own diagnostics; this is the program's.
 *
 * How: a small kernel IO driver and sceKernelStdoutReopen / sceKernelStderrReopen
 * point the kernel's stdout and stderr at it (the same mechanism pspsdk's
 * pspDebugInstallStdoutHandler and PSPLink use). Homebrew printf goes through
 * newlib write() -> the kernel stdout descriptor, so it lands in io_write without
 * the program being changed. The bytes go into a bounded ring in our own data; no
 * thread, no transfer and no cost while nobody prints or reads.
 *
 * Only set up in a game or homebrew, not in the XMB: the XMB does not print, and
 * the kernel has one stdout for the whole system, so capturing there would tangle
 * with the separate plugin instance that serves the XMB. With PSPLink the output
 * shows in its shell (its own reopen wins, as it loads after us); our ring then
 * stays empty and `pspdb output` says so.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspiofilemgr_kernel.h>
#include <pspstdio_kernel.h>
#include <string.h>

#include "rc_protocol.h"
#include "rc_lib.h"
#include "kpriv.h"

#define OUT_DRV      "pdbt"      /* a name of our own, not PSPLink's "tty" (it does sceIoDelDrv("tty")) */
#define OUT_MAX      RC_OUTPUT_MAX /* the largest ring we keep room for (shared, rc_lib.h) */
#define OUT_STDOUT   1           /* fs_num of pdbt1: (STDOUT_FILENO) */
#define OUT_STDERR   2           /* fs_num of pdbt2: (STDERR_FILENO) */

static char g_ring[OUT_MAX] __attribute__((aligned(64)));
static int g_size;               /* the ring's logical size, <= OUT_MAX */
static unsigned int g_total;     /* bytes ever written (monotonic); the ring keeps the last g_size */
static int g_active;

static char g_snap[OUT_MAX];     /* a frozen copy of the ring for one OUTPUT reply, so a reader */
static int g_snap_len;           /* streaming it in pieces always sees one consistent window */

static void ring_put(const char *data, int len)
{
    if (len <= 0 || !g_active) return;
    int intr = sceKernelCpuSuspendIntr();
    unsigned int sz = (unsigned int)g_size, pos = g_total % sz, off = 0;
    while (off < (unsigned int)len) {              /* copy with wrap; len > sz just overwrites itself */
        unsigned int chunk = sz - pos;
        if (chunk > (unsigned int)len - off) chunk = (unsigned int)len - off;
        memcpy(g_ring + pos, data + off, chunk);
        off += chunk;
        pos += chunk;
        if (pos == sz) pos = 0;
    }
    g_total += (unsigned int)len;                  /* count everything, so a reader sees what was dropped */
    sceKernelCpuResumeIntr(intr);
}

/* --- the IO driver: only stdout and stderr writes do anything --- */

static int io_init(PspIoDrvArg *arg)  { (void)arg; return 0; }
static int io_exit(PspIoDrvArg *arg)  { (void)arg; return 0; }
static int io_close(PspIoDrvFileArg *arg) { (void)arg; return 0; }
static int io_read(PspIoDrvFileArg *arg, char *data, int len) { (void)arg; (void)data; (void)len; return 0; }

static int io_open(PspIoDrvFileArg *arg, char *file, int mode, SceMode mask)
{
    (void)file; (void)mode; (void)mask;
    if (arg->fs_num != OUT_STDOUT && arg->fs_num != OUT_STDERR)
        return 0x80010002;     /* SCE_KERNEL_ERROR_NOFILE */
    return 0;
}

static int io_write(PspIoDrvFileArg *arg, const char *data, int len)
{
    if (arg->fs_num == OUT_STDOUT || arg->fs_num == OUT_STDERR)
        ring_put(data, len);
    return len;                /* claim every byte, so the program's write() does not spin */
}

static PspIoDrvFuncs out_funcs = {
    io_init, io_exit, io_open, io_close, io_read, io_write,
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
    NULL, NULL, NULL, NULL, NULL, NULL, NULL,
};

static PspIoDrv out_driver = { OUT_DRV, 0x10, 0x800, "PDBT", &out_funcs };

/* module_start in a game or homebrew: start capturing the program's output. */
void output_init(int kb)
{
    if (g_active) return;
    if (kb < 1) kb = 1;
    if (kb > OUT_MAX / 1024) kb = OUT_MAX / 1024;
    g_size = kb * 1024;
    g_total = 0;

    (void)sceIoDelDrv(OUT_DRV);
    int r = sceIoAddDrv(&out_driver);
    if (r < 0) { log_msg("output: add driver %X", r); return; }

    int ro = sceKernelStdoutReopen(OUT_DRV "1:", PSP_O_WRONLY, 0777);
    int re = sceKernelStderrReopen(OUT_DRV "2:", PSP_O_WRONLY, 0777);
    if (ro < 0 && re < 0) {
        log_msg("output: reopen stdout %X stderr %X", ro, re);
        (void)sceIoDelDrv(OUT_DRV);
        return;
    }
    g_active = 1;
    log_msg("output: capturing stdout %s stderr %s, %d KB ring", ro < 0 ? "no" : "yes",
            re < 0 ? "no" : "yes", kb);
}

/*
 * OUTPUT read, for cmd_output (cmds.c). Two uses of one export, so no second syscall:
 *
 *  - from == RC_OUTPUT_GRAB: freeze the live ring into g_snap and fill *st (total bytes
 *    ever written, first = the oldest byte still kept, active). Returns the snapshot's
 *    length (total - first), which is <= g_size <= OUT_MAX. 0 when capture is off.
 *  - from < g_snap_len: copy up to max bytes from the frozen snapshot at offset `from`;
 *    returns the count. The snapshot does not move while it is streamed out, so a chatty
 *    program cannot wrap the ring between pieces and leave a silent gap.
 *
 * Only cmd_output calls this, one command at a time (the command lock), and ring_put
 * touches g_ring, never g_snap, so the snapshot needs no lock once it is taken.
 *
 * It is an exported syscall, so it validates the caller's pointers the way the other
 * exports do: pspSdkSetK1(0) then caller_buf_ok, which lets our own kernel USB caller
 * pass anything and holds a user-mode Wi-Fi caller to its own memory.
 */
int rcOutput(unsigned int from, char *out, int max, rc_out_stat *st)
{
    int k1 = pspSdkSetK1(0);

    if (from == RC_OUTPUT_GRAB) {
        int intr;
        unsigned int total, sz, first, len, pos, off = 0;
        if (st && !caller_buf_ok(k1, st, sizeof(*st))) { pspSdkSetK1(k1); return 0; }
        intr = sceKernelCpuSuspendIntr();
        total = g_total; sz = (unsigned int)g_size;
        first = (g_active && total > sz) ? total - sz : 0;
        if (st) { st->total = total; st->first = first; st->active = g_active; }
        len = g_active ? total - first : 0;   /* <= sz */
        pos = sz ? first % sz : 0;
        while (off < len) {
            unsigned int chunk = sz - pos;
            if (chunk > len - off) chunk = len - off;
            memcpy(g_snap + off, g_ring + pos, chunk);
            off += chunk;
            pos += chunk;
            if (pos == sz) pos = 0;
        }
        g_snap_len = (int)len;
        sceKernelCpuResumeIntr(intr);
        pspSdkSetK1(k1);
        return (int)len;
    }

    if (max <= 0 || from >= (unsigned int)g_snap_len || !caller_buf_ok(k1, out, max)) {
        pspSdkSetK1(k1);
        return 0;
    }
    int n = g_snap_len - (int)from;
    if (n > max) n = max;
    memcpy(out, g_snap + from, n);
    pspSdkSetK1(k1);
    return n;
}
