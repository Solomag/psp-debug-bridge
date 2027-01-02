# Setup: PC tool, USB, Wi-Fi, PSPLink, settings

[← pspdb README](../README.md)

## PC tool

The release zip has it in `pc/` (the same folder is in the repository); keep `pc/pspdb.py` and the plugin from the same release (the tool warns when their versions differ). It needs Python 3.10 or newer. Wi-Fi needs only the standard library (Tk for `pspdb view`); USB needs pyusb and libusb-package.

```
python pc/pspdb.py ping                         # USB if the cable is in, else Wi-Fi
python pc/pspdb.py --ip 192.168.0.50 ping       # Wi-Fi; the address is remembered
python pc/pspdb.py shot                         # -> shots/latest.png
python pc/pspdb.py press x
python pc/pspdb.py view
python pc/pspdb.py usb storage                  # Memory Stick -> drive on the PC
python pc/pspdb.py usb back
```

`pc/pspdb.cmd` (Windows) and `pc/pspdb` (Linux/macOS) are short wrappers.

The link: `--usb` uses only USB, `--wifi` only Wi-Fi; `--psplink` only PSPLink's connection (see [With PSPLink](#with-psplink)); without any of them, USB is used when the PSP is on the cable, then PSPLink's usbhostfs_pc if it runs on this PC, and Wi-Fi otherwise (`--ip` alone means Wi-Fi). The Wi-Fi address comes from `--ip`, then the `PSP_IP` variable, then the last known address, then UDP discovery. On Windows, the firewall often drops the reply to a broadcast, so give the address once with `--ip`. A DHCP reservation for the PSP in your router keeps that address stable.

## USB setup

The PC side talks to the PSP through libusb.

1. `pip install pyusb libusb-package` (the second one brings the libusb DLL on Windows; on Linux and macOS the system libusb works too).
2. Plug the PSP into the PC while the XMB is on screen. If the XMB opens "USB Connection" by itself ("USB Auto Connect"), unplug the cable and plug it in again, or leave that screen with O.
3. **Windows:** install the WinUSB driver once with [Zadig](https://zadig.akeo.ie): Options → List All Devices, pick the device whose USB ID is `054C 01CE` (it has no name of its own), driver **WinUSB**, Install Driver. Without it the PC tool says "cannot be opened" and falls back to Wi-Fi. **Linux:** allow access to `054C:01CE`, for example with a udev rule (`SUBSYSTEM=="usb", ATTR{idVendor}=="054c", ATTR{idProduct}=="01ce", MODE="0666"`).
4. `pspdb ping` should show `link=usb`.

If Windows keeps connecting and dropping the PSP (the connect sound every few seconds, Zadig shows "Unknown USB device" or the device keeps vanishing), the port does not hold the PSP's link. The PSP's own "USB Connection" mode drops the same way there. Try another port; on some PCs a USB hub helps where the PC's own ports do not.

Mass storage mode uses the system's own USB ID, so it needs no extra driver. The XMB's own "USB Connection" works too: the debug link steps aside while it is on and comes back after you leave it. With "USB Auto Connect" on, the XMB opens "USB Connection" on every cable plug and leaves that screen open after the cable is out; pspdb then takes the port back when the cable comes out (or when the PC has not taken the XMB's device within 15 s), so the next plug is the debug link again. `pspdb --wifi ping` shows who has the port: `usb=pc`, `cable` (the PC has not set the device up: no driver, or not enough power from the port), `no_cable`, `storage`, `xmb_usb_connection` (also a homebrew's own USB mode), `system` (pspdb could not take it back; tried again every 30 s), `accessory` (the Camera app, Go!Cam: the debug link steps aside before the camera's USB drivers start, so `usb=1` no longer crashes it. The XMB keeps those drivers loaded after you leave the Camera, so the USB link is back only after a reboot; reach the PSP over Wi-Fi meanwhile), `psplink` (PSPLink has the port: see [With PSPLink](#with-psplink)), or `off` (`usb=0`, or the driver did not start). `pspdb info` has the same field.

**Charging.** Under the debug link the PSP charges from USB by itself once the battery is at about 70 % or lower; above that it does not start (72–87 %). On the test PSP-3000 (6.61 ARK-5) it started at 70 % in the XMB, in Patapon 2 and in God of War: Ghost of Sparta (in the last one 70 → 75 % in 4 minutes). Once started, it goes on across reboots and game starts until the cable is pulled; charging that the XMB's own "USB Connection" started goes on too. Asking the PSP to charge itself (the earlier `usb_charge` setting) made no difference in a test and is gone; an old `usb_charge` line in `pspdb.ini` is ignored. `pspdb info`: `charging` is the system's own answer.

**Battery capacity.** `pspdb info` also shows `battery_full_mah` and `battery_remain_mah`: the full and the remaining capacity in mAh as the battery's own controller reports them. This is not a measurement. Replacement batteries often report a figure that has nothing to do with their cells (the battery in the test PSP-3000 reports 1790 mAh; the stock PSP-3000 battery is 1200 mAh). To learn what a battery really holds, run it down from full with `battery_log` on and look at `pspdb battery`.

## Wi-Fi without a router

The PSP can use any access point saved in its Network Settings: a phone's hotspot or a Linux machine running one (hostapd, 2.4 GHz, WPA2-AES with ARK). The computer with `pspdb` has to be on that same network. Name each network on its own line and the card works in all of them:

```
ssid=HomeRouter
ssid=PhoneHotspot
```

The PSP's ad-hoc mode is not an option: its frames are encrypted with per-console keys ([PPSSPP's notes](https://www.ppsspp.org/docs/development/adhoc/on-the-psp/)), so a PC, a Pi or a phone cannot join it. Not tried yet: a phone hotspot, and switching between two saved networks on a PSP.

## With PSPLink

[PSPLink](https://github.com/pspdev/psplinkusb) does the debugging (its shell, gdb, loading modules); pspdb keeps doing screenshots, the live view, buttons, files and info over the same USB cable. When PSPLink's USB module is loaded, pspdb does not start its own USB device: it sends its data through one of PSPLink's channels (channel 7). On the PC, usbhostfs_pc offers that channel as TCP port base + 7 (10007 with its default base, `-b 10000`), and the PC tool uses it. It reads the base from the running usbhostfs_pc; with several running (one per PSP), give it with `--port N`, the same number as `pspsh -p N`. Without PSPLink nothing changes.

1. Install PSPLink on the PSP (`PSP/GAME/PSPLINK`, from the psplinkusb release) and keep pspdb's plugin as it is.
2. On Windows, get `pspsh-windows.zip` from the [psplinkusb releases](https://github.com/pspdev/psplinkusb/releases/download/latest/pspsh-windows.zip); it holds `usbhostfs_pc.exe` and `pspsh.exe`. On Linux and macOS, build them from psplinkusb, or take the ones this repository builds (Actions → "PSPLink host tools" → latest run → artifact for your system; unmodified psplinkusb, BSD-3-Clause; they need `libusb-1.0` and `readline` installed, e.g. `sudo apt install libusb-1.0-0 libreadline8` or `brew install libusb readline`). Those builds compile and start, but have not been tried against a PSP.
3. **Windows driver:** PSPLink's device is `054C 01C9` ("PSP Type B"). Give it a libusb driver with [Zadig](https://zadig.akeo.ie) (Options → List All Devices, pick `054C 01C9`, driver **libusb-win32**, Install Driver). This is a different device from pspdb's own `054C 01CE`, so the WinUSB driver for pspdb stays.
4. Start PSPLink on the PSP, then usbhostfs_pc on the PC. Its argument is the folder the PSP sees as `host0:`. The Windows build is a Cygwin program: run it with no argument from inside that folder, or give the folder as `/cygdrive/e/psp/host0`; `E:/psp/host0` does not work.
5. `pspdb ping` shows `link=psplink usb=psplink`. Without `--usb`/`--wifi` the PC tool finds PSPLink by itself; `--psplink` forces it.

Speeds on a PSP-3000 (Windows 10, USB 2.0): `get` about 6–7 MB/s; `put` about 3 MB/s when the PC tool knows usbhostfs_pc's folder (the file goes in through `host0:` and the plugin copies it), else about 1 MB/s. The PC tool finds that folder from the running usbhostfs_pc and remembers it; `--host0 FOLDER` or the `PSPDB_HOST0` variable give it by hand.

- **Leave PSPLink with `pspdb exit` or PSPLink's own `exit` in pspsh** (`pspdb reboot` and `run` work too). HOME does nothing inside PSPLink on our PSP-3000, with or without pspdb; if nothing answers, hold POWER for about 10 s.
- **To restart usbhostfs_pc without touching the cable, update both parts of PSPLink**: `usbhostfs.prx` on the PSP and `usbhostfs_pc` on the PC, from a psplinkusb build of 26 December 2026 or later. If either is older, on Windows unplug the cable and plug it in again after a restart; until then usbhostfs_pc prints "Connected to device" over and over. With both new, after a write to `host0:` was cut off it may print "USB handshake failed" once and then connect by itself. Run only one usbhostfs_pc at a time.
- If usbhostfs_pc stops while the plugin is sending, the plugin gives up after 10 s and logs that the link is stuck; commands over Wi-Fi keep working.

## Settings in pspdb.ini

| Key | Meaning |
|---|---|
| `usb` | 1: the plugin is a USB device (the debug link and `pspdb usb storage`); 0: Wi-Fi only |
| `usb_skips_wifi` | 1: in a game or homebrew, no Wi-Fi when a PC is on USB |
| `ssid`, `wifi` | which saved Wi-Fi connection to use; up to four `ssid=` lines are tried in order, two tries each (see [Wi-Fi without a router](#wi-fi-without-a-router)) |
| `games`, `game_delay`, `min_memory_kb`, `partition` | network in games |
| `homebrew`, `homebrew_delay`, `homebrew_reserve_kb`, `exclude` | network in homebrew |
| `allow`, `password` | who may use the Wi-Fi link: the only addresses let in (up to 8 `allow=` lines, `192.168.0.10` or `192.168.0.0/24`), and a word every client must know (`pspdb password WORD` on the PC). Neither set: anybody on the network. Not encryption, see [SECURITY.md](../SECURITY.md) |
| `output_log`, `output_kb` | capture the running program's own stdout/stderr (`pspdb output`); on, 8 KB ring by default (see [For developers → Program output](developer.md#program-output)) |
| `battery_log` | seconds between lines of `battery.csv` (percent, voltage, remaining mAh and more); 0 turns the log off |
| `crash_log` | 1: write `crash.log` on a crash (not when another debugger such as PSPLink set its handler first); 2: even then; 0: off |
| `watchdog` | 1: a hung PSP switches itself off and on again (see [How it works → Unattended PSP](how-it-works.md#how-pspdb-works)); 0: off |
| `stay_awake` | 1: no automatic sleep; 0: off |
| `brightness` | LCD brightness set once when the plugin starts: a level `0`..`3` as the PSP's own brightness button (`0` dimmest, `3` brightest and AC-only), or `NN%` for a raw value (e.g. `50%`). Empty or `-1`: leave it as the system sets it. A physical button press or `pspdb bright` overrides it |
| `priority`, `net_priority` | thread priorities |

The PC tool always uses TCP 5560 and UDP 5561, so leave `port` at 5560.

## Updating from RemoteControl 1.x

Up to version 1.6 this project was called RemoteControl. The plugin, its folder and its settings file have new names.

1. Copy `SEPLUGINS/pspdb/` to the Memory Stick as in [Install](../README.md#install).
2. Copy your settings from `ms0:/SEPLUGINS/RemoteControl/remotectrl.ini` into `ms0:/SEPLUGINS/pspdb/pspdb.ini` (at least `ssid=`). The new file has two more keys, `usb` and `usb_skips_wifi`. If you want the battery log to go on in one file, copy `battery.csv` over too.
3. In `PLUGINS.TXT`, replace the three `ms0:/SEPLUGINS/RemoteControl/remotectrl.prx` lines with the three `ms0:/SEPLUGINS/pspdb/pspdb.prx` lines. Never leave both on: two copies would fight over the buttons and the network.
4. Reboot, check `pspdb ping`, then delete the old `RemoteControl` folder.

`pc/psp.py` is now `pc/pspdb.py`; the remembered address is read from the old `pc/psp.json` until `pc/pspdb.json` exists.
