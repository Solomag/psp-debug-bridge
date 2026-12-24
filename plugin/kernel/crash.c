/*
 * PSP Debug Bridge: crash log.
 *
 * A default exception handler (the kernel's own just spins until the
 * watchdog turns the PSP off) that writes what happened to crash.log next to
 * the plugin: the cause, EPC, BadVAddr, the registers, the thread and the
 * module + offset of EPC and RA. The crashed thread then sleeps for good, so
 * the rest of the system, and with it the debug link, keeps running: fetch
 * the log with `pspdb crash`, then `pspdb reboot xmb`.
 *
 * The entry (crash_asm.S) is adapted from PSPLINK's exception handler
 * (BSD-3-Clause, notice in crash_asm.S). An exception in an interrupt handler,
 * or more than CRASH_MAX_CTX at once, goes on to the handler registered
 * before ours, untouched.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <psploadcore.h>
#include <pspintrman_kernel.h>
#include <pspthreadman_kernel.h>
#include <string.h>

#include "kpriv.h"
#include "rc_lib.h"
#include "crash.h"

int sceKernelRegisterDefaultExceptionHandler(void *func);
void *sceKernelGetActiveDefaultExceptionHandler(void);

void pspdbExHandler(void);

crash_ctx g_crash_ctx[CRASH_MAX_CTX];

#define CRASH_LOG_MAX   (64 * 1024)     /* start over past this */

static const char *const s_reg[32] = {
    "zr", "at", "v0", "v1", "a0", "a1", "a2", "a3",
    "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
    "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7",
    "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra"
};

static const char *const s_cause[16] = {
    "Interrupt", "TLB modification", "TLB load/inst fetch", "TLB store",
    "Address load/inst fetch", "Address store", "Bus error (instr)", "Bus error (data)",
    "Syscall", "Breakpoint", "Reserved instruction", "Coprocessor unusable",
    "Arithmetic overflow", "Trap", "Unknown 14", "FPU exception"
};

static int s_count;     /* crashes written since start */

static void write_line(SceUID fd, const char *f, ...)
{
    char line[120];
    va_list ap;
    va_start(ap, f);
    int n = kvformat(line, sizeof(line) - 2, f, ap);
    va_end(ap);
    if (n > (int)sizeof(line) - 3) n = sizeof(line) - 3;
    line[n++] = '\r';
    line[n++] = '\n';
    sceIoWrite(fd, line, n);
}

/* "name + 0xoffset" of the module holding addr, or "?" */
static void where(unsigned int addr, char *out, int max)
{
    /* uncached aliases: user 0x4xxxxxxx, kernel 0xAxxxxxxx */
    unsigned int alias = addr >= 0xA0000000 ? 0x20000000 : (addr & 0x40000000);
    SceModule *m = sceKernelFindModuleByAddress(addr);
    if (!m && alias)
        m = sceKernelFindModuleByAddress(addr & ~alias);
    if (!m) { kformat(out, max, "?"); return; }
    SceKernelModuleInfo mi;
    memset(&mi, 0, sizeof(mi));
    mi.size = sizeof(mi);
    char name[29];
    if (sceKernelQueryModuleInfo(m->modid, &mi) >= 0) {
        memcpy(name, mi.name, 28);
        name[28] = 0;
        kformat(out, max, "%s + 0x%X", name, (addr & ~alias) - (mi.text_addr & ~alias));
    } else {
        memcpy(name, m->modname, 27);
        name[27] = 0;
        kformat(out, max, "%s", name);
    }
}

/* bytes of RAM from an address to the end of its memory, 0 = not an aligned RAM address */
static unsigned int ram_room(unsigned int addr)
{
    unsigned int seg = addr & 0xE0000000, a = addr & 0x1FFFFFFF;
    /* user, uncached user, kernel, uncached kernel: the rest is not mapped */
    if ((addr & 3) || (seg != 0 && seg != 0x40000000 && seg != 0x80000000 && seg != 0xA0000000))
        return 0;
    if (a >= 0x08000000 && a < 0x0A000000)  /* RAM, the 32 MB every model has */
        return 0x0A000000 - a;
    if (a >= 0x0A000000 && a < 0x0C000000)  /* the upper 32 MB of later models */
        return 0x0C000000 - a;
    if (a >= 0x00010000 && a < 0x00014000)  /* scratchpad */
        return 0x00014000 - a;
    return 0;
}

/*
 * The top of the crashed thread's stack, for `pspdb symbolize` to find the callers: up to
 * 256 words, 4 a line. Then the modules those words point into, with their load address,
 * so your module is found when neither EPC nor RA is in it. Only RAM is read (a wild sp
 * must not crash the handler), the upper 32 MB only inside the thread's own stack (the
 * PSP-1000 has none), and never past the end of that stack.
 */
static void write_stack(SceUID fd, unsigned int sp, unsigned int low, unsigned int size)
{
    unsigned int left = ram_room(sp);
    if (sp - low < size) {
        if (left > low + size - sp)
            left = low + size - sp;
    } else if ((sp & 0x1FFFFFFF) >= 0x0A000000) {
        left = 0;
    }
    if (left > 256 * 4)
        left = 256 * 4;

    const unsigned int *w = (const unsigned int *)sp;
    int i, n = left / 4;
    for (i = 0; i + 4 <= n; i += 4)
        write_line(fd, "Stack 0x%08X: %08X %08X %08X %08X", sp + i * 4, w[i], w[i + 1], w[i + 2], w[i + 3]);
    for (; i < n; i++)
        write_line(fd, "Stack 0x%08X: %08X", sp + i * 4, w[i]);

    SceUID seen[16];
    int count = 0, k;
    for (i = 0; i < n && count < 16; i++) {
        if (!ram_room(w[i]))
            continue;
        SceModule *m = sceKernelFindModuleByAddress(w[i]);
        if (!m)
            continue;
        for (k = 0; k < count && seen[k] != m->modid; k++)
            ;
        if (k < count)
            continue;
        seen[count++] = m->modid;
        SceKernelModuleInfo mi;
        memset(&mi, 0, sizeof(mi));
        mi.size = sizeof(mi);
        if (sceKernelQueryModuleInfo(m->modid, &mi) < 0)
            continue;
        char name[29];
        memcpy(name, mi.name, 28);
        name[28] = 0;
        write_line(fd, "Module    - %s at 0x%08X", name, mi.text_addr);
    }
}

static void write_crash(const crash_ctx *c, SceUID thid)
{
    char path[160], at[64], clock[24];
    unsigned int code = (c->cause >> 2) & 31;
    const char *what = code < 16 ? s_cause[code] : "Unknown";

    /* the Memory Stick is the PC's now: write once it is back */
    while (ms_taken())
        sceKernelDelayThread(1000 * 1000);
    where(c->epc, at, sizeof(at));
    log_msg("crash: %s at %X (%s), see crash.log", what, c->epc, at);

    kformat(path, sizeof(path), "%scrash.log", g_dir);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    int fresh = 0;
    if (fd >= 0) {
        fresh = sceIoLseek(fd, 0, PSP_SEEK_END) > CRASH_LOG_MAX;
        sceIoClose(fd);
    }
    fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | (fresh ? PSP_O_TRUNC : PSP_O_APPEND), 0777);
    if (fd < 0)
        return;

    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof(ti));
    ti.size = sizeof(ti);
    char tname[33] = "?";
    if (sceKernelReferThreadStatus(thid, &ti) >= 0) {
        memcpy(tname, ti.name, 32);
        tname[32] = 0;
    }
    k_clock(clock, sizeof(clock));
    s_count++;
    write_line(fd, "=== crash %s, %s %s, pspdb %d ===", clock, k_mode(), k_game(), s_count);
    write_line(fd, "Exception - %s (code %d)", what, code);
    write_line(fd, "Thread    - 0x%08X %s", thid, tname);
    write_line(fd, "EPC       - 0x%08X  %s", c->epc, at);
    where(c->r[31], at, sizeof(at));
    write_line(fd, "RA        - 0x%08X  %s", c->r[31], at);
    write_line(fd, "Cause     - 0x%08X", c->cause);
    write_line(fd, "BadVAddr  - 0x%08X", c->badvaddr);
    write_line(fd, "Status    - 0x%08X", c->status);
    write_line(fd, "HI / LO   - 0x%08X 0x%08X", c->hi, c->lo);
    int i;
    for (i = 0; i < 32; i += 4)
        write_line(fd, "%s:0x%08X %s:0x%08X %s:0x%08X %s:0x%08X",
                   s_reg[i], c->r[i], s_reg[i + 1], c->r[i + 1],
                   s_reg[i + 2], c->r[i + 2], s_reg[i + 3], c->r[i + 3]);
    write_stack(fd, c->r[29], (unsigned int)ti.stack, ti.stackSize);
    sceIoWrite(fd, "\r\n", 2);
    sceIoClose(fd);
}

/*
 * Called from crash_asm.S in the crashed thread, in kernel mode on its kernel
 * stack, interrupts off. Returns only to pass the exception on (the context
 * then goes back to the CPU as it was).
 */
crash_ctx *pspdbCrashTrap(crash_ctx *c)
{
    if (sceKernelIsIntrContext())
        return c;
    SceUID thid = sceKernelGetThreadId();
    if (thid < 0)
        return c;
    /* a crash while this thread writes its log: give up that log, just stop the thread */
    int i, nested = 0;
    for (i = 0; i < CRASH_MAX_CTX; i++)
        if (&g_crash_ctx[i] != c && g_crash_ctx[i].used && g_crash_ctx[i].thid == thid) {
            nested = 1;
            g_crash_ctx[i].thid = 0;
            g_crash_ctx[i].used = 0;
        }
    c->thid = thid;

    /* past this point there is no way back: interrupts on, as a thread */
    unsigned int s;
    __asm__ __volatile__("mfc0 %0, $12\n\tori %0, %0, 1\n\tmtc0 %0, $12\n\tnop" : "=&r"(s));

    if (!nested)
        write_crash(c, thid);
    c->thid = 0;
    c->used = 0;                /* free for the next crash */
    rcLock(0);                  /* one of our command threads: let the other link go on */
    /* With dispatch suspended both calls fail at once and this spins; the
     * kernel's own handler would spin too, with interrupts off. */
    for (;;) {
        if (sceKernelSleepThread() < 0)
            sceKernelDelayThread(1000 * 1000);
    }
    return c;
}

/*
 * mode: 0 off; 1 on unless another debugger's handler is in place; 2 on anyway.
 * The kernel's own handler (the endless loop) comes back as an address inside
 * sceExceptionManager, not NULL (6.61).
 */
int crash_init(int mode)
{
    int i;
    char owner[28] = "-";
    if (mode <= 0)
        return -1;
    void *active = sceKernelGetActiveDefaultExceptionHandler();
    if (active) {
        SceModule *m = sceKernelFindModuleByAddress((u32)active);
        if (m) {
            memcpy(owner, m->modname, 27);
            owner[27] = 0;
        } else
            strcpy(owner, "?");
    }
    if (active && strcmp(owner, "sceExceptionManager") && mode < 2) {
        log_msg("crash log: %s set an exception handler first (%X), staying off", owner, (u32)active);
        return -2;
    }
    memset(g_crash_ctx, 0, sizeof(g_crash_ctx));
    for (i = 0; i < CRASH_MAX_CTX - 1; i++)
        g_crash_ctx[i].next = &g_crash_ctx[i + 1];
    int r = sceKernelRegisterDefaultExceptionHandler((void *)pspdbExHandler);
    log_msg("crash log: handler %X (before: %X %s)", r, (u32)active, owner);
    return r;
}

typedef char crash_ctx_size_check[sizeof(crash_ctx) == CTX_SIZE ? 1 : -1];
