/*
 * PSP Debug Bridge - the USB link (kernel). Our own USB device (usb.c,
 * vendor-specific, RC_USB_PID) carries the same command stream as the TCP
 * connection; the commands are plugin/common/cmds.c, calling the kernel
 * functions directly: no network modules, nothing from the program's memory.
 *
 * Mass storage (XMB only, RC_CMD_USB): our driver stops, the Memory Stick is
 * unassigned (as the XMB's own USB mode does: the PC owns it, nothing on the
 * PSP writes to it, and it is mounted fresh afterwards) and the system's
 * storage driver starts. Back on the command over Wi-Fi or when the cable is
 * pulled. Never both at once.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspusb.h>
#include <pspusbstor.h>
#include <pspiofilemgr.h>
#include <pspmodulemgr.h>
#include <systemctrl.h>
#include <string.h>

#include "rc_protocol.h"
#include "rc_lib.h"
#include "kpriv.h"
#include "usb.h"

volatile int g_storage;

static volatile int s_registered;   /* usb_init() worked */
static volatile int s_started;      /* bus and our driver started */
static volatile int s_want;         /* RC_USBMODE_* asked for */
static volatile unsigned int s_switch_at;   /* sceKernelGetSystemTimeLow() */
static volatile int s_drop;         /* stop serving: a switch is due */
static int s_xmb;
static volatile int s_aside;        /* the XMB's own USB Connection has the port */

/* the storage driver is up and it is not our storage mode: the XMB's "USB Connection" */
static int xmb_storage(void)
{
    return !g_storage && sceUsbGetDrvState(PSP_USBSTOR_DRIVERNAME) >= 0;
}

/*
 * Two send buffers: one goes out over USB while the next is filled (a file
 * read from the Memory Stick, say). A full one holds TX_FILL bytes, never a
 * multiple of the packet size, so each transfer ends the PC's read itself.
 */
#define RX_SIZE 16384
#define TX_SIZE 16384
#define TX_FILL (TX_SIZE - 1)
static unsigned char s_rx[RX_SIZE] __attribute__((aligned(64)));
static unsigned char s_tx[2][TX_SIZE] __attribute__((aligned(64)));
static unsigned char s_last[64] __attribute__((aligned(64)));
static int s_rx_len, s_rx_pos, s_tx_len;
static int s_tx_cur;                /* the buffer being filled */
static int s_tx_busy[2];            /* queued in USB send slot 0 / 1 */

#define SEND_TIMEOUT_US (10 * 1000 * 1000)

int usb_link_attached(void)
{
    return s_started && !g_storage && usb_attached();
}

int usb_link_wait(int ms)
{
    for (; ms > 0 && !usb_link_attached(); ms -= 100)
        sceKernelDelayThread(100 * 1000);
    return usb_link_attached();
}

/* ------------------------------------------------------------------ */
/* the byte stream                                                     */
/* ------------------------------------------------------------------ */

/*
 * A transfer of a multiple of the packet size would not end the PC's read
 * (no zero-length packet is sent): its last byte goes in one of its own.
 */
static int send_raw(const unsigned char *p, int n)
{
    if (n % RC_USB_PACKET == 0) {
        if (n > 1 && usb_send(p, n - 1, SEND_TIMEOUT_US) < 0) return -1;
        s_last[0] = p[n - 1];
        return usb_send(s_last, 1, SEND_TIMEOUT_US) < 0 ? -1 : 0;
    }
    return usb_send(p, n, SEND_TIMEOUT_US) < 0 ? -1 : 0;
}

static int tx_wait(int slot)
{
    if (!s_tx_busy[slot]) return 0;
    s_tx_busy[slot] = 0;
    return usb_send_wait(slot, SEND_TIMEOUT_US) < 0 ? -1 : 0;
}

static int tx_drain(void)
{
    int a = tx_wait(0), b = tx_wait(1);
    return a < 0 || b < 0 ? -1 : 0;
}

/* queue what is buffered and switch to the other buffer once it is free */
static int tx_kick(void)
{
    int slot = s_tx_cur, n = s_tx_len;
    s_tx_len = 0;
    if (usb_reset_pending()) {          /* the PC started over: stop a long answer at once */
        tx_drain();
        return -1;
    }
    if (!n) return 0;
    if (n % RC_USB_PACKET == 0) {       /* a short last buffer can be: sent as two, in order */
        if (tx_drain() < 0) return -1;
        return send_raw(s_tx[slot], n);
    }
    if (usb_send_start(slot, s_tx[slot], n) < 0) {
        tx_drain();
        return -1;
    }
    s_tx_busy[slot] = 1;
    s_tx_cur = slot ^ 1;
    return tx_wait(s_tx_cur);
}

/* everything buffered is out */
static int tx_flush(void)
{
    int r = tx_kick();
    return tx_drain() < 0 ? -1 : r;
}

static int tx_send(const void *p, int n)
{
    const unsigned char *b = p;
    while (n > 0) {
        int k = TX_FILL - s_tx_len;
        if (k > n) k = n;
        memcpy(s_tx[s_tx_cur] + s_tx_len, b, k);
        s_tx_len += k;
        b += k;
        n -= k;
        if (s_tx_len == TX_FILL && tx_kick() < 0) return -1;
    }
    return 0;
}

/* next transfer from the PC into s_rx: 1, 0 = nothing within ms (ms < 0: no limit), -1 = gone / switch due */
static int rx_fill(int ms)
{
    if (tx_flush() < 0) return -1;
    for (;;) {
        if (usb_reset_pending()) return -1;         /* the PC starts over */
        if (s_drop || xmb_storage()) return -1;
        int r = usb_recv_or_wake(s_rx, RX_SIZE, 100 * 1000);
        if (r > 0) { s_rx_len = r; s_rx_pos = 0; return 1; }
        if (r == 0 || r == USB_WOKEN) continue;     /* zero-length transfer / reset request */
        if (r != USB_ERR_TIMEOUT) return -1;        /* detached, or the request failed */
        if (ms >= 0 && (ms -= 100) <= 0) return 0;
    }
}

static int tx_recv(void *p, int n, int ms)
{
    unsigned char *b = p;
    while (n > 0) {
        if (s_rx_pos >= s_rx_len && rx_fill(ms) <= 0) return -1;
        int k = s_rx_len - s_rx_pos;
        if (k > n) k = n;
        memcpy(b, s_rx + s_rx_pos, k);
        s_rx_pos += k;
        b += k;
        n -= k;
    }
    return 0;
}

static int tx_nap(int ms)
{
    for (; ms > 0; ms -= 50) {
        sceKernelDelayThread((ms < 50 ? ms : 50) * 1000);
        if (!usb_attached() || usb_reset_pending()) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* commands (plugin/common/cmds.c)                                     */
/* ------------------------------------------------------------------ */

#define cmd_log log_msg
#define cmd_fmt kformat
#define cmd_free_kb k_free_kb
#define cmd_mode k_mode
#define cmd_game k_game
#define cmd_ip k_net_ip
#define cmd_net k_net_name
static const char *cmd_link(void) { return "usb"; }

static int cmd_status_text(char *t, int max)
{
    int st = rcStatus();
    int n = kformat(t, max, "%s %s link=usb mode=%s game=%s ip=%s net=%s hooks=%d vsh=%d free=%uKB",
                    RC_PRODUCT, RC_VERSION, k_mode(), k_game(), k_net_ip(), k_net_name(), st & 0xFF,
                    (st & RC_STATUS_VSH) != 0, k_free_kb());
    return n > max - 1 ? max - 1 : n;
}

static int cmd_usb(int mode) { return rcUsbMode(mode); }

#define CMD_IO_CHUNK 16384
#define CMD_IO_STATIC                   /* one thread serves USB: the file buffer need not be on its stack */
#include "cmds.c"

static void serve(void)
{
    rc_req q;
    tx_drain();                     /* no send of the last round is left queued */
    s_rx_len = s_rx_pos = s_tx_len = 0;
    int reset = usb_reset_pending();
    if (reset) {
        /* a new session: everything before is dropped, a half-received transfer too;
         * the PC reads up to this ack, which carries its session number */
        usb_reset_clear(reset);
        usb_rx_drop();
        if (send_resp(RC_USB_RESET_ACK, reset & 0xFFFF) < 0 || tx_flush() < 0) {
            usb_reset_again(reset);     /* not out: answer it on the next round */
            return;
        }
    }
    for (;;) {
        if (s_rx_pos >= s_rx_len && rx_fill(-1) <= 0) break;
        if (tx_recv(&q, sizeof(q), 10000) < 0) break;
        if (q.magic != RC_REQ_MAGIC) {
            /* out of step (a PC tool killed halfway): drop what is buffered and say so */
            s_rx_len = s_rx_pos = 0;
            send_resp(-2, 0);
            if (tx_flush() < 0) break;
            continue;
        }
        if (cmd_dispatch(&q) < 0) break;
        if (tx_flush() < 0) break;
    }
    rcInput(0, 0, 0);
}

/* ------------------------------------------------------------------ */
/* mass storage                                                        */
/* ------------------------------------------------------------------ */

static const char *const s_stor_path[] = {
    "flash0:/kd/semawm.prx", "flash0:/kd/usbstor.prx", "flash0:/kd/usbstormgr.prx",
    "flash0:/kd/usbstorms.prx", "flash0:/kd/usbstorboot.prx",
};
#define STOR_N (sizeof(s_stor_path) / sizeof(s_stor_path[0]))
static SceUID s_stor_uid[STOR_N];   /* the ones we loaded (unloaded again on the way back) */
#define STOR_PID 0x1C8              /* the system's own USB storage ID */

static void stor_unload(void)
{
    int i;
    for (i = STOR_N - 1; i >= 0; i--) {
        if (s_stor_uid[i] <= 0) continue;
        int st = 0;
        sceKernelStopModule(s_stor_uid[i], 0, NULL, &st, NULL);
        sceKernelUnloadModule(s_stor_uid[i]);
        s_stor_uid[i] = 0;
    }
}

static int stor_set_capacity(void)
{
    /* sceUsbstorBootSetCapacity, looked up in the module we (or the XMB) loaded */
    int (*set)(u32) = (void *)sctrlHENFindFunction("sceUSB_Stor_Boot_Driver", "sceUsbstorBoot", 0xE58818A8);
    if (!set && s_stor_uid[STOR_N - 1] > 0) {
        SceKernelModuleInfo mi;
        memset(&mi, 0, sizeof(mi));
        mi.size = sizeof(mi);
        if (sceKernelQueryModuleInfo(s_stor_uid[STOR_N - 1], &mi) >= 0)
            set = (void *)sctrlHENFindFunction(mi.name, "sceUsbstorBoot", 0xE58818A8);
    }
    return set ? set(0x800000) : -1;
}

static int storage_on(void)
{
    int i, r;
    usb_link_down();
    for (i = 0; i < (int)STOR_N; i++) {
        SceUID m = sceKernelLoadModule(s_stor_path[i], 0, NULL);
        if (m >= 0) {
            int st = 0;
            r = sceKernelStartModule(m, 0, NULL, &st, NULL);
            if (r < 0) { sceKernelUnloadModule(m); log_msg("usb storage: start %s %X", s_stor_path[i], r); }
            else s_stor_uid[i] = m;
        } else if (m != (int)0x80020139) {          /* not "already loaded" */
            log_msg("usb storage: load %s %X", s_stor_path[i], m);
        }
    }
    g_storage = 1;                  /* our writes stop (log, battery, file commands) */
    sceKernelDelayThread(300 * 1000);
    r = sceIoUnassign("ms0:");
    if (r < 0) {
        g_storage = 0;
        log_msg("usb storage: Memory Stick busy (%X), staying on the debug link", r);
        stor_unload();
        usb_link_up();
        return r;
    }
    r = sceUsbStart(PSP_USBSTOR_DRIVERNAME, 0, NULL);
    int cap = stor_set_capacity();
    int act = r == 0 ? sceUsbActivate(STOR_PID) : r;
    if (act != 0) {
        sceUsbStop(PSP_USBSTOR_DRIVERNAME, 0, NULL);
        sceIoAssign("ms0:", "msstor0p1:", "fatms0:", IOASSIGN_RDWR, NULL, 0);
        g_storage = 0;
        log_msg("usb storage: start %X, capacity %X, activate %X: staying on the debug link", r, cap, act);
        stor_unload();
        usb_link_up();
        return act;
    }
    return 0;
}

static void storage_off(void)
{
    sceUsbDeactivate(STOR_PID);
    sceUsbStop(PSP_USBSTOR_DRIVERNAME, 0, NULL);
    int r = sceIoAssign("ms0:", "msstor0p1:", "fatms0:", IOASSIGN_RDWR, NULL, 0);
    stor_unload();
    g_storage = 0;
    log_msg("usb storage: off, Memory Stick back (%X), debug link %X", r, usb_link_up());
}

/* RC_CMD_USB: answers at once; the USB thread switches after ~0.5 s (the answer is out by then) */
int rcUsbMode(int mode)
{
    int k1 = pspSdkSetK1(0), ret = 0;
    if (mode != RC_USBMODE_LINK && mode != RC_USBMODE_STORAGE) ret = -1;
    else if (!s_started) ret = RC_USB_ERR_OFF;
    else if (s_aside) ret = RC_USB_ERR_XMB;
    else if (mode == RC_USBMODE_STORAGE && !s_xmb) ret = RC_USB_ERR_MODE;
    else if (mode == RC_USBMODE_STORAGE && !g_storage && !(sceUsbGetState() & PSP_USB_CABLE_CONNECTED))
        ret = RC_USB_ERR_CABLE;
    else {
        s_switch_at = sceKernelGetSystemTimeLow() + 500 * 1000;
        s_want = mode;
        s_drop = mode == RC_USBMODE_STORAGE;    /* "back" right after: nothing to drop */
    }
    pspSdkSetK1(k1);
    return ret;
}

/* ------------------------------------------------------------------ */
/* the thread                                                          */
/* ------------------------------------------------------------------ */

static int usb_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    int i, r = -1, on_line = 0;
    unsigned int react_at = 0;      /* 0: no activation redone yet */
    int react_last = 1;             /* result of the last one (1: none yet) */
    if (s_xmb) {
        /* the XMB starts its own USB handling first */
        for (i = 0; i < 600 && !sceKernelFindModuleByName("vsh_module"); i++)
            sceKernelDelayThread(100 * 1000);
        sceKernelDelayThread(2 * 1000 * 1000);
    } else {
        sceKernelDelayThread(1000 * 1000);
    }
    for (i = 0; i < 15; i++) {
        r = usb_start();
        if (r == 0) break;
        sceKernelDelayThread(2 * 1000 * 1000);
    }
    log_msg("usb: start %X (pid %X)", r, RC_USB_PID);
    if (r != 0) return sceKernelExitDeleteThread(0);
    s_started = 1;

    for (;;) {
        int now_mode = g_storage ? RC_USBMODE_STORAGE : RC_USBMODE_LINK;
        if (s_want != now_mode) {
            while ((int)(s_switch_at - sceKernelGetSystemTimeLow()) > 0)
                sceKernelDelayThread(50 * 1000);
            if (s_want == RC_USBMODE_STORAGE) {
                /* a command over Wi-Fi may still be using the Memory Stick: wait for it */
                if (rcLock(1) < 0) {
                    log_msg("usb storage: a command is still running, staying on the debug link");
                    s_want = RC_USBMODE_LINK;
                } else {
                    r = storage_on();
                    rcLock(0);
                    if (r == 0) log_msg("usb storage: on (Memory Stick is the PC's)");
                    else s_want = RC_USBMODE_LINK;
                }
            } else {
                storage_off();
            }
            s_drop = 0;
            on_line = 0;
            continue;
        }
        if (g_storage) {
            if (!(sceUsbGetState() & PSP_USB_CABLE_CONNECTED)) {
                s_want = RC_USBMODE_LINK;   /* cable out: back to the debug link */
                s_switch_at = sceKernelGetSystemTimeLow();
            }
            sceKernelDelayThread(500 * 1000);
            continue;
        }
        if (xmb_storage()) {
            /* the storage driver is up and not ours: the XMB's own "USB Connection";
             * our device would hold the port, so it steps aside until that ends */
            if (!s_aside) {
                log_msg("usb: the XMB's USB Connection is on, the debug link steps aside");
                usb_link_down();
                s_aside = 1;
                on_line = 0;
            }
            sceKernelDelayThread(500 * 1000);
            continue;
        }
        if (s_aside) {
            s_aside = 0;
            log_msg("usb: the XMB's USB Connection is off, debug link %X", usb_link_up());
        }
        {
            /* a lost activation (cable in, nothing activated) is redone */
            int st = sceUsbGetState();
            unsigned int now = sceKernelGetSystemTimeLow();
            if (st & PSP_USB_ACTIVATED)
                react_at = 0, react_last = 1;   /* a later loss is redone at once and logged */
            else if ((st & PSP_USB_CABLE_CONNECTED)
                && (!react_at || (int)(now - react_at) >= 0)) {
                int a = sceUsbActivate(RC_USB_PID);
                if (a != react_last) log_msg("usb: activate again %X", a);   /* not every 3 s */
                react_last = a;
                react_at = (now + 3 * 1000 * 1000) | 1;
            }
        }
        if (!usb_attached()) {
            if (on_line) { log_msg("usb: PC gone"); on_line = 0; }
            if (usb_wait_attach(500 * 1000) < 0) continue;
        }
        if (!on_line) { log_msg("usb: PC connected"); on_line = 1; }
        serve();                    /* returns on detach, a new session or a switch */
        if (!usb_reset_pending() && !s_drop)
            sceKernelDelayThread(20 * 1000);    /* a failing request must not spin this thread */
    }
    return 0;
}

int usb_link_register(void)
{
    s_xmb = sceKernelInitApitype() >= 0x200;
    s_want = RC_USBMODE_LINK;
    int r = usb_init();
    s_registered = r >= 0;
    return r;
}

void usb_link_start(void)
{
    if (!s_registered) return;
    SceUID th = sceKernelCreateThread("pspdb_usb", usb_thread, 0x30, 0x6000, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
}
