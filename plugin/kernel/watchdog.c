/*
 * pspdb.ini watchdog=1 (off by default): a PSP that hangs turns itself off
 * and back on with nobody at its buttons. Tried on a PSP-3000, 6.61 ARK.
 *
 *  - The syscon's Tachyon watchdog is armed. A running system keeps it quiet;
 *    a CPU stuck with interrupts off does not, and the PSP is switched off.
 *  - The RTC alarm, kept a few minutes ahead, switches it on again.
 *  - A canary thread: if it gets no CPU for two minutes (a loop that starves
 *    the network), hang on purpose and let the watchdog have it. (Exit to the
 *    XMB does not work then: it needs the threads the loop starves.)
 *  - Sleep and power off by the user take the alarm and the watchdog back.
 *
 * stay_awake=1: no automatic sleep (a sleeping PSP is off the network).
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <psppower.h>
#include <systemctrl.h>
#include "kpriv.h"

#define TICK_S        30
#define ALARM_S       300   /* longer than the watchdog takes to fire */
#define WDT_COUNT     127   /* the most the syscon takes */
#define STALE_HANG    4     /* ticks without the canary: hang */
#define WATCH_PRIO    8     /* above any program's thread: none may starve the watch */
#define SWITCH_FLAGS  (PSP_POWER_CB_POWER_SWITCH | PSP_POWER_CB_SUSPENDING | PSP_POWER_CB_STANDBY)

static int s_watchdog, s_stay_awake, s_disarm;
static volatile unsigned int s_canary;
/* hands off while the user puts it to sleep or switches it off: ticks left,
 * -1 = until the resume */
static volatile int s_leaving;

static int (*s_wdt)(int);
static int (*s_get_tick)(u64 *);
static int (*s_set_alarm)(u64 *);

static int set_alarm(int seconds)   /* 0 = none */
{
    u64 at = 0;
    if (seconds) {
        s_get_tick(&at);
        at += seconds * 1000000ULL;
    }
    return s_set_alarm(&at);
}

static int power_cb(int unknown, int flags, void *common)
{
    (void)unknown; (void)common;
    int resumed = flags & PSP_POWER_CB_RESUME_COMPLETE;
    if (flags & (PSP_POWER_CB_SUSPENDING | PSP_POWER_CB_STANDBY)) {
        /* a suspend may stall for longer than any count of ticks */
        s_leaving = resumed ? 0 : -1;
        set_alarm(0);
        s_wdt(0);
    } else if (resumed)
        s_leaving = 0;
    else if ((flags & PSP_POWER_CB_POWER_SWITCH) && s_leaving >= 0) {
        s_leaving = 2;
        set_alarm(0);
        s_wdt(0);
    }
    return 0;
}

static int canary_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    for (;;) {
        sceKernelDelayThread(1000 * 1000);
        s_canary++;
    }
    return 0;
}

static int start_thread(const char *name, SceKernelThreadEntry entry, int priority)
{
    SceUID th = sceKernelCreateThread(name, entry, priority, 0x1000, 0, NULL);
    if (th >= 0)
        sceKernelStartThread(th, 0, NULL);
    return th;
}

/* in its own thread: a starved thread may hold the card's lock, and the
 * watch thread must not wait for it */
static int note_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    log_msg("watchdog: no CPU for %d s, turning off and on", STALE_HANG * TICK_S);
    return 0;
}

/* what the watchdog needs, or 0 */
static int find_functions(void)
{
    s_wdt = (void *)sctrlHENFindFunction("sceSYSCON_Driver", "sceSyscon_driver", 0x2EE82492);
    s_get_tick = (void *)sctrlHENFindFunction("sceRTC_Service", "sceRtc", 0x3F7AD767);
    s_set_alarm = (void *)sctrlHENFindFunction("sceRTC_Service", "sceRtc", 0x7D1FBED3);
    return s_wdt && s_get_tick && s_set_alarm;
}

/* 0 = the alarm is set and the watchdog armed */
static int arm(void)
{
    int a = set_alarm(ALARM_S);
    int w = s_wdt(WDT_COUNT);
    return a ? a : w;
}

static int watch_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    unsigned int seen = 0;
    int stale = 0, armed = -1;

    if (s_watchdog) {
        int (*reg)(int, SceUID) = (void *)sctrlHENFindFunction("scePower_Service", "scePower", 0x04B7766E);
        SceUID cb = sceKernelCreateCallback("pspdb_power", power_cb, NULL);
        /* without the callback a PSP switched off would come back on: no watchdog then */
        int found = find_functions(), slot = -1;
        /* no automatic slot for a kernel caller: the first free kernel one */
        if (found && reg && cb >= 0)
            for (int i = 31; i >= 16 && slot < 0; i--)
                if (reg(i, cb) == 0)
                    slot = i;
        if (!found || slot < 0 || start_thread("pspdb_canary", canary_thread, 0x30) < 0) {
            log_msg("watchdog: not available (wdt %X rtc %X %X, power %X cb %X slot %X)",
                    (u32)s_wdt, (u32)s_get_tick, (u32)s_set_alarm, (u32)reg, cb, slot);
            s_watchdog = 0;
        }
    }
    /* the instance before this one (the XMB) left both set, and nobody here keeps them quiet */
    if (s_disarm && find_functions()) {
        int a = set_alarm(0);
        log_msg("watchdog: taken back for this program: alarm %X, watchdog %X", a, s_wdt(0));
    }
    /* at once: a program may hang while it starts */
    if (s_watchdog) {
        armed = arm();
        log_msg("watchdog on: %X", armed);
    }
    for (;;) {
        sceKernelDelayThreadCB(TICK_S * 1000 * 1000);
        if (s_stay_awake)
            scePowerTick(PSP_POWER_TICK_SUSPEND);
        if (!s_watchdog)
            continue;
        if (s_leaving) {
            if (s_leaving > 0)
                s_leaving--;
            stale = 0;
            continue;
        }
        armed = arm();
        stale = s_canary == seen ? stale + 1 : 0;
        seen = s_canary;
        /* without the watchdog and the alarm a hang on purpose would be for good */
        if (stale >= STALE_HANG && !armed) {
            start_thread("pspdb_note", note_thread, WATCH_PRIO + 1);
            sceKernelDelayThread(2000 * 1000);
            if (arm())
                continue;
            pspSdkDisableInterrupts();
            for (;;)
                ;
        }
    }
    return 0;
}

/* disarm: the watchdog is set in pspdb.ini but must not run in this program */
void watchdog_start(int watchdog, int stay_awake, int disarm)
{
    s_watchdog = watchdog;
    s_stay_awake = stay_awake;
    s_disarm = disarm && !watchdog;
    if (watchdog || stay_awake || s_disarm)
        start_thread("pspdb_watch", watch_thread, WATCH_PRIO);
}
