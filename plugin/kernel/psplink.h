/* PSP Debug Bridge - sharing PSPLink's USB connection (psplink.c). One thread only. */
#ifndef PSPDB_PSPLINK_H
#define PSPDB_PSPLINK_H

#define PL_CHANNEL 7            /* preferred channel (PSPLink's own are 0..3, RemoteJoy uses 4) */

int pl_present(void);           /* PSPLink's USBHostFS module is loaded */
/* looks up PSPLink's functions (again after it reloaded), starts its USB device
 * if PSPLink could not, and registers our channel (again if PSPLink dropped it);
 * the channel, or < 0 */
int pl_bind(int pref_chan);
int pl_channel(void);           /* < 0: none */
int pl_connected(void);         /* the PC holds PSPLink's device */
/* up to max bytes (<= 4096) from the PC, waiting up to ms: count, or < 0 (timeout or no channel) */
int pl_read(void *buf, int max, int ms);
void pl_flush(void);            /* drop what the PC sent and we have not read */
/* to the PC, buf 64-byte aligned, n <= 1 MB: 0 or -1 */
int pl_write(const void *buf, int n);
/* our write to the PC is stuck in PSPLink: its device off, so the write ends.
 * 0 if none was, else sceUsbDeactivate's result */
int pl_release(void);

#endif
