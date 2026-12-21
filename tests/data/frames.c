/* Fixture for test_symbolize.py: a small PRX with a call chain, built by build-frames.sh */
#include <pspkernel.h>

PSP_MODULE_INFO("frames", 0, 1, 0);

volatile int g_sink;

__attribute__((noinline)) void leaf_crash(volatile int *p)
{
    *p = 1;                     /* the faulting store */
}

__attribute__((noinline)) void middle(int n)
{
    leaf_crash((volatile int *)n);
    g_sink++;
}

__attribute__((noinline)) void outer(int n)
{
    middle(n + 1);
    g_sink++;
}

int module_start(SceSize args, void *argp)
{
    (void)argp;
    sceKernelDelayThread(1);     /* one import, psp-fixup-imports wants a stub section */
    outer(args);
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    return 0;
}
