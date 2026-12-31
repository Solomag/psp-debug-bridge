/* PSP Debug Bridge kernel module: what main.c and usb_link.c share. */
#ifndef KPRIV_H
#define KPRIV_H

#include <stdarg.h>

extern char g_dir[];
extern volatile int g_storage;      /* pspdb usb storage is on */
int ms_taken(void);                 /* the Memory Stick is a USB drive, ours or the XMB's: nothing of ours writes to it */

void log_msg(const char *f, ...);
int kvformat(char *out, int max, const char *f, va_list ap);
int kformat(char *out, int max, const char *f, ...);

/* main.c: state for ping / info */
const char *k_mode(void);           /* xmb | game | homebrew */
const char *k_game(void);
unsigned int k_free_kb(void);       /* largest free block in the program's partition */
const char *k_net_ip(void);         /* the Wi-Fi module's address, "?" if none */
const char *k_net_name(void);       /* off | own | shared | no_memory */
int k_lock_init(void);
int k_clock(char *out, int max);     /* local time "YYYY-MM-DD HH:MM:SS" */

int caller_buf_ok(int k1, const void *p, unsigned int len);   /* a buffer a caller passed in */
struct SceCtrlData;
int ctrl_sample(struct SceCtrlData *pad);   /* the buttons as a game would read them */

/* meminfo.c */
void trace_boot(int kb);              /* module_start with trace=1: hooks and buffer before the game loads */

/* guard.c */
void guard_boot(void);              /* module_start: PLUGINS.TXT on trial, or taken back */

/* modlog.c */
void modlog_boot(void);             /* module_start: the journal of started modules begins */

/* output.c */
void output_init(int kb);           /* game/homebrew: capture the program's stdout/stderr into a ring */

/* watchdog.c */
void watchdog_start(int watchdog, int stay_awake, int disarm);

/* usb_link.c */
int usb_link_register(void);       /* module_start: register the driver */
void usb_link_start(void);          /* start the USB thread */
int usb_link_attached(void);        /* a PC has configured our device */
int usb_link_wait(int ms);          /* wait up to ms for a PC; 1 = attached */
int usb_link_state(void);           /* RC_USBST_*: who has the USB port */

#endif
