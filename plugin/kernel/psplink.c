/*
 * PSP Debug Bridge - sharing PSPLink's USB connection.
 *
 * When PSPLink is loaded (its USB host file system module "USBHostFS", USB
 * ID 054C:01C9) the port is PSPLink's: pspdb does not start its own device
 * and carries its command stream in one of PSPLink's asynchronous channels
 * instead. On the PC, usbhostfs_pc serves channel N as TCP port 10000 + N.
 *
 * The functions are looked up while running (PSPLink may be absent, or load
 * after us). The channel API (psplinkusb, usbhostfs/usbasync.h, BSD):
 *   PC -> PSP: transfers of up to 512 bytes go into a 4 KB ring per channel;
 *              what does not fit is dropped, so the PC never has more than
 *              that unread (requests are small; file data is acknowledged).
 *   PSP -> PC: usbWriteBulkData, up to 1 MB per call, 64-byte aligned buffer.
 */
#include <pspkernel.h>
#include <pspusb.h>
#include <psploadcore.h>
#include <systemctrl.h>
#include <string.h>

#include "kpriv.h"
#include "psplink.h"

#define HOSTFS_MODULE   "USBHostFS"
#define HOSTFS_LIB      "USBHostFS_driver"
#define HOSTFS_DRIVER   "USBHostFSDriver"
#define HOSTFS_PID      0x1C9
#define ASYNC_ANY       ((unsigned int)-1)
#define ASYNC_BUFFER    4096

/* struct AsyncEndpoint of usbasync.h: PSPLink fills it from its USB thread */
static struct {
    unsigned char buffer[ASYNC_BUFFER];
    int read_pos;
    int write_pos;
    int size;
} s_endp;

static int (*f_register)(unsigned int chan, void *endp);
static int (*f_read)(unsigned int chan, unsigned char *data, int len, int timeout);
static void (*f_flush)(unsigned int chan);
static int (*f_bulk)(int chan, const void *data, int len);

static SceUID s_mod = -1;           /* the USBHostFS module the functions belong to */
static volatile int s_chan = -1;    /* our channel, < 0: none */

/* the USBHostFS module, or NULL */
static SceModule *hostfs_module(void)
{
    return sceKernelFindModuleByName(HOSTFS_MODULE);
}

int pl_present(void)
{
    return hostfs_module() != NULL;
}

int pl_channel(void)
{
    return s_chan;
}

int pl_connected(void)
{
    return s_chan >= 0 && (sceUsbGetState() & PSP_USB_CONNECTION_ESTABLISHED) != 0;
}

/*
 * PSPLink starts its USB driver itself; if that failed (our device still had
 * the port then), it is started here. The bus, the driver and the ID only:
 * PSPLink's USB thread does the rest when the PC's usbhostfs_pc answers.
 */
static void pl_usb_on(void)
{
    int i;
    for (i = 0; i < 20; i++) {       /* PSPLink's own start, up to 2 s (ours is off by now) */
        if (sceUsbGetState() & PSP_USB_ACTIVATED) return;
        sceKernelDelayThread(100 * 1000);
    }
    int b = sceUsbStart(PSP_USBBUS_DRIVERNAME, 0, NULL);
    int d = sceUsbStart(HOSTFS_DRIVER, 0, NULL);
    int a = sceUsbActivate(HOSTFS_PID);
    log_msg("psplink: its USB device started here: bus %X, driver %X, activate %X", b, d, a);
}

int pl_bind(int pref_chan)
{
    SceModule *m = hostfs_module();
    if (!m) { s_mod = -1; s_chan = -1; return -1; }
    if (m->modid != s_mod) {
        /* a module (re)loaded: its functions and our channel are new */
        s_chan = -1;
        f_register = (void *)sctrlHENFindFunction(HOSTFS_MODULE, HOSTFS_LIB, 0x75246D41);
        f_read = (void *)sctrlHENFindFunction(HOSTFS_MODULE, HOSTFS_LIB, 0xE4C00162);
        f_flush = (void *)sctrlHENFindFunction(HOSTFS_MODULE, HOSTFS_LIB, 0x89D91015);
        f_bulk = (void *)sctrlHENFindFunction(HOSTFS_MODULE, HOSTFS_LIB, 0x4ABA9C2B);
        if (!f_register || !f_read || !f_flush || !f_bulk) {
            log_msg("psplink: USBHostFS has no channel functions (%X %X %X %X)",
                    (u32)f_register, (u32)f_read, (u32)f_flush, (u32)f_bulk);
            return -2;
        }
        s_mod = m->modid;
        pl_usb_on();
    }
    if (!f_register) return -2;
    /*
     * PSPLink forgets every channel when its USB driver restarts. Registering
     * again fails while ours is still there; when it works, ours was gone.
     */
    int want = s_chan >= 0 ? s_chan : pref_chan;
    int r = f_register(want, &s_endp);
    if (r < 0 && s_chan < 0) r = f_register(ASYNC_ANY, &s_endp);   /* that one is taken: any free */
    if (r >= 0) {
        if (s_chan < 0) log_msg("psplink: pspdb on channel %d (PC: TCP port %d)", r, 10000 + r);
        else log_msg("psplink: channel %d registered again", r);
        s_chan = r;
    } else if (s_chan < 0) {
        log_msg("psplink: no free channel (%X)", r);
        return -3;
    }
    return s_chan;
}

int pl_read(void *buf, int max, int ms)
{
    if (s_chan < 0) return -1;
    if (max > ASYNC_BUFFER) max = ASYNC_BUFFER;
    return f_read(s_chan, buf, max, ms * 1000);
}

void pl_flush(void)
{
    if (s_chan >= 0) f_flush(s_chan);
}

/*
 * PSPLink's usbWriteBulkData waits for the PC with no timeout, and on Windows a
 * stopped usbhostfs_pc never reaches the PSP: the write would hang our thread
 * (and the command lock) until the cable is pulled. So a writer thread does it
 * and we wait a bounded time; a write that never ends keeps only that thread,
 * and further writes fail at once until it returns.
 */
#define WRITE_WAIT_US   (10 * 1000 * 1000)

static SceUID s_wr_go = -1, s_wr_done = -1;
static const void *volatile s_wr_buf;
static volatile int s_wr_len, s_wr_ret;
static volatile int s_wr_busy;          /* a write is under way (or stuck) */

static int writer_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    for (;;) {
        if (sceKernelWaitSema(s_wr_go, 1, NULL) < 0) break;
        s_wr_ret = f_bulk(s_chan, s_wr_buf, s_wr_len);
        s_wr_busy = 0;
        sceKernelSignalSema(s_wr_done, 1);
    }
    return sceKernelExitDeleteThread(0);
}

static int writer_start(void)
{
    if (s_wr_go >= 0) return 0;
    s_wr_go = sceKernelCreateSema("pspdb_pl_go", 0, 0, 1, NULL);
    s_wr_done = sceKernelCreateSema("pspdb_pl_done", 0, 0, 1, NULL);
    SceUID th = sceKernelCreateThread("pspdb_pl_write", writer_thread, 0x30, 0x2000, 0, NULL);
    if (s_wr_go < 0 || s_wr_done < 0 || th < 0 || sceKernelStartThread(th, 0, NULL) < 0) {
        log_msg("psplink: writer thread %X %X %X", s_wr_go, s_wr_done, th);
        return -1;
    }
    return 0;
}

int pl_write(const void *buf, int n)
{
    if (s_chan < 0 || s_wr_busy || writer_start() < 0) return -1;
    while (sceKernelPollSema(s_wr_done, 1) >= 0) {}     /* a late signal of a write given up on */
    s_wr_buf = buf;
    s_wr_len = n;
    s_wr_busy = 1;
    sceKernelSignalSema(s_wr_go, 1);
    SceUInt t = WRITE_WAIT_US;
    if (sceKernelWaitSema(s_wr_done, 1, &t) < 0) {
        /* what a cable replug does: the device off (the stuck transfer ends) and on
         * again, so the PC side (a new usbhostfs_pc) can connect */
        int d = pl_release();
        sceKernelDelayThread(500 * 1000);
        int a = sceUsbActivate(HOSTFS_PID);
        log_msg("psplink: the PC did not take our data (%d bytes): PSPLink's device off %X and on %X, writer %s",
                n, d, a, s_wr_busy ? "still stuck" : "free");
        return -1;
    }
    return s_wr_ret == n ? 0 : -1;
}

int pl_release(void)
{
    if (!s_wr_busy) return 0;
    int d = sceUsbDeactivate(HOSTFS_PID);
    int i;
    for (i = 0; i < 20 && s_wr_busy; i++)
        sceKernelDelayThread(50 * 1000);
    return d;
}
