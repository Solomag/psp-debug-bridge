# PSP Debug Bridge (pspdb)

**English** | [Русский](README.ru.md)

Control a PSP from a PC over USB or Wi-Fi, roughly like `adb` for Android. You get screenshots, button input, live view, file transfer, launching games and homebrew, reboot or power off, battery stats, and a list of loaded modules and threads. Over USB the Memory Stick can also be switched to a USB drive on the PC and back with one command.

It is made for setting up, testing and automating a PSP remotely, for example by a script or an AI agent. It is not meant for playing over the network.

Tested on a PSP-3000 running 6.61 with ARK-5 (5.3.0) and cIPL, in the XMB, in UMD/ISO games and in homebrew.

Up to version 1.6 this project was called RemoteControl. To update from it, see [Updating from RemoteControl 1.x](#updating-from-remotecontrol-1x).

![pspdb shot: the PSP's XMB, taken from the PC](docs/xmb-shot.png)

Version history: [CHANGELOG.md](CHANGELOG.md).

## What it does

| adb | pspdb |
|---|---|
| `adb devices` | `pspdb ping`, `pspdb find` |
| `adb push / pull` | `pspdb put / get` (files or whole folders, verified after writing) |
| `adb shell ls / rm / mkdir` | `pspdb ls / rm / mkdir` |
| `adb exec-out screencap` | `pspdb shot` (XMB, games, HOME menu, save dialogs) |
| `scrcpy` | `pspdb view` (live picture in a window; keys pressed in the window go to the PSP) |
| `adb shell screenrecord` | `pspdb video FILE [SECONDS]` (no sound) |
| `adb shell input` | `pspdb press / hold / stick / home` |
| `adb shell am start` | `pspdb run` (ISO/CSO or EBOOT.PBP) |
| `am force-stop` | `pspdb exit` (quit the game to the XMB) |
| `adb reboot` | `pspdb reboot xmb / cold / off` |
| `dumpsys battery` | `pspdb info`, `pspdb battery` (the plugin logs the battery every minute) |
| `logcat` | `pspdb log` |
| `adb bugreport` / tombstones | `pspdb crash` (what the last crash was: cause, EPC, registers, module + offset) |
| `ps` | `pspdb ps` (modules and threads), `pspdb modlog` (the modules in the order they were started, with the time of each) |
| `adb usb` / `adb tcpip` | `pspdb --usb ...` / `pspdb --wifi ...` (default: USB when the cable is in) |
| — | `pspdb usb storage` / `pspdb usb back` (Memory Stick as a USB drive on the PC, and back) |
| — | `pspdb load x.prx [stop]` (load or unload a module without a reboot) |
| — | `pspdb screen off/on` (backlight off with the links kept up; the PSP has no wake-on-LAN) |
| `adb backup / restore` | `pspdb saves` (game saves with their history; see [Save backups](#save-backups)) |
| — | `pspdb plugins` (install, switch and remove ARK plugins, with a way back; see [Plugin manager](#plugin-manager)), `pspdb settings` (ARK settings) |
| — | `pspdb fps` (frame rate of the game or the XMB) |
| — | `pspdb script file.txt` (run pspdb commands from a file, stop at the first error) |

`pspdb` here means `python pc/pspdb.py` (or the `pc/pspdb` / `pc/pspdb.cmd` wrappers; put `pc/` on PATH to type just `pspdb`). Run `pspdb --help` for the full list.

## How it works

The plugin has two parts:

- `pspdb.prx` is a kernel plugin that ARK loads in the XMB, in games and in homebrew. It hooks the controller driver (`sceCtrl`), so buttons sent from the PC reach games, the XMB and the HOME menu. It reads the frame on top of the screen. It is also a USB device of its own (vendor 054C, product 01CE, one bulk endpoint each way) and serves the PC over the cable itself.
- `pspdb_net.prx` is a user module for Wi-Fi. It connects to a saved Wi-Fi profile and serves one PC client on TCP port 5560. The PSP also answers a UDP `RCFIND` broadcast on port 5561. It uses a small syscall library that the kernel part exports.

Both links speak the same protocol and run the same command code. One PC client per link; the two links can be used at the same time, but the PSP runs one command at a time (the other link gets "busy" and the PC tool says so).

**USB.** In a game or homebrew, when the PSP is plugged into a PC that has the pspdb driver by the time the network would start (`game_delay`), the plugin skips Wi-Fi altogether (`usb_skips_wifi=1`). The game keeps its memory (the network modules take about 300 KB), and nothing changes in the game's own network. Unplugging later does not bring Wi-Fi up; start the game again for that. In the XMB both links are up.

**Memory Stick as a USB drive.** `pspdb usb storage` (XMB only, cable in) switches the PSP's USB to the system's own mass storage mode: the Memory Stick shows up on the PC as a drive. The debug link over USB is off meanwhile, and the plugin stops writing to the Memory Stick and refuses file commands from Wi-Fi, so the PC and the PSP never write to it at the same time. To return, eject the drive on the PC, then run `pspdb usb back` (it goes over Wi-Fi) or just unplug the cable. The XMB's own "USB Connection" works too (see USB setup), and there too the plugin leaves the card alone (no log lines, file commands refused) from the moment the PC takes it until you leave that screen or unplug the cable.

**Wi-Fi in games.** The network starts after a delay (`game_delay`), and only if enough memory is free: what Wi-Fi needs (about 470 KB in a game that loads no network itself), or `min_memory_kb` if that is larger. Some games leave less (God of War: Ghost of Sparta leaves 384 KB): there pspdb does not start Wi-Fi at all, `ping` over USB shows `net=no_memory`, and the USB link and the buttons still work. The TCP buffers are kept small so they fit into a game's small network memory pool. For homebrew, a small memory reserve is held at start and handed to the network later.

Some programs bring up Wi-Fi themselves: web browsers, FTP servers, online games. If a game or homebrew has loaded the Wi-Fi (access point) library itself by the time the plugin starts, the plugin does not connect at all. It waits until the program has connected to an access point, then opens its own ports on that connection. It never initializes, connects or disconnects the program's network. `pspdb ping` then shows `net=shared`. When the program shuts its network down, the plugin lets go first: it hooks the program's term calls (`sceNetApctlTerm`, `sceNetInetTerm`, `sceNetTerm`), closes its sockets and stays out until the program brings the network up again. Without that, a program unloading its network modules under the plugin froze the PSP. Ad-hoc play is not supported; a game that only loads the ad-hoc library gets the plugin's own Wi-Fi as usual. The flip side: a program that loads the Wi-Fi library but never connects (an online mode you do not open) leaves the plugin without network until the program connects. Tested with a test program that brings Wi-Fi up and down (`tools/netcycle`) and with ARK's FTP server; browsers and online games were not tested.

The other way round works too. If the plugin brought its own Wi-Fi up first and a homebrew or game starts its network later (ARK's FTP server started from the launcher, a game's online mode), the plugin hands the network over. The program's request to load the network modules (`sceUtilityLoadModule`) is answered "loaded": the plugin's modules are already there, and the utility library would refuse to load them again. When the program initializes the network (`sceNetInit`), the plugin first closes its sockets and shuts its own Wi-Fi down, then the program connects itself and the plugin uses that connection (`net=shared`). The two never overlap: a second init does not fail on the PSP, it resets the network stack, and with the plugin's sockets open that switched the PSP off. When the program shuts the network down, the plugin closes its sockets first, as above, then brings its own Wi-Fi up again (and loads the network modules again if the program unloaded them). Tested with ARK's FTP server (started, used and stopped three times in a row, the plugin answering all the while) and with `tools/netcycle` started later than the plugin (folders `NETLATE` and `NETQUICK`, see the comment in its `main.c`); online and ad-hoc modes of games were not tested.

**Network screens in the XMB.** When the PSP opens Settings → Network Settings (or another system screen that sets up a connection), the plugin closes its sockets and drops its Wi-Fi connection, so a scan works, and connects again when the screen closes. In between `pspdb` does not answer over Wi-Fi; USB is not affected. So do not open that screen with presses sent over Wi-Fi: you could not press your way back out.

**RSS Channel.** To open a feed the XMB needs the network modules for itself. The plugin takes its network down and unloads them, and does not come back over Wi-Fi until the XMB restarts (leave a game, or reboot). USB stays.

**Crash log.** The plugin sets a default exception handler. When a game, homebrew or plugin crashes (a bad address, a bus error, a `break`), it writes the cause, EPC, RA, BadVAddr, the registers, the thread and the module + offset of EPC and RA to `crash.log` next to the plugin (`pspdb crash` shows the latest, `pspdb crash all` all of them). Without it the kernel's own handler just spins until the watchdog switches the PSP off. The crashed thread then sleeps for good; the rest keeps running, so the links stay up: look at the log, then `pspdb reboot xmb`. A game usually freezes, since its main thread is gone. If another debugger such as PSPLink set its exception handler before the plugin starts, the plugin stays out of its way (`crash_log=2` overrides that); one set later takes over from the plugin. A crash inside an interrupt handler is passed on to the kernel as before. The entry code is adapted from PSPLink's exception handler (BSD-3-Clause).

**Unattended PSP.** Two settings, both off by default, let a PC keep using a PSP with nobody at its buttons. `stay_awake=1` stops the automatic sleep (a sleeping PSP is off the network). `watchdog=1` recovers from hangs: a CPU stuck with interrupts off trips the syscon's watchdog, which switches the PSP off, and the clock alarm the plugin keeps a few minutes ahead switches it on again; a loop that leaves the plugin no CPU for two minutes is treated the same way (the PSP goes off and comes back, in under 10 minutes). The other side of that: a program that itself spins for two minutes without ever waiting (a menu polling the buttons with no vblank wait, a long calculation on the main thread) is switched off too, and what it had not saved is lost; `games` and `homebrew` do not turn the watchdog off; a program of the `exclude` list does, and so do programs known to write the PSP's flash (the system update, ARK's loader and cIPL installers, ChronoSwitch, Infinity, recovery and Despertar tools), where a forced power-off could leave the PSP unable to start. Putting the PSP to sleep or switching it off takes both back. Two limits: the plugin owns the clock alarm while this is on, and a PSP forced off by holding the power slider up, or one that loses power, may switch itself on once a few minutes later. A hang that keeps interrupts running and only freezes the picture needs no watchdog: `pspdb reboot xmb` still works. Tried on a PSP-3000 with 6.61 ARK, in the XMB and in a game.

**Call stack.** `pspdb symbolize app.elf [crash.log]` turns a crash into functions and source lines: `app.elf` is your unstripped ELF (build with `-g` for `file:line`), and without a log file it is read from the PSP. Callers come from the stack dump in the log (it also lists where the modules on the stack are loaded, so a crash inside the firmware still shows your functions): a word counts when the instruction before it in the ELF is a call, so an old value left on the stack can show up as a false frame. `--json` gives the same for scripts (`crashes[].frames[]`: type, addr, module, offset, function, function_offset, file, line).

`pspdb fps` looks at the frame buffer once per vertical blank (about 60 times a second) and counts how often it changes. A program that flips two buffers shows its real frame rate, up to 60. A still screen, or a program that draws into the shown buffer without flipping, shows 0.

## Install

1. Get `pspdb-<version>.zip` from [Releases](../../releases), or build it yourself (see below).
2. Easiest: put `PSP/GAME/pspdb_setup/EBOOT.PBP` from the zip into `ms0:/PSP/GAME/pspdb_setup/` on the Memory Stick. That one file carries the whole plugin. (The zip also holds the plugin as plain files in `SEPLUGINS/pspdb/`, for installing by hand, and the PC tool in `pc/`, which stays on the PC.)
3. On the PSP open Game → Memory Stick → *PSP Debug Bridge setup* and press X. It writes the plugin to `ms0:/SEPLUGINS/pspdb/` (an existing `pspdb.ini` with your settings is kept) and adds the three lines below to `ms0:/SEPLUGINS/PLUGINS.TXT` (or switches them on), switches an old RemoteControl 1.x off, and keeps a copy of the old file as `PLUGINS.TXT.pspdb-backup`. Pressing X again with a newer setup program updates the plugin; triangle switches the plugin off. (With a category plugin such as `category_lite`, put the `pspdb_setup` folder into one of your `CAT_…` folders, or it will not show up in the list.) Or add the lines by hand to `ms0:/SEPLUGINS/PLUGINS.TXT`:
   ```
   vsh, ms0:/SEPLUGINS/pspdb/pspdb.prx, on
   umd, ms0:/SEPLUGINS/pspdb/pspdb.prx, on
   homebrew, ms0:/SEPLUGINS/pspdb/pspdb.prx, on
   ```
4. For Wi-Fi: in `pspdb.ini`, set `ssid=` to your Wi-Fi network. The network must already be saved on the PSP in Settings → Network Settings. If you leave `ssid=` empty, the first saved connection is used. On the PSP, turn the WLAN switch on and turn auto-sleep off; otherwise Wi-Fi goes down.
5. Restart the PSP. The plugin answers after about 20 seconds.
6. For USB, see [USB setup](#usb-setup).

**If the PSP does not boot,** hold R while powering on to open ARK's recovery menu, then turn the plugin off there. After a change made with `pspdb plugins`, first just switch the PSP off and on again: see [Plugin manager](#plugin-manager).

The plugin writes its log to `ms0:/SEPLUGINS/pspdb/pspdb.log`. The lines are marked `[k]` for the kernel part and `[n]` for the network part. Past 32 KB the log starts over and the full one is kept as `pspdb.old.log`.

### Updating from RemoteControl 1.x

The plugin, its folder and its settings file have new names.

1. Copy `SEPLUGINS/pspdb/` to the Memory Stick as above.
2. Copy your settings from `ms0:/SEPLUGINS/RemoteControl/remotectrl.ini` into `ms0:/SEPLUGINS/pspdb/pspdb.ini` (at least `ssid=`). The new file has two more keys, `usb` and `usb_skips_wifi`. If you want the battery log to go on in one file, copy `battery.csv` over too.
3. In `PLUGINS.TXT`, replace the three `ms0:/SEPLUGINS/RemoteControl/remotectrl.prx` lines with the three `ms0:/SEPLUGINS/pspdb/pspdb.prx` lines above (or set the old ones to `off`). Never leave both on: two copies would fight over the buttons and the network.
4. Reboot, check `pspdb ping`, then delete the old `RemoteControl` folder.

`pc/psp.py` is now `pc/pspdb.py`; the remembered address is read from the old `pc/psp.json` until `pc/pspdb.json` exists.

## USB setup

The PC side talks to the PSP through libusb.

1. `pip install pyusb libusb-package` (the second one brings the libusb DLL on Windows; on Linux and macOS the system libusb works too).
2. Plug the PSP into the PC while the XMB is on screen. If the XMB opens "USB Connection" by itself ("USB Auto Connect"), unplug the cable and plug it in again, or leave that screen with O.
3. **Windows:** install the WinUSB driver once with [Zadig](https://zadig.akeo.ie): Options → List All Devices, pick the device whose USB ID is `054C 01CE` (it has no name of its own), driver **WinUSB**, Install Driver. Without it the PC tool says "cannot be opened" and falls back to Wi-Fi. **Linux:** allow access to `054C:01CE`, for example with a udev rule (`SUBSYSTEM=="usb", ATTR{idVendor}=="054c", ATTR{idProduct}=="01ce", MODE="0666"`).
4. `pspdb ping` should show `link=usb`.

If Windows keeps connecting and dropping the PSP (the connect sound every few seconds, Zadig shows "Unknown USB device" or the device keeps vanishing), the port does not hold the PSP's link. The PSP's own "USB Connection" mode drops the same way there. Try another port; on some PCs a USB hub helps where the PC's own ports do not.

Mass storage mode uses the system's own USB ID, so it needs no extra driver. The XMB's own "USB Connection" works too: the debug link steps aside while it is on and comes back after you leave it. With "USB Auto Connect" on, the XMB opens "USB Connection" on every cable plug and leaves that screen open after the cable is out; pspdb then takes the port back when the cable comes out (or when the PC has not taken the XMB's device within 15 s), so the next plug is the debug link again. `pspdb --wifi ping` shows who has the port: `usb=pc`, `cable` (the PC has not set the device up: no driver, or not enough power from the port), `no_cable`, `storage`, `xmb_usb_connection` (also a homebrew's own USB mode), `system` (pspdb could not take it back; tried again every 30 s), `accessory` (the Camera app, Go!Cam: the debug link steps aside before the camera's USB drivers start, so `usb=1` no longer crashes it. The XMB keeps those drivers loaded after you leave the Camera, so the USB link is back only after a reboot; reach the PSP over Wi-Fi meanwhile), `psplink` (PSPLink has the port: see With PSPLink), or `off` (`usb=0`, or the driver did not start). `pspdb info` has the same field.

**Charging.** Under the debug link the PSP charges from USB by itself once the battery is at about 70 % or lower; above that it does not start (72–87 %). On the test PSP-3000 (6.61 ARK-5) it started at 70 % in the XMB, in Patapon 2 and in God of War: Ghost of Sparta (in the last one 70 → 75 % in 4 minutes). Once started, it goes on across reboots and game starts until the cable is pulled; charging that the XMB's own "USB Connection" started goes on too. Asking the PSP to charge itself (the earlier `usb_charge` setting) made no difference in a test and is gone; an old `usb_charge` line in `pspdb.ini` is ignored. `pspdb info`: `charging` is the system's own answer.

**Battery capacity.** `pspdb info` also shows `battery_full_mah` and `battery_remain_mah`: the full and the remaining capacity in mAh as the battery's own controller reports them. This is not a measurement. Replacement batteries often report a figure that has nothing to do with their cells (the battery in the test PSP-3000 reports 1790 mAh; the stock PSP-3000 battery is 1200 mAh). To learn what a battery really holds, run it down from full with `battery_log` on and look at `pspdb battery`.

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

The link: `--usb` uses only USB, `--wifi` only Wi-Fi; `--psplink` only PSPLink's connection (see With PSPLink); without any of them, USB is used when the PSP is on the cable, then PSPLink's usbhostfs_pc if it runs on this PC, and Wi-Fi otherwise (`--ip` alone means Wi-Fi). The Wi-Fi address comes from `--ip`, then the `PSP_IP` variable, then the last known address, then UDP discovery. On Windows, the firewall often drops the reply to a broadcast, so give the address once with `--ip`. A DHCP reservation for the PSP in your router keeps that address stable.

### Without a router

The PSP can use any access point saved in its Network Settings: a phone's hotspot or a Linux machine running one (hostapd, 2.4 GHz, WPA2-AES with ARK). The computer with `pspdb` has to be on that same network. Name each network on its own line and the card works in all of them:

```
ssid=HomeRouter
ssid=PhoneHotspot
```

The PSP's ad-hoc mode is not an option: its frames are encrypted with per-console keys ([PPSSPP's notes](https://www.ppsspp.org/docs/development/adhoc/on-the-psp/)), so a PC, a Pi or a phone cannot join it. Not tried yet: a phone hotspot, and switching between two saved networks on a PSP.

Settings in `pspdb.ini`:

| Key | Meaning |
|---|---|
| `usb` | 1: the plugin is a USB device (the debug link and `pspdb usb storage`); 0: Wi-Fi only |
| `usb_skips_wifi` | 1: in a game or homebrew, no Wi-Fi when a PC is on USB |
| `ssid`, `wifi` | which saved Wi-Fi connection to use; up to four `ssid=` lines are tried in order, two tries each (see Without a router) |
| `games`, `game_delay`, `min_memory_kb`, `partition` | network in games |
| `homebrew`, `homebrew_delay`, `homebrew_reserve_kb`, `exclude` | network in homebrew |
| `allow`, `password` | who may use the Wi-Fi link: the only addresses let in (up to 8 `allow=` lines, `192.168.0.10` or `192.168.0.0/24`), and a word every client must know (`pspdb password WORD` on the PC). Neither set: anybody on the network. Not encryption, see [SECURITY.md](SECURITY.md) |
| `battery_log` | seconds between lines of `battery.csv`; 0 turns the log off |
| `crash_log` | 1: write `crash.log` on a crash (not when another debugger such as PSPLink set its handler first); 2: even then; 0: off |
| `watchdog` | 1: a hung PSP switches itself off and on again (see Unattended PSP); 0: off |
| `stay_awake` | 1: no automatic sleep; 0: off |
| `priority`, `net_priority` | thread priorities |

The PC tool always uses TCP 5560 and UDP 5561, so leave `port` at 5560.

## Example: testing a plugin

Each round of testing your own plugin is the same steps: copy the new build, turn it on, reboot, start a game, wait, press buttons, take a screenshot, then turn the plugin off again so the PSP is clean for the next round. Put those steps in a file and run it with `pspdb script`. A person can run it after every build, and so can a CI job or an AI agent.

Before the first run, put your plugin on the PSP once: `pspdb plugins install build/myplugin.prx game` (if it is in `PLUGINS.TXT` at another path already, keep that path in the script instead). `pspdb plugins on/off` only switches lines that are already there.

`test_myplugin.txt`:

```
# new build, switched on
put build/myplugin.prx ms0:/SEPLUGINS/myplugin/myplugin.prx
plugins on myplugin
reboot
wait 120

# start the game and get to its title menu
run ms0:/ISO/MyGame.iso
wait 180          # in a game the plugin answers after game_delay plus startup, ~45 s
sleep 5
press start
sleep 2
shot shots/myplugin_title.png
fps 2
get ms0:/myplugin.log shots/myplugin.log

# switched off again for the next round
plugins off myplugin
reboot
wait 120
```

```
python pc/pspdb.py script test_myplugin.txt
```

Each line is one `pspdb` command without the `pspdb`. Text after `#` is a comment. `sleep N` pauses for N seconds. The script stops at the first command that fails and exits with code 1, so a CI job sees the failure. A line can carry its own `--ms`, for example `press x --ms 100`. The link and address come from `pspdb --usb/--wifi/--psplink/--ip/--host0 ... script`. Then look at the screenshot and the log, or let the agent look at them, and fix the plugin for the next round.

## Testing homebrew

`pspdb test scenario.txt` runs your program on the PSP, checks the screen and returns an exit code: 0 passed, 1 failed (screen or command), 2 a program crashed (with the call stack), 3 timed out, 4 could not start. The plugin must already answer when the test begins.

```
elf ../build/app.elf      # for the call stack of a crash (build with -g)
timeout 300               # seconds for the whole test
run ms0:/PSP/GAME/app/EBOOT.PBP
wait
sleep 15                  # let the network and your program come up
expect ref/menu.png
press x
expect ref/level.png max=2 ignore=0,0,80,12    # up to 2 % may differ; skip an FPS counter
exit
```

For a CI run against a real PSP (a self-hosted runner, started by hand) see [docs/ci-psp.md](docs/ci-psp.md).

`pspdb test scenario.txt --update` saves the reference pictures, each once the screen has not changed for 2 s (or after `within`); if your program reacts later than that, add a `sleep`, and look at the pictures before you trust them. `expect` takes `tolerance=16` (per colour channel), `max=0.5` (% of the pixels), `within=10` (seconds to keep trying), `ignore=x,y,w,h`. Every other line is a `pspdb` command. Results go to `test-out/scenario/` (`--out`): `result.json`, the same as a JUnit report in `junit.xml` (a test case per line of the scenario; CI services show it), and for a failed picture `*.actual.png` and `*.diff.png` (differences in red).

## Build

You need [PSPDEV](https://pspdev.github.io); built with release v20261203, whose SDK has the ARK `systemctrl` headers and libraries.

```
PSPDEV=/path/to/pspdev ./build.sh          # -> dist/SEPLUGINS/pspdb/
PSPDEV=/path/to/pspdev ./build.sh clean    # run this after changing a header
tools/package.sh                           # -> dist/pspdb-<version>.zip
python -m unittest discover tests          # tests of the PC tool, no PSP needed
sh tests/host/run.sh                       # the plugin's PLUGINS.TXT guard, run on the PC (gcc)
```

GitHub Actions (`.github/workflows/build.yml`) builds the same way in the `pspdev/pspdev:v20261203` image and keeps the zip as the run's artifact.

On Windows, build from WSL. `tools/testprx` is a small test module for `pspdb load`.

## Status: beta

Tested on one PSP-3000 (6.61, ARK 5.3.0 + cIPL) with Windows 10. Everything else is reports-welcome:

| | Tested | Not tested |
|---|---|---|
| PSP | PSP-3000 | PSP-1000, 2000, Street, Go; PS Vita (Adrenaline) |
| Firmware / CFW | 6.61, ARK 5.3.0 | other ARK versions, PRO, ME, 6.60 |
| PC | Windows 10 (USB, Wi-Fi, PSPLink) | Windows 11, macOS; Linux USB and PSPLink (Linux Wi-Fi was checked from Ubuntu 24.04 in WSL: ping, shot, get, put, ls, rm, press, battery) |
| Battery | one replacement battery | the stock battery |

Please open an issue with the output of `pspdb info`, the PSP model, the firmware/CFW and what you did. Support is on a best-effort basis by one author with one PSP. See [SECURITY.md](SECURITY.md) before using it on a network that is not yours. Not affiliated with or endorsed by Sony; use at your own risk.

## Known limits

- One PC client per link.
- No login unless you set one: anyone on the PSP's Wi-Fi network or cable can use it; `allow=` and `password=` in `pspdb.ini` limit the Wi-Fi side, without encrypting anything (see [SECURITY.md](SECURITY.md)). `put`, `copy`, `rm` and `mkdir` refuse the PSP's own flash (`flash0:`, `flash1:`, ...).
- Over USB in a game, Wi-Fi stays off for that run (with `usb_skips_wifi=1`); unplugging does not bring it up.
- `pspdb usb storage` works in the XMB only.
- With PSPLink, HOME does not leave it (leave with `pspdb exit` or pspsh's `exit`), and with a PSPLink older than 26 December 2026 a restarted usbhostfs_pc needs a cable replug on Windows (see With PSPLink).
- Under the debug link the PSP charges from USB only at about 70 % or lower (see Charging).
- With "USB Auto Connect" on, every cable plug in the XMB opens the XMB's "USB Connection" first; the debug link comes back once the cable is pulled and plugged in again, or once that screen is left.
- A large file sent over Wi-Fi while a game runs is slow: the game leaves little network memory.
- ARK does not open its VSH menu with SELECT alone while the PSP keeps Wi-Fi through DHCP; that is ARK's own check. Press **L+R+SELECT**, or set a static IP in the PSP's Wi-Fi profile.
- Only tested on a PSP-3000 with ARK-5. PS Vita (Adrenaline) and PSP Go are untested.
- **PSP Go and other models (written, not tested on a device).** `pspdb info` names the model (`model=`), a short ID of this PSP made from its Wi-Fi address (`id=`, the address itself is not shown) and the drive the plugin runs from (`root=`, with `ef_free_mb`/`ef_total_mb` on a PSP Go). On a PSP Go that keeps its plugins in the built-in storage, start the setup program from there (`ef0:/PSP/GAME/pspdb_setup/`): it writes the plugin and its `PLUGINS.TXT` lines to `ef0:`. The plugin then keeps its own files and the boot check of `PLUGINS.TXT` on `ef0:`, and `pspdb plugins`, `saves`, `settings`, `log`, `crash` and `battery` work on `ef0:` too. `pspdb usb storage` still offers the Memory Stick (M2) only. All of this was checked by tests on the PC; nobody has run it on a PSP Go yet.

## Memory inspection

For comparing a game's memory layout on the PSP with an emulator's: where the game's modules, thread stacks and memory blocks end up, and in what order they were allocated.

```
pspdb mem                     # user partition (2) and volatile memory (5): blocks and free gaps
pspdb mem all                 # every partition, and the UID types with their object counts
pspdb mem save snap.json      # partitions, blocks, threads (stack, gp, entry) and modules as JSON
pspdb ps t                    # threads with their stack range, gp and entry address
pspdb modlog                  # every module started since pspdb, in order: time, address, size, unloaded or not
pspdb modlog net              # only the names with "net"; pspdb modlog save mods.json: the same as JSON
pspdb peek 08800000 100       # hex dump; pspdb peek 08800000 1800000 user.bin saves it
pspdb trace start             # record allocations from now on
pspdb trace show trace.json   # the records in the order the calls were made, also as JSON
```

`mem` lists every object of sysmem's memory block UID type with `sceKernelQueryMemoryBlockInfo`. Each block also carries an "extent": how far `sceKernelQueryMemoryInfo` finds the same block from its start, measured independently; a block whose extent differs from its size is marked with `!`.

`trace` hooks the functions themselves (not just the syscalls), so it also sees the kernel's own calls: threadman allocating a thread's stack and the module manager allocating a module's memory show up as `alloc_k` records nested (deeper `depth`) under the call that caused them. Events: partition allocations and frees (kernel and user side, `sceKernelAllocMemoryBlock`), thread creation and deletion with the stack's address, FPL, VPL, message pipe and TLS pool creation and deletion, `sceKernelLoadModule`, `LoadModuleByID` and `UnloadModule`, every module start (from ARK's start module handler: text address and size), and `sceUtilityLoad*Module`. Records are 80 bytes; when the buffer is full, later events are counted as dropped.

With `trace=1` in `pspdb.ini` the hooks go in when ARK loads the plugin, which is before the game's main module loads, so the whole boot is recorded.

**Measuring without changing what is measured.** The plugin itself lives in kernel memory, but by default it loads the Wi-Fi modules into the user partition in games (about 300 KB) and holds a reserve there in homebrew. For measurements set `games=0` and `homebrew=0` and use the USB link. Also check ARK's settings: with "force high memory" on (or for a game that asks for more memory), ARK enlarges partition 2 and puts its ISO cache (8 MB on a PSP-2000/3000) into it. Otherwise that cache is in partition 9, in the extra memory of the PSP-2000 and later, and partition 2 is the stock 24 MB at `08800000`. `pspdb mem` shows both.

The trace's hooks are tried at start and logged in `pspdb.log` (`trace: N functions hooked`; a function that starts with a branch is left alone and logged).

## Live view and video

```
pspdb view                    # live picture, half size (240 x 136, shown twice as large)
pspdb view full               # 480 x 272, slower
pspdb video run.mp4 30        # record 30 seconds; without a number, until Ctrl+C
pspdb video run.mp4 30 full
```

Both send only the 16 x 16 tiles of the screen that changed since the previous picture: a still screen costs almost nothing, a scene where everything moves costs as much as a screenshot. The PSP keeps a 2 KB table of tile checksums for this, not a second copy of the frame, so it works in games with little free memory. With a plugin older than 2.11, the PC tool falls back to whole frames.

`video` needs [ffmpeg](https://ffmpeg.org) in PATH. The file is always 480 x 272 at 30 frames a second in real time: a picture is repeated until the next one arrives, so how smooth it is depends on the link and on how much of the screen moves. There is no sound. If the PSP is away for a while (a game starting or quitting), the last picture stays and the recording goes on. In `view`, F9 starts and stops a recording to `shots/`.

## Recording the buttons

```
pspdb record start            # play on the PSP itself, then
pspdb record stop jump.txt    # save what was pressed (or `pspdb record jump.txt 10` for 10 seconds)
pspdb replay jump.txt         # the PSP plays it back; `pspdb replay stop` aborts
```

The PSP records and replays by itself, once per screen refresh, so the link does not affect the timing. The file is text, one state per line: `FRAMES BUTTONS [LX LY]` (59.94 frames a second, `-` for no button, stick 0..255), so it can be edited or written by hand; `replay` also works inside `pspdb script` and `pspdb test` scenarios. It replays in real time: a game that lags or draws random things will not do exactly the same.

## Profiler

`pspdb profile` shows in which functions a program on the PSP spends its time. A hardware timer of the PSP notes 1000 times per second where the CPU is; the PC reads the samples afterwards and names them.

```
pspdb profile 5 --elf app.elf          # 5 s; functions and lines from your unstripped ELF (build with -g)
pspdb profile 5                        # without an ELF: module + offset
pspdb profile 10 --rate 200 --thread user_main   # fewer samples, one thread only
```

It prints the hottest functions and writes `pspdb-profile.speedscope.json` (`--out FILE`): drop it on [speedscope.app](https://www.speedscope.app). `--json` prints the table for tools. If the program's module has another name than the ELF, add `--module NAME`; if the ELF is another build than the one running, a note says so.

- **It is a flat profile.** "self" is the time in the function itself, not in what it calls. A caller is shown only where it is certain: the function that made a system call, and the caller of a function that itself calls nothing. No other stacks are guessed.
- Percentages are shares of the measured time, so idle time counts; it is shown separately and left out of the speedscope file, whose percentages are therefore higher. Code that runs with interrupts disabled shows up where it enables them again. Kernel code is grouped by module (`[kernel] NAME`). Only the main CPU is measured, not the GE or the Media Engine.
- Samples wait in kernel memory (16 bytes each, 80 KB for 5 s at 1000 per second), so nothing is taken from the program and the link is silent while measuring. With too little free kernel memory the rate goes down and a note says so. At most 65536 samples; `--rate` 10 to 10000.
- Cost, measured on a PSP-3000 (6.61) with `tools/proftest`: the program runs 0.2 % slower at 1000 per second and 2.5 % at 10000. Patapon 2 kept its 30 fps at both settings (at the higher one there was only memory for about 3900 per second).
- It needs firmware 6.60 or 6.61 and one free hardware timer of the four.
- A program that never waits, at a higher priority than the plugin's threads (`priority` in `pspdb.ini`), leaves the link no time: the PSP drops off the network and nothing can be measured.

## Memory scanner

Find where a game keeps a value (health, money, ammo), change it, hold it, or turn it into a CWCheat code. The search runs on the PC; the PSP only sends its memory, so nothing is taken from the game.

```
pspdb scan new 32 100         # every address holding 100 now (8, 16, 32 bits or float)
pspdb scan down 7             # play a bit: keep those that went down by 7
pspdb scan eq 93              # ... or are 93 now
pspdb scan undo               # that was the wrong step
pspdb scan list               # what is left, with the values as they are now
pspdb poke 09A1B2C4 999       # write it
pspdb freeze 09A1B2C4 999     # the PSP writes it every frame from now on
pspdb freeze                  # what is frozen; `freeze off` or `freeze off ADDR` stops
pspdb cheat 09A1B2C4 999 32 health   # the same as a CWCheat code (no PSP needed)
pspdb cheat 09A1B2C4 999 32 health --db ms0:/SEPLUGINS/TempAR/CHEAT.DB   # add it to a cheat database
```

If the number is not shown on screen, start with `pspdb scan new 16` and narrow with `changed`, `same`, `up`, `down`. Integers are unsigned (`-1` is taken as two's complement). If a number is not found as an integer, try `float`: there `100` matches 99.5 to 100.5 and `3.5` matches 3.45 to 3.55. The state is kept in `pspdb-scan.bin` in the current folder. The first step reads the whole user memory (24 MB, or more with high memory): a few seconds over USB, but minutes over Wi-Fi (about 0.3 MB/s: 40 MB took 2 min 20 s on a PSP-3000, 5 s over USB); once few addresses are left only their pages are read. The game keeps running while it is read.

Frozen values (16 at most) are held by the plugin itself, so the PC can do other things or be unplugged; they are gone when the game ends. `cheat --db` needs the game running (the code goes under its ID) and keeps the database as it was in `NAME.bak` next to it, the first time.

## Save backups

`pspdb saves` copies the save folders (`ms0:/PSP/SAVEDATA`) to the PC and keeps every version.

```
pspdb saves                          # the saves on the PSP, with the game's name
pspdb saves backup                   # copy all of them (or: backup ULUS10000DATA00 "NPJH*")
pspdb saves history ULUS10000DATA00  # its versions on the PC
pspdb saves diff ULUS10000DATA00     # what changed since the last version (or: diff NAME 1 3)
pspdb saves restore ULUS10000DATA00 2   # put version 2 back (or `last`, or its date)
```

- The PSP reports a SHA-1 of each file, so only changed files are sent; a save that has not changed gets no new version.
- The versions are ordinary folders in `saves/` next to `pc/` (another place: the `PSPDB_SAVES` variable). With several PSPs, give each its own folder.
- A copy that was cut short is never listed as a version. Each version has the checksums of its files, and a damaged one is refused.
- `restore` works in the XMB only. It first copies the save as it is now, sends the version under another name, compares it, and only then swaps the two folders. If the link drops on the way, `pspdb saves repair` (or the next `restore`) brings the save back.
- ARK keeps itself and its settings in `SAVEDATA/ARK_01234`. It is copied with the rest, but restored only with the word `ark` at the end.
- Saves are copied as they are, encrypted ones too. Whether a save works on another PSP or in PPSSPP depends on the game; pspdb does not convert anything.

## Plugin manager

```
pspdb plugins                              # the list
pspdb plugins install myplugin.prx game    # copy to ms0:/SEPLUGINS/myplugin/ and switch on
pspdb plugins on myplugin                  # or off
pspdb plugins remove myplugin files        # take its lines out; `files`: delete the .prx too
pspdb plugins rollback                     # the list from before the last change (or: rollback 3, from history)
pspdb plugins history                      # every list pspdb replaced, kept in plugins-history/ on the PC
```

The last word of `install` says where the plugin loads: `vsh` (the XMB), `umd` and `game` (games), `homebrew`, `pops` (PS1), `always`, or a game ID; several with commas. `install` also takes a folder with one `.prx`; other files that are already on the PSP (settings) are left alone. A `.prx` that is replaced or deleted is kept on the PC in `plugins-history/files/`. The history does not tell PSPs apart: with several, look before you use `rollback` with a number.

**If the PSP does not boot after a change,** switch it off and on again. pspdb leaves the old list next to the new one. On the first boot it waits for the XMB to run for about 20 seconds; if that never happened, the second boot puts the old list back and starts none of the plugins below pspdb, so that the PSP gets to the XMB. Restart it once more and the old plugins run again. If the PSP hangs on the second boot too (a plugin that hangs while it is being loaded, or an ARK too old to hold the other plugins back), switch it off and on once more: the old list is already in place. After that `pspdb plugins` says that the change was taken back.

This does not help when:

- the plugin hangs before pspdb has started: ARK starts plugins in the order of their lines, so keep pspdb's `vsh` line above the others (`install` adds new lines at the end, and pspdb warns when a plugin comes before it);
- pspdb itself is switched off, damaged or too old;
- the XMB hangs later than those 20 seconds, or only in one of its menus;
- a game hangs because of a `game` plugin: the XMB still boots, so use `pspdb plugins rollback`;
- the plugin is in another list (ARK's own folder, or `ef0:` on a PSP Go);
- the power goes off in the very moment the list is being replaced: then there may be no `PLUGINS.TXT` and no plugin starts, pspdb included. Put the Memory Stick into a card reader and rename `PLUGINS.TXT.pspdb-trying` to `PLUGINS.TXT`; if there is no such file, `PLUGINS.TXT.pspdb-prev`.

Then hold **R** while powering on for ARK's recovery menu, and switch the plugin off there. The old list is also on the Memory Stick as `PLUGINS.TXT.pspdb-prev`.

If you switch the PSP off, restart it or start a PS1 game within about 20 seconds of the first good boot, the next boot takes the change back although nothing was wrong; make the change again.

If ARK is set to start its own launcher instead of the XMB, pspdb never sees the XMB run and cannot tell that a change is good. Once the PSP has started well, run `pspdb plugins confirm`; otherwise a later rollback goes back to the list from before all unconfirmed changes.

## Similar projects

- [PSPLink](https://github.com/pspdev/psplinkusb) (USB). Version [2.0](https://github.com/173210/psplink) also has a Wi-Fi netshell. It is the classic developer shell: file access, loading prx modules, module and thread lists, reset. It needs a USB cable, or the old 1.5 kernel for its Wi-Fi mode, and has no live view or button input.
- [psp-usb-capture](https://github.com/AfinaLoves/psp-usb-capture) (USB): screen and audio streaming from games. Its USB device driver (MIT) is the base of `plugin/kernel/usb.c`.
- [RemotePSP](https://github.com/noxxUY/RemotePSP) (Wi-Fi): streams the PSP screen to a PC, in the XMB and in games. It also uses a kernel plugin plus a network module. Its design was studied, but no code was taken; it has no license. It is view only: no buttons, files or commands.
- [PSP-Stream](https://github.com/k7vinilstorage/PSP-Stream) (Wi-Fi) works the other way round: the PC screen goes to the PSP, and the PSP's buttons go back to the PC.
- [RemoteJoyLite](https://github.com/PSP-Archive/RemoteJoyLite) and [RemoteJoy+](https://github.com/luqmana/RemoteJoyPlus) (USB): PSP screen on the PC and input from the PC.
- [pspurp-link](https://github.com/cosh03/pspurp-link) (USB): PSPLink-based, with remote input for automated tests.
- [vitacompanion](https://github.com/devnoname120/vitacompanion) (PS Vita, Wi-Fi): the same idea on the Vita, with FTP, a command port and input injection.

What pspdb adds is all of this over USB or Wi-Fi, in one plugin for current ARK CFW. It works in the XMB, in games and in the HOME menu. The PC tool is a single command meant for scripts. (Not to be confused with PSPDB, a homebrew catalog.)

## AI use

The code was written by AI (Claude) under the author's direction and tested on a real PSP.

## License

GPL-3.0. See [LICENSE](LICENSE); the MIT and BSD-3-Clause texts of the third-party parts are in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt). `plugin/kernel/usb.c` and `usb.h` are adapted from psp-usb-capture, Copyright (c) 2026 AfinaLoves, under the MIT license; its notice is kept in those files. `plugin/kernel/crash_asm.S` is adapted from PSPLink (psplinkusb), Copyright (c) 2005-2007 James F and others, under the BSD-3-Clause license; its notice and license text are kept in that file.

