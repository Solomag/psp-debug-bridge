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
 *
 * PSPLink (psplink.c): while its USBHostFS module is loaded the port is
 * PSPLink's; our device is off and the stream goes through its channel.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspusb.h>
#include <pspusbstor.h>
#include <pspiofilemgr.h>
#include <pspmodulemgr.h>
#include <systemctrl.h>
#include <pspreg.h>
#include <string.h>

#include "rc_protocol.h"
#include "rc_lib.h"
#include "kpriv.h"
#include "usb.h"
#include "psplink.h"

volatile int g_storage;

static volatile int s_registered;   /* usb_init() worked */
static volatile int s_started;      /* bus and our driver started */
static volatile int s_want;         /* RC_USBMODE_* asked for */
static volatile unsigned int s_switch_at;   /* sceKernelGetSystemTimeLow() */
static volatile int s_drop;         /* stop serving: a switch is due */
static int s_xmb;
static volatile int s_aside;        /* 0, or RC_USBST_XMB_CONN / RC_USBST_SYSTEM: the system has the port */
static volatile int s_pl;           /* PSPLink has the port: the stream goes through its channel */
static int s_start_left;            /* our device: starts still to try after PSPLink let the port go */

/* the system's storage driver is there and it is not our storage mode */
static int xmb_storage(void)
{
    return !g_storage && sceUsbGetDrvState(PSP_USBSTOR_DRIVERNAME) >= 0;
}

/*
 * The XMB's "USB Connection" screen loads the storage modules and starts the
 * storage driver; with "Auto Connect" it opens on every cable plug and stays open
 * after the cable is out. s_kept: the port was taken back from that screen, ours
 * until it closes (its modules unloaded).
 */
static volatile int s_kept;

static int xmb_screen(void)
{
    return sceKernelFindModuleByName("sceUSB_Stor_Boot_Driver") != NULL;
}

static int xmb_conn(void)
{
    return !s_kept && xmb_storage();
}

/* ------------------------------------------------------------------ */
/* charging from USB                                                   */
/* ------------------------------------------------------------------ */

/*
 * The power service charges from USB only while asked to
 * (scePowerBatteryEnableUsbCharging); the XMB asks only for its own USB device
 * and only with its setting "USB Charge" on. With our device holding the port,
 * pspdb asks itself: usb_charge=1 (default) as the XMB setting says, 2 always,
 * 0 never. The power service drops it when the cable goes; it is asked again
 * every few seconds while a PC holds our device.
 */
static int s_charge_cfg = 1;
static volatile int s_charge;           /* we asked and the power service took it */
static volatile int s_xmb_charge = -1;  /* the XMB setting: 1, 0, < 0 unreadable */
static int (*s_chg_on)(int);
static int (*s_chg_off)(int);

static void *find_fn(const char *mod, const char *lib, u32 nid, u32 nid_old)
{
    void *f = (void *)sctrlHENFindFunction(mod, lib, nid);
    return f ? f : (void *)sctrlHENFindFunction(mod, lib, nid_old);
}

/* /CONFIG/SYSTEM/usb_charge, read through the registry's kernel library */
static int xmb_usb_charge(void)
{
    static int (*open_reg)(struct RegParam *, int, REGHANDLE *);
    static int (*open_cat)(REGHANDLE, const char *, int, REGHANDLE *);
    static int (*get_val)(REGHANDLE, const char *, void *, SceSize);
    static int (*close_cat)(REGHANDLE);
    static int (*close_reg)(REGHANDLE);
    if (!open_reg) {
        open_reg = find_fn("sceRegistry_Service", "sceReg_driver", 0xDBA46704, 0x92E41280);
        open_cat = find_fn("sceRegistry_Service", "sceReg_driver", 0x4F471457, 0x1D8A762E);
        get_val = find_fn("sceRegistry_Service", "sceReg_driver", 0x38415B9F, 0x30BE0259);
        close_cat = find_fn("sceRegistry_Service", "sceReg_driver", 0xFC742751, 0x0CAE832B);
        close_reg = find_fn("sceRegistry_Service", "sceReg_driver", 0x49D77D65, 0xFA8A5739);
    }
    if (!open_reg || !open_cat || !get_val || !close_cat || !close_reg) return -2;
    struct RegParam reg;
    REGHANDLE h, hd;
    int v = -1, r;
    memset(&reg, 0, sizeof(reg));
    reg.regtype = 1;
    strcpy(reg.name, SYSTEM_REGISTRY);
    reg.namelen = strlen(reg.name);
    reg.unk2 = reg.unk3 = 1;
    if ((r = open_reg(&reg, 2, &h)) < 0) return r;
    if ((r = open_cat(h, "/CONFIG/SYSTEM", 2, &hd)) >= 0) {
        r = get_val(hd, "usb_charge", &v, sizeof(v));
        close_cat(hd);
    }
    close_reg(h);
    return r < 0 ? r : v != 0;
}

/* called about every 0.5 s by the USB thread while our device is on the port */
static void charge_tick(void)
{
    static unsigned int next;
    static int last = 1;
    unsigned int now = sceKernelGetSystemTimeLow();
    if (!s_charge_cfg || !usb_attached()) {
        /* the host no longer powers our device (gone, suspended); with the port
         * given to the XMB's USB Connection, the XMB decides about charging */
        if (s_charge && s_chg_off && !s_aside) log_msg("usb charge: off %X", s_chg_off(0));
        if (s_charge) last = 1;
        s_charge = 0;
        next = 0;                           /* asked at once on the next attach */
        return;
    }
    if (next && (int)(now - next) < 0) return;
    next = (now + 5 * 1000 * 1000) | 1;
    if (!s_chg_on) {
        s_chg_on = find_fn("scePower_Service", "scePower_driver", 0x72D1B53A, 0x733F973B);
        s_chg_off = find_fn("scePower_Service", "scePower_driver", 0x7EAA4247, 0x90285886);
        if (!s_chg_on || !s_chg_off) { s_charge_cfg = 0; log_msg("usb charge: no power functions"); return; }
    }
    int x = xmb_usb_charge();
    if (x != s_xmb_charge) log_msg("usb charge: XMB setting %X", x);
    s_xmb_charge = x;
    int want = s_charge_cfg == 2 || (s_charge_cfg == 1 && x == 1);
    if (want) {
        /* the previous state (0 if it was off or cannot be on now), or an error */
        int r = s_chg_on(1);
        if (r != last && (r < 0 || last < 0 || !s_charge)) log_msg("usb charge: on %X", r);
        last = r;
        s_charge = r >= 0;
    } else if (s_charge) {
        log_msg("usb charge: off %X", s_chg_off(0));
        s_charge = 0;
        last = 1;
    }
}

/* what rcStatus() reports: RC_USBST_* */
int usb_link_state(void)
{
    if (s_pl) return RC_USBST_PSPLINK;
    if (!s_started) return RC_USBST_OFF;
    if (g_storage) return RC_USBST_STORAGE;
    if (s_aside) return s_aside;
    if (usb_attached()) return RC_USBST_PC;
    return (sceUsbGetState() & PSP_USB_CABLE_CONNECTED) ? RC_USBST_CABLE : RC_USBST_NO_CABLE;
}

int usb_link_charge(int *xmb_setting)
{
    *xmb_setting = xmb_usb_charge();
    return s_charge && usb_link_state() == RC_USBST_PC;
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
    if (s_pl) return pl_connected();
    return s_started && !g_storage && usb_attached();
}

/* the PC is (still) there: our device configured, or PSPLink's */
static int link_up(void)
{
    return s_pl ? pl_connected() : usb_attached();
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
    if (s_pl) return n ? pl_write(s_tx[slot], n) : 0;   /* PSPLink sends it whole, waiting */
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
    if (s_pl) {
        /* a request in parts, or file data, comes at once: no long wait there */
        if (ms < 0 || ms > 5000) ms = ms < 0 ? -1 : 5000;
        int i;
        for (i = 1;; i++) {
            if (s_drop || !pl_present()) return -1;
            if (i % 10 == 0 && pl_bind(RC_PSPLINK_CHANNEL) < 0) return -1;  /* PSPLink restarted its USB? */
            unsigned int t0 = sceKernelGetSystemTimeLow();
            int r = pl_read(s_rx, RX_SIZE, 100);
            if (r > 0) { s_rx_len = r; s_rx_pos = 0; return 1; }
            if (pl_channel() < 0) return -1;
            /*
             * -1 is both "nothing in 100 ms" and "PSPLink's USB driver stopped" (its
             * event flag is deleted: the PC left, or the program exits). Back at once:
             * stopped. Looping on that kept this thread busy and froze PSPLink's exit;
             * psplink_round waits for the link with pauses. (0: an empty wake, nothing yet)
             */
            if (r < 0 && sceKernelGetSystemTimeLow() - t0 < 50 * 1000) {
                sceKernelDelayThread(100 * 1000);
                return -1;
            }
            if (ms >= 0 && (ms -= 100) <= 0) return 0;
        }
    }
    for (;;) {
        if (usb_reset_pending()) return -1;         /* the PC starts over */
        if (s_drop || xmb_conn()) return -1;
        if (pl_present()) return -1;                /* PSPLink came after us: the port is its */
        charge_tick();                              /* a PC may hold the device for hours */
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
        if (!link_up() || (!s_pl && usb_reset_pending())) return 1;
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
static const char *cmd_link(void) { return s_pl ? "psplink" : "usb"; }

static int cmd_status_text(char *t, int max)
{
    int st = rcStatus();
    int n = kformat(t, max, "%s %s link=%s mode=%s game=%s ip=%s net=%s hooks=%d vsh=%d free=%uKB usb=%s",
                    RC_PRODUCT, RC_VERSION, cmd_link(), k_mode(), k_game(), k_net_ip(), k_net_name(), st & 0xFF,
                    (st & RC_STATUS_VSH) != 0, k_free_kb(), rc_usb_state_name(st >> RC_STATUS_USB_SHIFT & 15));
    return n > max - 1 ? max - 1 : n;
}

static int cmd_usb(int mode) { return rcUsbMode(mode); }

#define CMD_IO_CHUNK 16384
#define CMD_IO_STATIC                   /* one thread serves USB: the file buffer need not be on its stack */
#define CMD_TX_FLUSH() tx_flush()
#include "cmds.c"

static void serve(void)
{
    rc_req q;
    tx_drain();                     /* no send of the last round is left queued */
    s_rx_len = s_rx_pos = s_tx_len = 0;
    int reset = s_pl ? 0 : usb_reset_pending();    /* PSPLink: the PC sends RC_CMD_SYNC */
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
            if (s_pl) pl_flush();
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
#define XMB_USB_PID 0x1C8           /* the XMB's "USB Connection" device */
#define XMB_USB_PID_CHARGE 0x2D2    /* the same with "USB Charge" on */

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
    else if (s_pl) ret = RC_USB_ERR_PSPLINK;
    else if (!s_started) ret = RC_USB_ERR_OFF;
    else if (s_aside || xmb_conn()) ret = RC_USB_ERR_XMB;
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

/*
 * PSPLink loaded: our device leaves the port (PSPLink's own USB start may have
 * failed while ours held it: psplink.c starts PSPLink's device then) and the
 * commands go through its channel. Back to our device when it unloads.
 * 1: handled (PSPLink there or just gone), 0: not there.
 */
static int psplink_round(int *on_line)
{
    if (!s_pl) {
        if (!pl_present() || g_storage) return 0;
        log_msg("psplink: PSPLink is loaded, our USB device %s", s_started ? "steps aside" : "stays off");
        if (s_started) usb_link_down();
        s_aside = 0;
        *on_line = 0;
        s_pl = 1;
    }
    if (!pl_present()) {
        s_pl = 0;
        *on_line = 0;
        int u = s_started ? usb_link_up() : usb_start();
        log_msg("psplink: PSPLink is gone, our USB device %X", u);
        if (u == 0) s_started = 1;
        else if (!s_started) s_start_left = 15;     /* retried by the thread loop */
        return 1;
    }
    if (pl_bind(RC_PSPLINK_CHANNEL) < 0) {
        sceKernelDelayThread(1000 * 1000);
        return 1;
    }
    if (!pl_connected()) {
        if (*on_line) { log_msg("psplink: PC gone"); *on_line = 0; }
        sceKernelDelayThread(200 * 1000);
        return 1;
    }
    if (!*on_line) { log_msg("psplink: PC connected (channel %d)", pl_channel()); *on_line = 1; }
    serve();                        /* returns when PSPLink's link or our channel goes */
    sceKernelDelayThread(20 * 1000);
    return 1;
}

static int usb_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    int i, r = -1, on_line = 0;
    unsigned int react_at = 0;      /* 0: no activation redone yet */
    int react_last = 1;             /* result of the last one (1: none yet) */
    unsigned int conn_at = 0;       /* aside: the XMB's device last in use or waiting for a plug */
    unsigned int retry_at = 0;      /* aside, a take-back failed: next try */
    int cable_was = 0;              /* aside: the cable was in */
    unsigned int off_since = 0;     /* cable in and nothing activated since (0: not) */
    if (s_xmb) {
        /* the XMB starts its own USB handling first */
        for (i = 0; i < 600 && !sceKernelFindModuleByName("vsh_module"); i++)
            sceKernelDelayThread(100 * 1000);
        sceKernelDelayThread(2 * 1000 * 1000);
    } else {
        sceKernelDelayThread(1000 * 1000);
        /* PSPLink's loader is up: its USB module comes in a moment, leave the port to it */
        for (i = 0; i < 50 && !pl_present()
                    && (sceKernelFindModuleByName("PSPLINKLOADER") || sceKernelFindModuleByName("PSPLINK")); i++)
            sceKernelDelayThread(100 * 1000);
    }
    for (i = 0; i < 15 && !pl_present(); i++) {
        r = usb_start();
        if (r == 0) break;
        sceKernelDelayThread(2 * 1000 * 1000);
    }
    if (!pl_present()) log_msg("usb: start %X (pid %X)", r, RC_USB_PID);
    if (r == 0) s_started = 1;

    for (;;) {
        if (psplink_round(&on_line)) continue;
        if (!s_started) {
            /* PSPLink let the port go and our device did not start at once: a few more
             * tries, every 2 s (else, as before, none: something else has the port) */
            if (s_start_left > 0) {
                s_start_left--;
                r = usb_start();
                if (r == 0) s_started = 1;
                if (r == 0 || !s_start_left) log_msg("usb: start %X (pid %X)", r, RC_USB_PID);
            }
            if (!s_started) sceKernelDelayThread(2 * 1000 * 1000);
            continue;
        }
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
            charge_tick();                  /* our device is off the port: charging off */
            if (!(sceUsbGetState() & PSP_USB_CABLE_CONNECTED)) {
                s_want = RC_USBMODE_LINK;   /* cable out: back to the debug link */
                s_switch_at = sceKernelGetSystemTimeLow();
            }
            sceKernelDelayThread(500 * 1000);
            continue;
        }
        if (s_kept && !xmb_screen()) s_kept = 0;    /* the XMB's screen closed */
        if (s_kept) {
            /* the screen still open, its storage driver stopped by us: the port is ours */
        } else if (!xmb_storage()) {
            if (s_aside) {
                s_aside = 0;
                log_msg("usb: the XMB's USB Connection is off, debug link %X", usb_link_up());
            }
        } else {
            /*
             * The XMB's "USB Connection": our device would hold the port, so it
             * steps aside. Taken back when the cable comes out (the screen stays
             * open: the next plug is ours) or when the PC has not taken the XMB's
             * device in 15 s; ours then until the XMB leaves that screen.
             */
            int st = sceUsbGetState();
            int cable = !!(st & PSP_USB_CABLE_CONNECTED);
            unsigned int now = sceKernelGetSystemTimeLow();
            if (!s_aside) {
                log_msg("usb: the XMB's USB Connection is on, the debug link steps aside");
                usb_link_down();
                s_aside = RC_USBST_XMB_CONN;
                on_line = 0;
                conn_at = now;
                cable_was = cable;
            }
            if (!cable || (st & PSP_USB_CONNECTION_ESTABLISHED))
                conn_at = now;              /* not plugged, or the PC has the XMB's device */
            if (s_aside == RC_USBST_SYSTEM && (st & PSP_USB_CONNECTION_ESTABLISHED))
                retry_at = now + 30 * 1000 * 1000;  /* 30 s after the PC lets go (no 32-bit wrap) */
            /* only the XMB's own screen (a homebrew's USB mode is left alone) */
            const char *why = !s_xmb || !xmb_screen() ? NULL
                              : s_aside == RC_USBST_SYSTEM
                                ? ((int)(now - retry_at) >= 0 && !(st & PSP_USB_CONNECTION_ESTABLISHED) ? "again" : NULL)
                              : cable_was && !cable ? "cable out"
                              : (int)(now - conn_at) >= 15 * 1000 * 1000 ? "the PC has not taken it" : NULL;
            cable_was = cable;
            if (why) {
                conn_at = now;
                int d = sceUsbDeactivate(XMB_USB_PID);
                if (d != 0) d = sceUsbDeactivate(XMB_USB_PID_CHARGE);
                int t = sceUsbStop(PSP_USBSTOR_DRIVERNAME, 0, NULL);
                int u = usb_link_up();
                if (s_aside == RC_USBST_XMB_CONN || u == 0)
                    log_msg("usb: taking the port back from the XMB's USB Connection (%s): "
                            "deactivate %X, stop %X, debug link %X", why, d, t, u);
                if (u == 0) {
                    s_kept = 1;
                    s_aside = 0;
                } else {
                    s_aside = RC_USBST_SYSTEM;  /* tried again every 30 s */
                    retry_at = now + 30 * 1000 * 1000;
                }
            }
            if (s_aside) {
                charge_tick();
                sceKernelDelayThread(200 * 1000);
                continue;
            }
        }
        charge_tick();
        {
            /* a lost activation (cable in, nothing activated) is redone; with the
             * system's storage driver there, only after 2 s: the XMB switches its
             * own device on right after ours is off */
            int st = sceUsbGetState();
            unsigned int now = sceKernelGetSystemTimeLow();
            if ((st & PSP_USB_ACTIVATED) || !(st & PSP_USB_CABLE_CONNECTED)) {
                react_at = 0;               /* redone at once on the next loss or plug */
                if (st & PSP_USB_ACTIVATED) react_last = 1;   /* a later loss is logged */
                off_since = 0;
            } else {
                if (!off_since) off_since = now | 1;
                if ((!xmb_storage() || (int)(now - off_since) >= 2 * 1000 * 1000)
                    && (!react_at || (int)(now - react_at) >= 0)) {
                    int a = sceUsbActivate(RC_USB_PID);
                    if (a != react_last) log_msg("usb: activate again %X", a);   /* not every 3 s */
                    react_last = a;
                    react_at = (now + 3 * 1000 * 1000) | 1;
                    off_since = now | 1;    /* counted again from here: no 32-bit wrap */
                }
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

int usb_link_register(int charge)
{
    s_xmb = sceKernelInitApitype() >= 0x200;
    s_want = RC_USBMODE_LINK;
    s_charge_cfg = charge;
    usb_set_max_power(charge ? 500 : 0);    /* the host lets us draw what charging needs */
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
