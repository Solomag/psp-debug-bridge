/*
 * PSP Debug Bridge: PLUGINS.TXT taken back when the PSP did not boot with it.
 *
 * ARK reads PLUGINS.TXT once per boot and starts the plugins in the order of
 * their lines, one after another, before the XMB is loaded. `pspdb plugins`
 * leaves the old list as PLUGINS.TXT.pspdb-armed before it changes the list. Then:
 *   boot 1: our module_start renames .pspdb-armed to .pspdb-trying; once the
 *           XMB draws frames, .pspdb-trying is deleted: the new list is good.
 *   boot 2: .pspdb-trying is still there, so boot 1 never got to a working XMB:
 *           the old list goes back and the PSP restarts at once, because ARK has
 *           already read the bad list and would start the rest of it after us.
 * Not covered: a plugin that hangs before ours in the list, pspdb itself off or
 * broken, a hang after the XMB was seen working, ARK's own list in its folder
 * or on ef0:. The state is the file's name, so each step is one rename; only putting the
 * list back takes two, and power lost right between them leaves no PLUGINS.TXT.
 * A game started before the XMB was judged proves nothing (START at power-on boots
 * without plugins): the check starts over with the next XMB.
 */
#include <pspkernel.h>
#include <pspinit.h>
#include <systemctrl.h>
#include <string.h>

#include "rc_lib.h"
#include "kpriv.h"

#define LIST    "ms0:/SEPLUGINS/PLUGINS.TXT"
#define ARMED   LIST ".pspdb-armed"
#define TRYING  LIST ".pspdb-trying"
#define FAILED  LIST ".pspdb-failed"     /* the list that did not boot, for the PC to report */
#define NEWLIST LIST ".pspdb-new"

#define NO_FILE ((int)0x80010002)
#define SETTLE_US (15 * 1000 * 1000)     /* from the XMB's module to the first look at its frames */

static int exists(const char *path)
{
    SceIoStat st;
    memset(&st, 0, sizeof(st));
    return sceIoGetstat(path, &st) >= 0;
}

/* src written to dst and read back; the size, or < 0 */
static int copy_checked(const char *src, const char *dst)
{
    static char a[512], b[512];
    int n = 0, total = 0, bad = 0;
    SceUID in = sceIoOpen(src, PSP_O_RDONLY, 0);
    if (in < 0) return in;
    SceUID out = sceIoOpen(dst, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (out < 0) { sceIoClose(in); return out; }
    while ((n = sceIoRead(in, a, sizeof(a))) > 0) {
        if (sceIoWrite(out, a, n) != n) { bad = 1; break; }
        total += n;
    }
    if (n < 0) bad = 1;
    if (sceIoClose(out) < 0) bad = 1;
    if (!bad) {
        sceIoLseek32(in, 0, PSP_SEEK_SET);
        out = sceIoOpen(dst, PSP_O_RDONLY, 0);
        if (out < 0) bad = 1;
        else {
            do {
                n = sceIoRead(in, a, sizeof(a));
                if (n < 0 || sceIoRead(out, b, sizeof(b)) != n || memcmp(a, b, n)) { bad = 1; break; }
            } while (n > 0);
            sceIoClose(out);
        }
    }
    sceIoClose(in);
    if (bad || total == 0) { sceIoRemove(dst); return -1; }
    return total;
}

static int put_back(void)
{
    int r = copy_checked(TRYING, NEWLIST);
    if (r < 0) return r;
    sceIoRemove(FAILED);
    r = sceIoRename(LIST, FAILED);
    if (r < 0 && exists(LIST)) return r;
    r = sceIoRename(NEWLIST, LIST);
    if (r < 0) sceIoRename(FAILED, LIST);
    return r;
}

static int guard_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    int i, v[3];
    while (!sceKernelFindModuleByName("vsh_module"))
        sceKernelDelayThread(200 * 1000);
    sceKernelDelayThread(SETTLE_US);
    /* a working XMB flips its buffers all the time (~60 per second) */
    for (i = 0; ; i++) {
        v[0] = 0;
        if (!g_storage && rcFps(1000, v) >= 0 && v[0] >= 10) break;
        if (i == 0) log_msg("guard: no frames from the XMB yet (%d)", v[0]);
        sceKernelDelayThread(1000 * 1000);
    }
    /* until it is gone: the stick may be the PC's for a while ("USB Connection") */
    for (i = 0; ; i++) {
        int r = sceIoRemove(TRYING);
        if (i == 0 || r >= 0) log_msg("guard: the XMB works, the new PLUGINS.TXT stays: %X", r);
        if (r >= 0 || r == NO_FILE) break;
        sceKernelDelayThread(1000 * 1000);
    }
    return sceKernelExitDeleteThread(0);
}

/* ARK asks this before it starts each plugin after ours; below 0: do not start it */
static int no_plugins(const char *path, int modid)
{
    (void)path; (void)modid;
    return -1;
}

/* module_start, before anything else of ours */
void guard_boot(void)
{
    int r;
    if (sceKernelInitApitype() < 0x200) {
        if (exists(TRYING)) {
            sceIoRemove(ARMED);
            log_msg("guard: a program started before the XMB was checked, checked next time: %X", sceIoRename(TRYING, ARMED));
        }
        return;
    }
    if (exists(TRYING)) {
        r = put_back();
        log_msg("guard: the last boot did not reach a working XMB, old PLUGINS.TXT put back: %X", r);
        if (r < 0) return;                          /* tried again on the next boot */
        sceIoRemove(ARMED);
        if (sceIoRemove(TRYING) < 0) return;        /* no restart: it could go on forever */
        int (*cold)(int) = (void *)sctrlHENFindFunction("scePower_Service", "scePower", 0x0442D852);
        /* sctrlHENSetPluginHandler of ARK, not in the SDK. The reset is carried out only once more
         * of the system has started, and the rest of the bad list must not hang the PSP before that.
         * (sctrlKernelExitVSH here hangs a PSP-3000.) */
        void *(*handler)(void *) = (void *)sctrlHENFindFunction("SystemControl", "SystemCtrlPrivate", 0x77E68D5F);
        if (cold && handler) handler(no_plugins);
        log_msg("guard: restarting (%X), other plugins held (%X)", (unsigned int)cold, (unsigned int)handler);
        if (cold) cold(0);
        return;
    }
    if (!exists(ARMED)) return;
    r = sceIoRename(ARMED, TRYING);
    log_msg("guard: first boot with a changed PLUGINS.TXT: %X", r);
    if (r < 0) return;
    SceUID th = sceKernelCreateThread("pspdb_guard", guard_thread, 0x50, 0x1000, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
}
