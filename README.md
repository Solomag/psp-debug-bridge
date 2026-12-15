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
| — | `psp fps` (frame rate of the game or the XMB) |
| — | `psp script file.txt` (run psp commands from a file, stop at the first error) |

`psp` here means `python pc/psp.py` (or the `pc/psp` / `pc/psp.cmd` wrappers; put `pc/` on PATH to type just `psp`). Run `psp --help` for the full list.

## How it works

The plugin has two parts:

- `remotectrl.prx` is a kernel plugin that ARK loads in the XMB, in games and in homebrew. It hooks the controller driver (`sceCtrl`), so buttons sent from the PC reach games, the XMB and the HOME menu. It reads the frame on top of the screen, and it exports a small syscall library to the network part.
- `remotectrl_net.prx` is a user module. It connects to a saved Wi-Fi profile and serves one PC client on TCP port 5560. Screenshots are zlib-compressed. The PSP also answers a UDP `RCFIND` broadcast on port 5561.

In games, the network starts after a delay (`game_delay`), and only if enough memory is free (`min_memory_kb`). The TCP buffers are kept small so they fit into a game's small network memory pool. For homebrew, a small memory reserve is held at start and handed to the network later.

Some programs bring up Wi-Fi themselves: web browsers, FTP servers, online games. If a game or homebrew has loaded the Wi-Fi (access point) library itself by the time the plugin starts, the plugin does not connect at all. It waits until the program has connected to an access point, then opens its own ports on that connection. It never initializes, connects or disconnects the program's network. `psp ping` then shows `net=shared`. When the program shuts its network down, the plugin lets go first: it hooks the program's term calls (`sceNetApctlTerm`, `sceNetInetTerm`, `sceNetTerm`), closes its sockets and stays out until the program brings the network up again. Without that, a program unloading its network modules under the plugin froze the PSP. Ad-hoc play is not supported; a game that only loads the ad-hoc library gets the plugin's own Wi-Fi as usual. The flip side: a program that loads the Wi-Fi library but never connects (an online mode you do not open) leaves the plugin without network until the program connects. Tested with a test program that brings Wi-Fi up and down (`tools/netcycle`) and with ARK's FTP server; browsers and online games were not tested.

The other way round works too (1.6). If the plugin brought its own Wi-Fi up first and a homebrew or game starts its network later (ARK's FTP server started from the launcher, a game's online mode), the plugin hands the network over. The program's request to load the network modules (`sceUtilityLoadModule`) is answered "loaded": the plugin's modules are already there, and the utility library would refuse to load them again. When the program initializes the network (`sceNetInit`), the plugin first closes its sockets and shuts its own Wi-Fi down, then the program connects itself and the plugin uses that connection (`net=shared`). The two never overlap: a second init does not fail on the PSP, it resets the network stack, and with the plugin's sockets open that switched the PSP off. When the program shuts the network down, the plugin closes its sockets first, as above, then brings its own Wi-Fi up again (and loads the network modules again if the program unloaded them). Tested with ARK's FTP server (started, used and stopped three times in a row, the plugin answering all the while) and with `tools/netcycle` started later than the plugin (folders `NETLATE` and `NETQUICK`, see the comment in its `main.c`); online and ad-hoc modes of games were not tested. Updating from 1.5 or earlier: `exclude` is empty by default now; if your `remotectrl.ini` still has `exclude=ARK_01234`, clear that line or ARK's launcher keeps running without the plugin.

`psp fps` looks at the frame buffer once per vertical blank (about 60 times a second) and counts how often it changes. A program that flips two buffers shows its real frame rate, up to 60. A still screen, or a program that draws into the shown buffer without flipping, shows 0.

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

## Example: testing a plugin

Each round of testing your own plugin is the same steps: copy the new build, turn it on, reboot, start a game, wait, press buttons, take a screenshot, then turn the plugin off again so the PSP is clean for the next round. Put those steps in a file and run it with `psp script`. A person can run it after every build, and so can a CI job or an AI agent.

Before the first run, add a line for your plugin to `PLUGINS.TXT` once (for example `game, ms0:/SEPLUGINS/myplugin.prx, off`). `psp plugins on/off` only switches lines that are already there.

`test_myplugin.txt`:

```
# new build, switched on
put build/myplugin.prx ms0:/SEPLUGINS/myplugin.prx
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
python pc/psp.py script test_myplugin.txt
```

Each line is one `psp` command without the `psp`. Text after `#` is a comment. `sleep N` pauses for N seconds. The script stops at the first command that fails and exits with code 1, so a CI job sees the failure. A line can carry its own `--ms`, for example `press x --ms 100`. The address comes from `psp --ip ... script`. Then look at the screenshot and the log, or let the agent look at them, and fix the plugin for the next round.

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

- [RemotePSP](https://github.com/noxxUY/RemotePSP) (Wi-Fi): streams the PSP screen to a PC, in the XMB and in games. It also uses a kernel plugin plus a network module. Its design was studied while making RemoteControl, but no code was taken; it has no license. It is view only: no buttons, files or commands.
- [PSP-Stream](https://github.com/k7vinilstorage/PSP-Stream) (Wi-Fi) works the other way round: the PC screen goes to the PSP, and the PSP's buttons go back to the PC. The PSP is a remote screen and gamepad for the PC.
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
- список модулей и потоков, загрузку своих .prx без перезагрузки;
- частоту кадров (`psp fps`) и сценарии из файла (`psp script`); пример проверки своего плагина — в разделе «Example: testing a plugin».

Если программа сама поднимает Wi-Fi (браузер, FTP, онлайн-игра), плагин не подключается сам: он ждёт её подключения и работает поверх него. Когда программа выключает сеть, плагин сперва закрывает свои соединения и ждёт, пока она не включит сеть снова. Ad-hoc не поддерживается. С 1.6 работает и наоборот: если сеть плагина уже поднята, а программа (FTP лаунчера ARK) поднимает свою позже, плагин отдаёт ей сеть — закрывает соединения и выключает свой Wi-Fi, — работает поверх её подключения, а после её выключения подключается снова. При обновлении с 1.5 очистите в `remotectrl.ini` строку `exclude=ARK_01234`.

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
