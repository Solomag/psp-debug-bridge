/*
 * PSP Debug Bridge: PLUGINS.TXT taken back when the PSP did not boot with it.
 *
 * ARK reads PLUGINS.TXT once per boot and starts the plugins in the order of
 * their lines, one after another, before the XMB is loaded. `pspdb plugins`
 * leaves the old list as PLUGINS.TXT.pspdb-armed before it changes the list. Then:
 *   boot 1: our module_start renames .pspdb-armed to .pspdb-trying; once the
 *           XMB draws frames, .pspdb-trying is deleted: the new list is good.
 *   boot 2: .pspdb-trying is still there, so boot 1 never got to a working XMB:
 *           the old list goes back. ARK has already read the bad list, so the plugins
 *           after ours are kept from starting; they run again from the next boot on.
 * No restart here: a reset this early in the boot may cut the system's own writes to flash1.
 * Not covered: a plugin that hangs before ours in the list, pspdb itself off or
 * broken, a hang after the XMB was seen working, ARK's own list in its folder
 * or on ef0:. The state is the file's name, so each step is one rename; only putting the
 * list back takes two, and power lost right between them leaves no PLUGINS.TXT.
 * A game started before the XMB was judged proves nothing (START at power-on boots
 * without plugins): the check starts over with the next XMB. So does a PSP that its user
 * switches off or puts to sleep before the check is over, as long as the XMB was drawing
 * frames just then (.pspdb-trying is .pspdb-armed again): a black or still screen that is
 * switched off by hand draws none, and the list is taken back as before.
 */
#include <pspkernel.h>
#include <pspinit.h>
#include <psppower.h>
#include <systemctrl.h>
#include <string.h>

#include "rc_lib.h"
#include "kpriv.h"

#include "rc_model.h"

/* the list on the drive the plugin was started from: ef0: on a PSP Go that keeps it there */
#define LIST_NAME "ms0:/SEPLUGINS/PLUGINS.TXT"
static char LIST[sizeof(LIST_NAME)] = LIST_NAME;
static char ARMED[sizeof(LIST_NAME) + 16], TRYING[sizeof(LIST_NAME) + 16];
static char FAILED[sizeof(LIST_NAME) + 16];     /* the list that did not boot, for the PC to report */
static char NEWLIST[sizeof(LIST_NAME) + 16];

static void list_names(void)
{
    memcpy(LIST, rc_root(g_dir), 4);
    strcpy(ARMED, LIST);   strcat(ARMED, ".pspdb-armed");
    strcpy(TRYING, LIST);  strcat(TRYING, ".pspdb-trying");
    strcpy(FAILED, LIST);  strcat(FAILED, ".pspdb-failed");
    strcpy(NEWLIST, LIST); strcat(NEWLIST, ".pspdb-new");
}

#define NO_FILE ((int)0x80010002)
#define SETTLE_LOOKS 15                   /* seconds from the XMB's module until its frames count */
#define LOOK_MS 200                       /* short: the power switch is heard only between two looks */
#define GOING (PSP_POWER_CB_POWER_SWITCH | PSP_POWER_CB_SUSPENDING | PSP_POWER_CB_STANDBY)

static volatile int s_frames;            /* the last look: the XMB draws */
static int s_rearmed;                    /* the marker is .pspdb-armed again */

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
    if (bad) { sceIoRemove(dst); return -1; }     /* an empty old list is a list too */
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

/* a working XMB flips its buffers all the time (~60 per second) */
static int xmb_draws(void)
{
    int v[3] = { 0, 0, 0 };
    s_frames = rcFps(LOOK_MS, v) >= 0 && v[0] >= 10 * LOOK_MS / 1000;
    return v[0];
}

/* The power switch, before the check is over. Runs in the guard thread while it waits. */
static int power_cb(int unknown, int flags, void *common)
{
    (void)unknown; (void)common;
    if ((flags & GOING) && s_frames && !s_rearmed && !ms_taken()) {
        s_rearmed = sceIoRename(TRYING, ARMED) >= 0;
        log_msg("guard: switched off while the XMB was drawing, the list is checked at the next boot: %d", s_rearmed);
    }
    /* it only slept: this boot goes on being judged, and a hang after waking counts as before */
    if ((flags & PSP_POWER_CB_RESUME_COMPLETE) && s_rearmed && !ms_taken())
        s_rearmed = sceIoRename(ARMED, TRYING) < 0;
    return 0;
}

static int guard_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    int i, n = 0, slot = -1;
    /* scePowerRegisterCallback / Unregister: no automatic slot for a kernel caller, the first free kernel one */
    int (*reg)(int, SceUID) = (void *)sctrlHENFindFunction("scePower_Service", "scePower", 0x04B7766E);
    int (*unreg)(int) = (void *)sctrlHENFindFunction("scePower_Service", "scePower", 0xDFA8BAF8);
    SceUID cb = reg && unreg ? sceKernelCreateCallback("pspdb_guard", power_cb, NULL) : -1;
    while (!sceKernelFindModuleByName("vsh_module"))
        sceKernelDelayThread(200 * 1000);
    if (cb >= 0)
        for (i = 31; i >= 16 && slot < 0; i--)
            if (reg(i, cb) == 0)
                slot = i;
    for (i = 0; i < SETTLE_LOOKS * 1000 / (2 * LOOK_MS); i++) {
        xmb_draws();
        sceKernelDelayThreadCB(LOOK_MS * 1000);
    }
    for (i = 0; ; i++) {
        n = xmb_draws();
        if (s_frames && !ms_taken()) break;
        if (i == 0) log_msg("guard: no frames from the XMB yet (%d)", n);
        sceKernelDelayThreadCB(LOOK_MS * 1000);
    }
    /* until it is gone: the stick may be the PC's for a while ("USB Connection") */
    for (i = 0; ; i++) {
        while (ms_taken())
            sceKernelDelayThreadCB(1000 * 1000);
        /* after a sleep the marker has its other name */
        int r = sceIoRemove(s_rearmed ? ARMED : TRYING);
        if (i == 0 || r >= 0) log_msg("guard: the XMB works, the new PLUGINS.TXT stays: %X", r);
        if (r >= 0 || r == NO_FILE) break;
        sceKernelDelayThreadCB(1000 * 1000);
    }
    s_frames = 0;                           /* judged: the switch means nothing to us now */
    if (slot >= 0) unreg(slot);
    if (cb >= 0) sceKernelDeleteCallback(cb);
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
    list_names();
    if (sceKernelInitApitype() < 0x200) {
        if (exists(TRYING)) {
            sceIoRemove(ARMED);
            log_msg("guard: a program started before the XMB was checked, checked next time: %X", sceIoRename(TRYING, ARMED));
        }
        return;
    }
    if (exists(TRYING)) {
        /* sctrlHENSetPluginHandler of ARK, not in the SDK; 0 in an old ARK: then the bad list goes on */
        void *(*handler)(void *) = (void *)sctrlHENFindFunction("SystemControl", "SystemCtrlPrivate", 0x77E68D5F);
        if (handler) handler(no_plugins);
        r = put_back();
        log_msg("guard: the last boot did not reach a working XMB, old PLUGINS.TXT put back: %X, other plugins held: %X",
                r, (unsigned int)handler);
        if (r < 0) return;                          /* tried again on the next boot */
        sceIoRemove(ARMED);
        sceIoRemove(TRYING);
        return;
    }
    if (!exists(ARMED)) return;
    r = sceIoRename(ARMED, TRYING);
    log_msg("guard: first boot with a changed PLUGINS.TXT: %X", r);
    if (r < 0) return;
    SceUID th = sceKernelCreateThread("pspdb_guard", guard_thread, 0x50, 0x1000, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
}
