/*
 * PSP Debug Bridge: functions of the kernel module (pspdb.prx). The Wi-Fi
 * module calls them as syscalls (library PspdbLib), the kernel's own USB link
 * directly.
 */
#ifndef RC_LIB_H
#define RC_LIB_H

int rcReadRows(int y, int n, void *dst);
int rcInput(unsigned int buttons, unsigned int ms, unsigned int analog);
int rcMacro(int op, unsigned int arg, void *buf, int size);   /* RC_MACRO_* */
int rcPowerTick(void);
int rcHome(void);
int rcExitGame(void);
int rcStatus(void);            /* hooks | RC_STATUS_* */
int rcShotBegin(int flags, unsigned int have, unsigned int next);   /* RC_SHOT_* */
int rcShotRead(void *dst, int max);
int rcShotEnd(void);
int rcRun(const char *path, int kind);
int rcReboot(int mode);
int rcInfo(int *out, int n);
int rcScreen(int on);
int rcBright(int value, int raw);   /* set the LCD brightness: raw 0 = level 0..3, raw 1 = value 0..100; returns the value applied */
int rcPanel(int on);   /* power the LCD panel (matrix) on/off, links stay up; returns the new state (1/0) */
int rcPsItem(int kind, int idx, char *out, int max);
int rcLoad(const char *path, int op);
int rcFps(int ms, int *out);
int rcHookNet(int which, void *hook, unsigned int *tramp);
int rcNetMod(int which);       /* modid of inet (0) or sceNet (1), 0 if not loaded */
unsigned int rcNetFn(int which);   /* user address of a sceNet_lib fn for the net module to call: 0 = sceNetConfig80211SetPowerSave, 1 = GetPowerSave; 0 if the net stack is down / not found */
int rcNetLoad(void);
int rcNetUnload(void);       /* XMB: unload the network modules we loaded */
int rcXmbNet(void *const *hooks, unsigned int *tramps);   /* XMB: see kernel main.c */
int rcLock(int on);            /* 1: take the command lock (< 0 = busy), 0: give it back */
int rcUsbMode(int mode);       /* RC_USBMODE_*: replies at once, switches after ~0.5 s */
int rcSetNet(const char *ip, int shared);   /* the Wi-Fi state, for ping / info over USB */
int rcMemItem(int idx, char *out, int max);  /* MEM line idx (0 takes the snapshot); 0 = no more */
int rcPeek(unsigned int addr, void *dst, int n);   /* bytes copied (dst NULL: only checks the range), < 0 = not readable */
int rcPoke(unsigned int addr, unsigned int value, int width);  /* write user memory; 0, -2 = not there, -3 = width */
int rcFreeze(int op, unsigned int addr, unsigned int value, int width, void *dst, int max);  /* RC_FREEZE_* */
int rcProf(int op, unsigned int a, unsigned int b, void *dst, int max);  /* RC_PROF_*: see rc_protocol.h */
int rcModLog(int idx, char *out, int max);   /* MODLOG line idx (0: the header, takes the snapshot); 0 = no more */
int rcTrace(int op, int arg, void *dst, int max);  /* RC_TRACE_*: see rc_protocol.h */

/* the program's captured stdout/stderr (output.c) */
#define RC_OUTPUT_MAX  (16 * 1024)   /* the largest ring; the frozen snapshot is this big */
#define RC_OUTPUT_GRAB 0xFFFFFFFFu   /* from == this: freeze the ring, return the window length */
typedef struct { unsigned int total; unsigned int first; int active; } rc_out_stat;
int rcOutput(unsigned int from, char *out, int max, rc_out_stat *st);
/* from == RC_OUTPUT_GRAB: freeze the live ring into an internal snapshot, fill *st (total
 * bytes ever written, first = oldest byte kept, active), return the snapshot length
 * (total - first). from < that length: copy up to max bytes from the snapshot at offset
 * `from`, return the count. The snapshot holds still between pieces, so one OUTPUT reply
 * is always one consistent window; only cmd_output calls this, one command at a time. */

#endif
