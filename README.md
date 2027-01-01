# PSP Debug Bridge (pspdb)

**English** | [Русский](README.ru.md)

Control a PSP from a PC over USB or Wi-Fi, roughly like `adb` for Android. You get screenshots, button input, live view, file transfer, launching games and homebrew, reboot or power off, battery stats, the running program's own `printf`, and a list of loaded modules and threads. Over USB the Memory Stick can also be switched to a USB drive on the PC and back with one command.

It is made for setting up, testing and automating a PSP remotely, for example by a script or an AI agent. It is not meant for playing over the network.

Tested on a PSP-3000 running 6.61 with ARK-5 (5.3.0) and cIPL, in the XMB, in UMD/ISO games and in homebrew.

Up to version 1.6 this project was called RemoteControl. To update from it, see [Updating from RemoteControl 1.x](docs/setup.md#updating-from-remotecontrol-1x).

![pspdb shot: the PSP's XMB, taken from the PC](docs/xmb-shot.png)

Version history: [CHANGELOG.md](CHANGELOG.md).

## Commands

pspdb's commands fall into three groups. `pspdb` here means `python pc/pspdb.py` (or the `pc/pspdb` / `pc/pspdb.cmd` wrappers; put `pc/` on PATH to type just `pspdb`). Run `pspdb --help` for the full list.

### Core — like `adb`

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
| `logcat` | `pspdb output` (the running program's own stdout/stderr; see [For developers](docs/developer.md#program-output)), and `pspdb log` (the plugin's own log) |
| `adb usb` / `adb tcpip` | `pspdb --usb ...` / `pspdb --wifi ...` (default: USB when the cable is in) |
| — | `pspdb usb storage` / `pspdb usb back` (Memory Stick as a USB drive on the PC, and back) |
| — | `pspdb screen off/on` (backlight off with the links kept up; the PSP has no wake-on-LAN) |
| — | `pspdb bright 0..3` / `pspdb bright 50%` (LCD brightness: a level like the PSP's own button, or a raw percentage) |
| — | `pspdb panel off/on` (power the LCD panel itself off, not just the backlight: nothing can burn in; the links stay up) |
| — | `pspdb fps` (frame rate of the game or the XMB) |
| — | `pspdb script file.txt` (run pspdb commands from a file, stop at the first error) |

### For developers → [docs/developer.md](docs/developer.md)

- `pspdb output` — the running program's own `printf`, live over USB or Wi-Fi, from the moment it starts
- `pspdb crash` — what the last crash was (cause, EPC, registers, module + offset); `pspdb symbolize app.elf` turns it into functions and source lines
- `pspdb test` — run a scenario, check the screen, get an exit code (for CI)
- `pspdb profile` — a sampling profiler: where a program spends its time
- `pspdb mem` / `peek` / `trace` / `modlog` — memory layout, raw dumps and allocation traces
- `pspdb load x.prx [stop]` — load or unload a module without a reboot
- `pspdb plugins` — install, switch and remove ARK plugins, with a way back; `pspdb settings` — ARK settings

### For games → [docs/games.md](docs/games.md)

- `pspdb scan` / `poke` / `freeze` / `cheat` — find a value in memory, change it, hold it, or make a CWCheat code
- `pspdb saves` — back up game saves and keep every version
- `pspdb record` / `replay` — record and play back button sequences

## How it works

Two parts: `pspdb.prx`, a kernel plugin ARK loads in the XMB, in games and in homebrew (buttons, screen and the USB device of its own), and `pspdb_net.prx`, a user module for Wi-Fi (TCP 5560, a UDP `RCFIND` broadcast on 5561). Both links speak the same protocol and run the same command code; one PC client each, and the PSP runs one command at a time.

The full story — USB versus Wi-Fi memory, sharing the network with a program that brings up its own, the network screens in the XMB, the crash log, the unattended watchdog and the call stack — is in [docs/how-it-works.md](docs/how-it-works.md).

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
6. For USB, see [USB setup](docs/setup.md#usb-setup).

**If the PSP does not boot,** hold R while powering on to open ARK's recovery menu, then turn the plugin off there. After a change made with `pspdb plugins`, first just switch the PSP off and on again: see [Plugin manager](docs/developer.md#plugin-manager).

The plugin writes its log to `ms0:/SEPLUGINS/pspdb/pspdb.log`. The lines are marked `[k]` for the kernel part and `[n]` for the network part. Past 32 KB the log starts over and the full one is kept as `pspdb.old.log`.

For the PC tool, the USB driver, Wi-Fi without a router, running alongside PSPLink and every `pspdb.ini` setting, see [docs/setup.md](docs/setup.md).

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
- With PSPLink, HOME does not leave it (leave with `pspdb exit` or pspsh's `exit`), and with a PSPLink older than 26 December 2026 a restarted usbhostfs_pc needs a cable replug on Windows (see [With PSPLink](docs/setup.md#with-psplink)).
- Under the debug link the PSP charges from USB only at about 70 % or lower (see [Charging](docs/setup.md#usb-setup)).
- With "USB Auto Connect" on, every cable plug in the XMB opens the XMB's "USB Connection" first; the debug link comes back once the cable is pulled and plugged in again, or once that screen is left.
- A large file sent over Wi-Fi while a game runs is slow: the game leaves little network memory.
- ARK does not open its VSH menu with SELECT alone while the PSP keeps Wi-Fi through DHCP; that is ARK's own check. Press **L+R+SELECT**, or set a static IP in the PSP's Wi-Fi profile.
- Only tested on a PSP-3000 with ARK-5. PS Vita (Adrenaline) and PSP Go are untested.
- **PSP Go and other models (written, not tested on a device).** `pspdb info` names the model (`model=`), a short ID of this PSP made from its Wi-Fi address (`id=`, the address itself is not shown) and the drive the plugin runs from (`root=`, with `ef_free_mb`/`ef_total_mb` on a PSP Go). On a PSP Go that keeps its plugins in the built-in storage, start the setup program from there (`ef0:/PSP/GAME/pspdb_setup/`): it writes the plugin and its `PLUGINS.TXT` lines to `ef0:`. The plugin then keeps its own files and the boot check of `PLUGINS.TXT` on `ef0:`, and `pspdb plugins`, `saves`, `settings`, `log`, `crash` and `battery` work on `ef0:` too. `pspdb usb storage` still offers the Memory Stick (M2) only. All of this was checked by tests on the PC; nobody has run it on a PSP Go yet.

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
