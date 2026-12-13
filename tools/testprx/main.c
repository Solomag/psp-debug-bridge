/*
 * Test module for `psp load`: a user prx that starts one thread
 * ("rc_test_thread", visible in `psp ps`) and logs start/stop to
 * testprx.log next to itself.
 */
#include <pspkernel.h>

PSP_MODULE_INFO("RcTestPrx", 0, 1, 0);

static char g_log[160] = "ms0:/SEPLUGINS/RemoteControl/testprx.log";
static volatile int g_run;
static SceUID g_th = -1;

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

static void log_line(const char *s)
{
    SceUID fd = sceIoOpen(g_log, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, s, slen(s));
        sceIoWrite(fd, "\r\n", 2);
        sceIoClose(fd);
    }
}

static int test_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    while (g_run)
        sceKernelDelayThread(200 * 1000);
    return 0;
}

int module_start(SceSize args, void *argp)
{
    /* the argument is our own path: log next to it */
    if (args > 0 && argp) {
        const char *p = argp;
        int i, cut = -1;
        for (i = 0; p[i] && i < 140; i++)
            if (p[i] == '/') cut = i;
        if (cut > 0) {
            const char *name = "testprx.log";
            for (i = 0; i <= cut; i++) g_log[i] = p[i];
            for (i = 0; name[i]; i++) g_log[cut + 1 + i] = name[i];
            g_log[cut + 1 + i] = 0;
        }
    }
    g_run = 1;
    g_th = sceKernelCreateThread("rc_test_thread", test_thread, 0x60, 0x800, 0, NULL);
    if (g_th >= 0)
        sceKernelStartThread(g_th, 0, NULL);
    log_line("testprx: start");
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args; (void)argp;
    g_run = 0;
    if (g_th >= 0) {
        SceUInt t = 2 * 1000 * 1000;
        sceKernelWaitThreadEnd(g_th, &t);
        sceKernelDeleteThread(g_th);
    }
    log_line("testprx: stop");
    return 0;
}
