/* A program whose hot function is known, for trying `pspdb profile` on a PSP.
 *
 * Main thread: hot : warm : cold = 7 : 2 : 1 of the work, without pausing. A
 * second thread waits for vblank and spends the time in sceKernelDcacheWritebackAll,
 * a system call. g_rounds counts finished rounds: read twice (pspdb peek) it gives
 * the program's speed, with and without the profiler.
 * The main thread never waits, so it runs below the plugin's threads (priority 48
 * in pspdb.ini): at the usual 32 it would leave them no time and the PSP would
 * drop off the network.
 */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <psprtc.h>

PSP_MODULE_INFO("ProfTest", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);

volatile unsigned int g_rounds;
volatile unsigned int g_sink;

#define WORK(n) do { unsigned int i, x = g_sink; for (i = 0; i < (n); i++) x = x * 1103515245u + 12345u; g_sink = x; } while (0)

__attribute__((noinline)) void hot(void)  { WORK(7000); }
__attribute__((noinline)) void warm(void) { WORK(2000); }
__attribute__((noinline)) void cold(void) { WORK(1000); }

__attribute__((noinline)) void one_round(void)
{
    hot();
    warm();
    cold();
    g_rounds++;
}

__attribute__((noinline)) void flush_caches(void)
{
    int i;
    for (i = 0; i < 20; i++)
        sceKernelDcacheWritebackAll();
}

static int flusher(SceSize args, void *argp)
{
    (void)args; (void)argp;
    for (;;) {
        sceDisplayWaitVblankStart();
        flush_caches();
    }
    return 0;
}

int main(void)
{
    SceUID th = sceKernelCreateThread("flusher", flusher, 0x18, 0x1000, THREAD_ATTR_USER, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 0x50);
    for (;;)
        one_round();
}
