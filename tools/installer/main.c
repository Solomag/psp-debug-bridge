/*
 * PSP Debug Bridge setup: one EBOOT that carries the plugin. X writes the plugin files to
 * ms0:/SEPLUGINS/pspdb/ (the settings file only if there is none) and switches the plugin on in
 * ms0:/SEPLUGINS/PLUGINS.TXT (the three lines for vsh, umd and homebrew); triangle switches it off.
 * Started from the built-in storage of a PSP Go (ef0:), it uses ef0: for all of that instead.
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

extern const unsigned char pl_prx[], pl_net[], pl_ini[];
extern const unsigned int pl_prx_len, pl_net_len, pl_ini_len;

/* the drive this program was started from: ms0: (Memory Stick) or ef0: (the built-in storage of
 * a PSP Go); the plugin and PLUGINS.TXT go to the same drive */
static char g_drv[8] = "ms0:";
static const char *at(const char *tail)
{
    static char b[4][72];
    static int i;
    char *p = b[i++ & 3];
    snprintf(p, 72, "%s%s", g_drv, tail);
    return p;
}
#define SEP     at("/SEPLUGINS")
#define DIR     at("/SEPLUGINS/pspdb")
#define F_PRX   at("/SEPLUGINS/pspdb/pspdb.prx")
#define F_NET   at("/SEPLUGINS/pspdb/pspdb_net.prx")
#define F_INI   at("/SEPLUGINS/pspdb/pspdb.ini")
#define PLUGINS at("/SEPLUGINS/PLUGINS.TXT")
#define BACKUP  at("/SEPLUGINS/PLUGINS.TXT.pspdb-backup")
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

/* 1: the file is there and equals d, 0: it differs, -1: missing */
static int same_file(const char *path, const unsigned char *d, unsigned n)
{
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) return -1;
    static unsigned char buf[4096];
    unsigned off = 0;
    int ok = 1;
    for (;;) {
        int r = sceIoRead(fd, buf, sizeof(buf));
        if (r < 0) { ok = 0; break; }
        if (r == 0) break;
        if (off + (unsigned)r > n || memcmp(buf, d + off, r)) { ok = 0; break; }
        off += r;
    }
    sceIoClose(fd);
    return ok && off == n;
}

/* written under a temporary name and checked, then moved over the old file: a failure on the way
 * leaves the old file (or nothing) in place, never a cut-off one */
static int put_file(const char *path, const unsigned char *d, unsigned n)
{
    char tmp[64];
    if (same_file(path, d, n) == 1) return 0;
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    if (write_all(tmp, (const char *)d, (int)n) < 0 || same_file(tmp, d, n) != 1) {
        sceIoRemove(tmp);
        pspDebugScreenPrintf("Cannot write %s\n", path);
        return -1;
    }
    sceIoRemove(path);
    if (sceIoRename(tmp, path) < 0) {
        pspDebugScreenPrintf("Cannot move %s into place\n", path);
        return -1;
    }
    return 0;
}

/* the plugin files from this program onto the card; the settings file only when there is none */
static int install_files(void)
{
    sceIoMkdir(SEP, 0777);
    sceIoMkdir(DIR, 0777);
    if (put_file(F_PRX, pl_prx, pl_prx_len) < 0) return -1;
    if (put_file(F_NET, pl_net, pl_net_len) < 0) return -1;
    if (!exists(F_INI) && put_file(F_INI, pl_ini, pl_ini_len) < 0) return -1;
    pspDebugScreenPrintf("Plugin files written to %s/\n", DIR);
    return 0;
}

static void status(const char *title)
{
    pspDebugScreenClear();
    pspDebugScreenSetXY(0, 0);
    pspDebugScreenPrintf("PSP Debug Bridge setup\n======================\n\n%s\n\n", title);
}

static int do_edit(int mode)
{
    if (mode == PE_INSTALL && install_files() < 0) return -1;   /* files first: a failure leaves PLUGINS.TXT alone */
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
    if (r.other_off) pspDebugScreenPrintf(", %d pspdb line(s) of the other drive switched off", r.other_off);
    pspDebugScreenPrintf(made ? ".\nA copy of the old file: PLUGINS.TXT.pspdb-backup\n"
                              : ".\nThe backup copy from the first change (PLUGINS.TXT.pspdb-backup) stays as it was.\n");
    pspDebugScreenPrintf("\nRestart the PSP now (power off and on) to %s.\n",
                         mode == PE_INSTALL ? "load the plugin" : "unload the plugin");
    return 1;
}

int main(int argc, char **argv)
{
    if (argc > 0 && argv && argv[0] && !strncmp(argv[0], "ef0:", 4)) strcpy(g_drv, "ef0:");
    pe_set_drive(g_drv);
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

    for (;;) {
        int f1 = same_file(F_PRX, pl_prx, pl_prx_len), f2 = same_file(F_NET, pl_net, pl_net_len);
        status(f1 == 1 && f2 == 1 ? "Plugin files: up to date."
               : f1 < 0 || f2 < 0 ? "Plugin files: missing (X puts them there)."
                                   : "Plugin files: another version (X replaces them).");
        pspDebugScreenPrintf("Drive: %s (the one this program was started from)\n", g_drv);
        int n = read_all(PLUGINS);
        pe_report r;
        if (n >= 0 && pe_edit(g_in, n, g_out, sizeof(g_out), PE_DISABLE, &r) >= 0)
            pspDebugScreenPrintf("PLUGINS.TXT: pspdb lines found: %d, on: %d\n\n", r.found, r.was_on);
        pspDebugScreenPrintf("X        install the plugin and switch it on\nTRIANGLE switch it off\nO        quit\n\n");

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
