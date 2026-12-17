/*
 * PSP Debug Bridge setup: a small EBOOT that switches the plugin on in ms0:/SEPLUGINS/PLUGINS.TXT
 * (the three lines for vsh, umd and homebrew), or off again. The plugin files themselves come
 * from the zip: unpack it into the root of the Memory Stick, then run this once.
 * X: install / switch on   TRIANGLE: switch off   O: quit.
 * The first change keeps a copy as PLUGINS.TXT.pspdb-backup. Restart the PSP afterwards.
 */
#include <pspkernel.h>
#include <pspdebug.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspiofilemgr.h>
#include <string.h>
#include <stdio.h>
#include "pluginsedit.h"

PSP_MODULE_INFO("pspdb_setup", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);

#define PLUGINS "ms0:/SEPLUGINS/PLUGINS.TXT"
#define BACKUP  "ms0:/SEPLUGINS/PLUGINS.TXT.pspdb-backup"
#define MAXF    16384

static char g_in[MAXF], g_out[MAXF + 512];

static int exit_cb(int a1, int a2, void *c) { (void)a1; (void)a2; (void)c; sceKernelExitGame(); return 0; }
static int cb_thread(SceSize s, void *p) { (void)s; (void)p; int id = sceKernelCreateCallback("exit", exit_cb, NULL); sceKernelRegisterExitCallback(id); sceKernelSleepThreadCB(); return 0; }

static int exists(const char *p) { SceIoStat st; return sceIoGetstat(p, &st) >= 0; }

/* the whole file into g_in: its length, 0 when there is no file, < 0 when it is too big or unreadable */
static int read_all(const char *path)
{
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd == (int)0x80010002) return 0;      /* no such file */
    if (fd < 0) return -1;                    /* there, but cannot be opened: never treat as empty */
    int n = sceIoRead(fd, g_in, MAXF);
    char extra;
    int more = n == MAXF ? sceIoRead(fd, &extra, 1) : 0;
    sceIoClose(fd);
    return n < 0 || more > 0 ? -1 : n;
}

static int write_all(const char *path, const char *d, int n)
{
    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) return -1;
    int w = n ? sceIoWrite(fd, d, n) : 0;
    sceIoClose(fd);
    return w == n ? 0 : -1;
}

static void status(const char *title)
{
    pspDebugScreenClear();
    pspDebugScreenSetXY(0, 0);
    pspDebugScreenPrintf("PSP Debug Bridge setup\n======================\n\n%s\n\n", title);
}

static int do_edit(int mode)
{
    int n = read_all(PLUGINS);
    if (n < 0) { pspDebugScreenPrintf("PLUGINS.TXT is unreadable or over %d bytes: not touched.\n", MAXF); return -1; }
    pe_report r;
    int m = pe_edit(g_in, n, g_out, sizeof(g_out), mode, &r);
    if (m < 0) { pspDebugScreenPrintf("PLUGINS.TXT would get too big: not touched.\n"); return -1; }
    if (m > MAXF) { pspDebugScreenPrintf("PLUGINS.TXT would get over %d bytes: not touched.\n", MAXF); return -1; }
    if (m == n && !memcmp(g_in, g_out, n)) {
        pspDebugScreenPrintf(mode == PE_INSTALL ? "Nothing to change: the plugin is already switched on.\n"
                                                : "Nothing to change: the plugin is already off.\n");
        return 0;
    }
    int made = 0;
    if (n > 0 && !exists(BACKUP)) {
        if (write_all(BACKUP, g_in, n) < 0) {
            pspDebugScreenPrintf("Cannot write the backup copy: PLUGINS.TXT not touched.\n");
            return -1;
        }
        made = 1;
    }
    if (write_all(PLUGINS, g_out, m) < 0) { pspDebugScreenPrintf("Cannot write PLUGINS.TXT.\n"); return -1; }
    int chk = read_all(PLUGINS);
    if (chk != m || memcmp(g_in, g_out, m)) {
        pspDebugScreenPrintf("Written, but reading it back does not match: check PLUGINS.TXT by hand.\n");
        return -1;
    }
    if (mode == PE_INSTALL)
        pspDebugScreenPrintf("Done: %d line(s) added, %d switched on", r.added, r.turned_on);
    else
        pspDebugScreenPrintf("Done: %d line(s) switched off", r.turned_off);
    if (r.old_off) pspDebugScreenPrintf(", %d old RemoteControl line(s) switched off", r.old_off);
    pspDebugScreenPrintf(made ? ".\nA copy of the old file: PLUGINS.TXT.pspdb-backup\n\nRestart"
                              : ".\nThe backup copy from the first change (PLUGINS.TXT.pspdb-backup) stays as it was.\n\nRestart the PSP now (power off and on) to %s.\n",
                         mode == PE_INSTALL ? "load the plugin" : "unload the plugin");
    return 1;
}

int main(void)
{
    /* own display setup: pspDebugScreenInit() passes the uncached VRAM address 0x44000000 to
     * sceDisplaySetFrameBuf, which leaves the screen black on a PSP-3000 with ARK 6.61; the plain
     * address 0x04000000 works (and lets the debug link's screenshot see the frame) */
    sceDisplaySetMode(0, 480, 272);
    sceDisplaySetFrameBuf((void *)0x04000000, 512, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
    sceDisplayWaitVblankStart();
    pspDebugScreenInitEx((void *)0x44000000, PSP_DISPLAY_PIXEL_FORMAT_8888, 0);
    int th = sceKernelCreateThread("cb", cb_thread, 0x11, 0xFA0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    int have = exists("ms0:/SEPLUGINS/pspdb/pspdb.prx") && exists("ms0:/SEPLUGINS/pspdb/pspdb_net.prx");
    for (;;) {
        status(have ? "Plugin files found in ms0:/SEPLUGINS/pspdb/."
                    : "The plugin files are not in ms0:/SEPLUGINS/pspdb/ yet.\nUnpack the zip into the root of the Memory Stick first\n(it holds SEPLUGINS/pspdb/ and this program).");
        int n = read_all(PLUGINS);
        pe_report r;
        if (n >= 0 && pe_edit(g_in, n, g_out, sizeof(g_out), PE_DISABLE, &r) >= 0)
            pspDebugScreenPrintf("PLUGINS.TXT: pspdb lines found: %d, on: %d\n\n", r.found, r.was_on);
        pspDebugScreenPrintf("X        switch the plugin on (vsh, umd, homebrew)\nTRIANGLE switch it off\nO        quit\n\n");
        if (!have) pspDebugScreenPrintf("(switching on is blocked until the files are there)\n\n");

        SceCtrlData pad;
        unsigned prev = 0xFFFFFFFF;
        int choice = 0;
        while (!choice) {
            sceCtrlReadBufferPositive(&pad, 1);
            unsigned b = pad.Buttons;
            if (prev != 0xFFFFFFFF) {
                unsigned down = b & ~prev;
                if (down & PSP_CTRL_CROSS) choice = 1;
                else if (down & PSP_CTRL_TRIANGLE) choice = 2;
                else if (down & PSP_CTRL_CIRCLE) choice = 3;
            }
            prev = b;
            sceDisplayWaitVblankStart();
        }
        if (choice == 3) break;
        if (choice == 1 && !have) continue;
        status(choice == 1 ? "Switching the plugin on..." : "Switching the plugin off...");
        int rc = do_edit(choice == 1 ? PE_INSTALL : PE_DISABLE);
        pspDebugScreenPrintf("\nPress O to quit, X to go back.\n");
        for (prev = 0xFFFFFFFF;;) {
            sceCtrlReadBufferPositive(&pad, 1);
            unsigned b = pad.Buttons;
            if (prev != 0xFFFFFFFF) {
                unsigned down = b & ~prev;
                if (down & PSP_CTRL_CIRCLE) { sceKernelExitGame(); return rc < 0; }
                if (down & PSP_CTRL_CROSS) break;
            }
            prev = b;
            sceDisplayWaitVblankStart();
        }
    }
    sceKernelExitGame();
    return 0;
}
