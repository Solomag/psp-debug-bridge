/*
 * PSP Debug Bridge: the sampling profiler (RC_CMD_PROF).
 *
 * One of the four hardware timers of sceSystimer interrupts the CPU at the
 * asked rate; its handler notes where the CPU was. The kernel's interrupt
 * dispatcher (see uOFW, interruptman/start.S) has by then saved the registers
 * of the interrupted thread in the thread's context and passes the interrupted
 * PC on to the handler, so nothing is stopped, switched or patched: a sample
 * is a few loads and four stores. Samples go to a kernel buffer that the PC
 * reads after the measurement, so the links are idle while it runs.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspsysmem_kernel.h>
#include <pspthreadman.h>
#include <pspthreadman_kernel.h>
#include <systemctrl.h>
#include <string.h>

#include "rc_protocol.h"
#include "rc_lib.h"
#include "kpriv.h"

/* kernel memory left for everyone else */
#define PROF_KEEP_FREE  (64 * 1024)
#define PROF_MIN        256         /* fewer samples than this say nothing */
#define PROF_MAX        65536       /* 1 MB */
#define PROF_MAX_THREADS 128

/* SysTimerForKernel (6.60 / 6.61 NIDs); found at run time, the SDK has no stubs */
typedef int (*TimerCb)(int id, unsigned int count, void *common, unsigned int epc);
static int (*t_alloc)(void);
static int (*t_free)(int id);
static int (*t_start)(int id);
static int (*t_prescale)(int id, int num, int den);
static int (*t_handler)(int id, int cycle, TimerCb cb, void *common);

static rc_prof_sample *s_buf;
static SceUID s_mem = -1;
static volatile unsigned int s_count;
static unsigned int s_cap, s_rate, s_t0;
static volatile unsigned int s_t1;
static int s_timer = -1;
static volatile int s_running;
/* A PC tool that is killed never asks for the buffer to be freed. It goes once no profiler
 * command has come for this long after the time the measurement was asked to take. */
#define PROF_IDLE_US    (120u * 1000 * 1000)
#define PROF_RUN_MAX_S  600u                    /* the PC tool measures for 600 s at most */
static volatile unsigned int s_used;            /* the last profiler command, system time */
static volatile unsigned int s_grace;           /* after START: how long the PC waits before it comes back */
static int s_sweeper;

/* the interrupted thread's context, as the dispatcher saves it (word offsets) */
#define ICTX_RA     (188 / 4)
/* the frame a syscall leaves on the thread's kernel stack */
#define SC_RA       (12 / 4)

#define COP0_CTRL(n) ({ unsigned int v_; __asm__ volatile ("cfc0 %0, $" #n : "=r"(v_)); v_; })

static int kptr(unsigned int a)
{
    return a >= 0x88000000 && a < 0x8C000000 && !(a & 3);
}

/* in the timer's interrupt. -1: go on; anything else stops the timer */
static int on_tick(int id, unsigned int count, void *common, unsigned int epc)
{
    (void)id; (void)count; (void)common;
    unsigned int n = s_count;
    if (!s_running || n >= s_cap) {
        s_running = 0;
        return 0;
    }
    rc_prof_sample *s = &s_buf[n];
    s->pc = epc;
    s->ra = s->caller = s->thread = 0;
    if (COP0_CTRL(13) <= 1) {       /* how deep in interrupts: 1 = only ours, so a thread was interrupted */
        unsigned int ctx = COP0_CTRL(14), tcb = COP0_CTRL(16);
        if (kptr(ctx)) {
            s->thread = ctx;
            s->ra = ((unsigned int *)ctx)[ICTX_RA];
        }
        /* in the kernel for a syscall: the user code that made it */
        if ((epc & 0x80000000) && kptr(tcb)) {
            unsigned int sc = *(unsigned int *)tcb;
            if (kptr(sc))
                s->caller = ((unsigned int *)sc)[SC_RA];
        }
    }
    s_count = n + 1;
    s_t1 = sceKernelGetSystemTimeLow();
    if (n + 1 >= s_cap) {
        s_running = 0;
        return 0;
    }
    return -1;
}

static int find_timer(void)
{
    static const char *const mod = "sceSystimer", *const lib = "SysTimerForKernel";
    if (t_handler)
        return 0;
    t_alloc = (void *)sctrlHENFindFunction(mod, lib, 0x893DEC1A);
    t_free = (void *)sctrlHENFindFunction(mod, lib, 0x93B952D1);
    t_start = (void *)sctrlHENFindFunction(mod, lib, 0x4BC8C61C);
    t_prescale = (void *)sctrlHENFindFunction(mod, lib, 0xCAC43FEB);
    if (!t_alloc || !t_free || !t_start || !t_prescale)
        return RC_PROF_ERR_TIMER;
    t_handler = (void *)sctrlHENFindFunction(mod, lib, 0xEEE11CA5);
    return t_handler ? 0 : RC_PROF_ERR_TIMER;
}

static void prof_stop(void)
{
    if (s_timer >= 0) {
        t_free(s_timer);            /* stops it and turns its interrupt off */
        s_timer = -1;
    }
    s_running = 0;
}

static void prof_free(void)
{
    prof_stop();
    s_count = s_cap = 0;
    s_buf = NULL;
    if (s_mem >= 0)
        sceKernelFreePartitionMemory(s_mem);
    s_mem = -1;
}

/* Started with the first measurement and kept: it frees under the lock that every command holds,
 * so never under a command that reads the buffer. */
static int sweep_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    for (;;) {
        sceKernelDelayThread(5 * 1000 * 1000);
        if (s_mem < 0 || rcLock(1) < 0)
            continue;
        unsigned int now = sceKernelGetSystemTimeLow();
        if (s_mem >= 0 && now - s_used > s_grace + PROF_IDLE_US) {
            unsigned int n = s_cap;
            prof_free();
            log_msg("prof: nobody came for the %d samples, memory freed", n);
        }
        rcLock(0);
    }
    return 0;
}

/* rate in Hz, want: samples. Without memory for that many, the rate goes down so that the time is kept */
static int prof_start(unsigned int rate, unsigned int want)
{
    int r;
    if (rate < RC_PROF_RATE_MIN || rate > RC_PROF_RATE_MAX || !want)
        return RC_PROF_ERR_ARG;
    prof_free();
    if ((r = find_timer()) < 0)
        return r;
    if (want < PROF_MIN) want = PROF_MIN;
    if (want > PROF_MAX) want = PROF_MAX;
    int room = (int)sceKernelPartitionMaxFreeMemSize(PSP_MEMORY_PARTITION_KERNEL) - PROF_KEEP_FREE;
    unsigned int cap = room > 0 ? (unsigned int)room / sizeof(rc_prof_sample) : 0;
    if (cap < PROF_MIN)
        return RC_PROF_ERR_MEMORY;
    if (cap < want) {
        rate = rate * cap / want;
        if (rate < RC_PROF_RATE_MIN) rate = RC_PROF_RATE_MIN;
        want = cap;
    }
    s_mem = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_KERNEL, "pspdb_prof", PSP_SMEM_High,
                                          want * sizeof(rc_prof_sample), NULL);
    if (s_mem < 0)
        return RC_PROF_ERR_MEMORY;
    s_buf = sceKernelGetBlockHeadAddr(s_mem);
    s_cap = want;
    s_rate = rate;
    s_timer = t_alloc();
    if (s_timer < 0) {
        prof_free();
        return RC_PROF_ERR_BUSY;
    }
    log_msg("prof: %d Hz, %d samples", rate, want);     /* before the timer runs: it writes to the Memory Stick */
    r = t_prescale(s_timer, 1, 48);         /* 48 MHz / 48: counts microseconds */
    s_t0 = s_t1 = sceKernelGetSystemTimeLow();
    s_running = 1;
    if (r >= 0) r = t_handler(s_timer, 1000000 / rate, on_tick, NULL);
    if (r >= 0) r = t_start(s_timer);
    if (r < 0) {
        prof_free();
        return r;
    }
    if (!s_sweeper) {
        SceUID th = sceKernelCreateThread("pspdb_profsweep", sweep_thread, 0x50, 0x1000, 0, NULL);
        if (th >= 0 && sceKernelStartThread(th, 0, NULL) >= 0)
            s_sweeper = 1;
    }
    return (int)want;
}

/* rc_prof_thread entries from thread number `first` on: which thread a context belongs to */
static int prof_threads(int first, rc_prof_thread *out, int max)
{
    static SceUID ids[PROF_MAX_THREADS];
    int n = 0, i, k = 0;
    if (first < 0)
        return 0;
    if (sceKernelGetThreadmanIdList(SCE_KERNEL_TMID_Thread, ids, PROF_MAX_THREADS, &n) < 0)
        return -1;
    if (n > PROF_MAX_THREADS) n = PROF_MAX_THREADS;
    for (i = first; i < n && k < max; i++, k++) {
        SceKernelThreadKInfo ti;
        memset(&ti, 0, sizeof(ti));
        ti.size = sizeof(ti);
        memset(&out[k], 0, sizeof(out[k]));
        out[k].uid = ids[i];
        if (sceKernelReferThreadDebugStatus(ids[i], &ti) < 0)
            continue;               /* gone meanwhile: context 0 */
        out[k].thread = (unsigned int)ti.thContext;
        memcpy(out[k].name, ti.name, sizeof(out[k].name) - 1);
    }
    return k;
}

int rcProf(int op, unsigned int a, unsigned int b, void *dst, int max)
{
    int k1 = pspSdkSetK1(0);
    unsigned int d = (unsigned int)dst;
    int ret = RC_PROF_ERR_ARG;
    if (max < 0 || (max && (!dst || ((k1 & 0x100000) && ((d | (d + max)) & 0x80000000)))))
        goto out;
    s_used = sceKernelGetSystemTimeLow();
    s_grace = 0;
    switch (op) {
    case RC_PROF_STATUS: {
        rc_prof_status st;
        if (max < (int)sizeof(st)) break;
        st.running = s_running;
        st.count = s_count;
        st.capacity = s_cap;
        st.rate = s_rate;
        st.elapsed_us = s_t1 - s_t0;
        memcpy(dst, &st, sizeof(st));
        ret = sizeof(st);
        break;
    }
    case RC_PROF_START:
        ret = prof_start(a, b);
        if (ret >= 0) {                 /* as asked, not as the memory allowed: the PC sleeps that long */
            unsigned int s = b / a;
            s_grace = (s > PROF_RUN_MAX_S ? PROF_RUN_MAX_S : s) * 1000000u;
        }
        break;
    case RC_PROF_STOP:
        prof_stop();
        ret = (int)s_count;
        break;
    case RC_PROF_READ: {
        unsigned int n = s_count, k = (unsigned int)max / sizeof(rc_prof_sample);
        if (a >= n) { ret = 0; break; }
        if (k > n - a) k = n - a;
        memcpy(dst, s_buf + a, k * sizeof(rc_prof_sample));
        ret = k * sizeof(rc_prof_sample);
        break;
    }
    case RC_PROF_FREE:
        prof_free();
        ret = 0;
        break;
    case RC_PROF_THREADS:
        ret = prof_threads(a, dst, max / (int)sizeof(rc_prof_thread));
        if (ret > 0) ret *= sizeof(rc_prof_thread);
        break;
    }
out:
    pspSdkSetK1(k1);
    return ret;
}
