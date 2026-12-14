# RemoteControl for PSP

Control a PSP over Wi-Fi from a PC, roughly like `adb` for Android. You get screenshots, button input, live view, file transfer, launching games and homebrew, reboot or power off, battery stats, and a list of loaded modules and threads.

It is made for setting up, testing and automating a PSP remotely, for example by a script or an AI agent. It is not meant for playing over the network.

Tested on a PSP 2000/3000 running 6.61 with ARK-5 (5.3.0) and cIPL, in the XMB, in UMD/ISO games and in homebrew.

*По-русски — ниже.*

## What it does

| adb | psp |
|---|---|
| `adb devices` | `psp ping`, `psp find` |
| `adb push / pull` | `psp put / get` (files or whole folders, verified after writing) |
| `adb shell ls / rm / mkdir` | `psp ls / rm / mkdir` |
| `adb exec-out screencap` | `psp shot` (XMB, games, HOME menu, save dialogs) |
| `scrcpy` | `psp view` (live picture in a window; keys pressed in the window go to the PSP) |
| `adb shell input` | `psp press / hold / stick / home` |
| `adb shell am start` | `psp run` (ISO/CSO or EBOOT.PBP) |
| `am force-stop` | `psp exit` (quit the game to the XMB) |
| `adb reboot` | `psp reboot xmb / cold / off` |
| `dumpsys battery` | `psp info`, `psp battery` (the plugin logs the battery every minute) |
| `logcat` | `psp log` |
| `ps` | `psp ps` (modules and threads) |
| — | `psp load x.prx [stop]` (load or unload a module without a reboot) |
| — | `psp screen off/on` (backlight off with Wi-Fi kept on; the PSP has no wake-on-LAN) |
| — | `psp plugins / settings` (switch ARK plugins and settings on or off) |

`psp` here means `python pc/psp.py` (or the `pc/psp` / `pc/psp.cmd` wrappers; put `pc/` on PATH to type just `psp`). Run `psp --help` for the full list.

## How it works

The plugin has two parts:

- `remotectrl.prx` is a kernel plugin that ARK loads in the XMB, in games and in homebrew. It hooks the controller driver (`sceCtrl`), so buttons sent from the PC reach games, the XMB and the HOME menu. It reads the frame on top of the screen, and it exports a small syscall library to the network part.
- `remotectrl_net.prx` is a user module. It connects to a saved Wi-Fi profile and serves one PC client on TCP port 5560. Screenshots are zlib-compressed. The PSP also answers a UDP `RCFIND` broadcast on port 5561.

In games, the network starts after a delay (`game_delay`), and only if enough memory is free (`min_memory_kb`). The TCP buffers are kept small so they fit into a game's small network memory pool. For homebrew, a small memory reserve is held at start and handed to the network later.

## Install

1. Get `RemoteControl-<version>.zip` from [Releases](../../releases), or build it yourself (see below).
2. Copy the `SEPLUGINS/RemoteControl/` folder to `ms0:/SEPLUGINS/RemoteControl/` on the Memory Stick.
3. Add these lines to `ms0:/SEPLUGINS/PLUGINS.TXT`:
   ```
   vsh, ms0:/SEPLUGINS/RemoteControl/remotectrl.prx, on
   umd, ms0:/SEPLUGINS/RemoteControl/remotectrl.prx, on
   homebrew, ms0:/SEPLUGINS/RemoteControl/remotectrl.prx, on
   ```
4. In `remotectrl.ini`, set `ssid=` to your Wi-Fi network. The network must already be saved on the PSP in Settings → Network Settings. If you leave `ssid=` empty, the first saved connection is used.
5. On the PSP, turn the WLAN switch on and turn auto-sleep off; otherwise Wi-Fi goes down.
6. Reboot into the XMB. The plugin answers after about 20 seconds.

**If the PSP does not boot,** hold R while powering on to open ARK's recovery menu, then turn the plugin off there.

The plugin writes its log to `ms0:/SEPLUGINS/RemoteControl/remotectrl.log`. The lines are marked `[k]` for the kernel part and `[n]` for the network part.

## PC tool

The PC tool needs Python 3.10 or newer, and only the standard library (Tk for `psp view`).

```
python pc/psp.py --ip 192.168.0.50 ping     # the address is remembered after the first connection
python pc/psp.py shot                       # -> shots/latest.png
python pc/psp.py press x
python pc/psp.py view
```

`pc/psp.cmd` (Windows) and `pc/psp` (Linux/macOS) are short wrappers.

The address comes from `--ip`, then the `PSP_IP` variable, then the last known address, then UDP discovery. On Windows, the firewall often drops the reply to a broadcast, so give the address once with `--ip`. A DHCP reservation for the PSP in your router keeps that address stable.

Settings in `remotectrl.ini`:

| Key | Meaning |
|---|---|
| `ssid`, `wifi` | which saved Wi-Fi connection to use |
| `games`, `game_delay`, `min_memory_kb`, `partition` | network in games |
| `homebrew`, `homebrew_delay`, `homebrew_reserve_kb`, `exclude` | network in homebrew |
| `battery_log` | seconds between lines of `battery.csv`; 0 turns the log off |
| `priority`, `net_priority` | thread priorities |

The PC tool always uses TCP 5560 and UDP 5561, so leave `port` at 5560.

## Build

You need [PSPDEV](https://pspdev.github.io); built with release v20261203, whose SDK has the ARK `systemctrl` headers and libraries.

```
PSPDEV=/path/to/pspdev ./build.sh          # -> dist/SEPLUGINS/RemoteControl/
PSPDEV=/path/to/pspdev ./build.sh clean    # run this after changing a header
```

On Windows, build from WSL. `tools/testprx` is a small test module for `psp load`.

## Known limits

- One PC client at a time.
- A large file sent while a game runs is slow: the game leaves little network memory.
- ARK does not open its VSH menu with SELECT alone while the PSP keeps Wi-Fi through DHCP; that is ARK's own check. Press **L+R+SELECT**, or set a static IP in the PSP's Wi-Fi profile.
- Only tested on PSP-2000/3000 with ARK-5. PS Vita (Adrenaline) and PSP Go are untested.

## Similar projects

None of these was used as code for this project.

- [PSPLink](https://github.com/pspdev/psplinkusb) (USB). Version [2.0](https://github.com/173210/psplink) also has a Wi-Fi netshell. It is the classic developer shell: file access, loading prx modules, module and thread lists, reset. It needs a USB cable, or the old 1.5 kernel for its Wi-Fi mode, and has no live view or button input.
- [RemoteJoyLite](https://github.com/PSP-Archive/RemoteJoyLite) and [RemoteJoy+](https://github.com/luqmana/RemoteJoyPlus) (USB): PSP screen on the PC and input from the PC.
- [pspurp-link](https://github.com/cosh03/pspurp-link) (USB): PSPLink-based, with remote input for automated tests.
- [psp-usb-capture](https://github.com/AfinaLoves/psp-usb-capture) (USB): screen and audio streaming from games.
- [vitacompanion](https://github.com/devnoname120/vitacompanion) (PS Vita, Wi-Fi): the same idea on the Vita, with FTP, a command port and input injection.

What RemoteControl adds is all of this over Wi-Fi, in one plugin for current ARK CFW. It works in the XMB, in games and in the HOME menu. The PC tool is a single command meant for scripts.

## License

GPL-3.0. See [LICENSE](LICENSE).

---

## По-русски

RemoteControl — плагин для PSP (ARK-5) и утилита для ПК: управление PSP по Wi-Fi, примерно как `adb` для Android. Умеет:
- скриншоты и живую картинку;
- нажатия кнопок, в том числе в меню HOME;
- работу с файлами;
- запуск ISO/CSO и EBOOT;
- перезагрузку и выключение;
- лог батареи;
- список модулей и потоков, загрузку своих .prx без перезагрузки.

Проверено на PSP 2000/3000, 6.61 ARK-5 (5.3.0) + cIPL.

**Установка:**
1. Скопируй папку `SEPLUGINS/RemoteControl/` из релиза на карту.
2. Добавь в `PLUGINS.TXT` три строки из раздела Install выше.
3. В `remotectrl.ini` укажи `ssid=` своей сети. Сеть должна быть сохранена на PSP.
4. Включи переключатель WLAN и выключи автосон.

На ПК:
```
python pc/psp.py --ip <адрес PSP> ping
```
Все команды показывает `psp --help`.

Если PSP не загружается, включи её с зажатой R: откроется меню восстановления ARK, там выключи плагин.
