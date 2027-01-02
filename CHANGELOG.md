# Changelog

Full release notes are on the [Releases](../../releases) page. Updating: copy `SEPLUGINS/pspdb/` over the old one (keep your own `pspdb.ini`) and reboot the PSP; take `pc/` from the same release.

## 2.20.0
The battery log records the current. Update the plugin and `pc/`.
- `battery.csv` has a new last column, `current_ma`: the battery current in mA as the controller reports it (`scePowerGetBatteryElec`) — positive while charging, negative while the PSP draws from the battery. A replacement pack without a real coulomb counter may report a flat or voltage-derived value; a genuine pack tracks the real current. `pspdb battery` shows it.
- A `battery.csv` with the old columns becomes `battery.old.csv` on the first start (an earlier `battery.old.csv` is replaced; copy it off first if you want it).

## 2.19.0
The battery log records the remaining capacity. Update the plugin and `pc/`.
- `battery.csv` has a new last column, `remain_mah`: the remaining mAh as the battery's controller reports it. `pspdb battery` shows it.
- A `battery.csv` with the old columns becomes `battery.old.csv` on the first start (an earlier `battery.old.csv` is replaced; copy it off first if you want it).

## 2.18.0
Brightness and a real screen-off. Update both the plugin and `pc/`; an older plugin or tool simply reports the two new commands as unavailable.
- `pspdb bright LEVEL` sets the LCD brightness over the link — no more reaching for the physical button. A level `0`..`3` matches the PSP's own brightness button (mapped to `{24, 40, 72, 100}`, exactly as the `impose` module does; level 3 is normally only reachable on AC power), or `NN%` (e.g. `50%`) sets a raw 0..100 value for fine control.
- `brightness=` in `pspdb.ini` applies a brightness once when the plugin starts (a level `0`..`3`, or `NN%`); empty or `-1` leaves it as the system sets it. A physical button press or `pspdb bright` overrides it.
- `pspdb panel off` powers the LCD panel itself off — the matrix, not just the backlight that `pspdb screen off` drops — so a still image cannot burn in. The system keeps running and answering over Wi-Fi/USB; `pspdb panel on` brings it back. How: `sceDisplayDisable()` clears the display-enable flag and the driver drops the panel's power line (GPIO), and the backlight is taken to 0 for a fully dark, power-saving state.
- Both use the display driver's old NIDs (ARK maps them to 6.60), the same path as `pspdb screen`.

## 2.17.0
The running program's own output. Update both the plugin and `pc/`; with an older plugin or tool, nothing else changes.
- `pspdb output` prints the game's or homebrew's own `stdout`/`stderr` (its `printf`), captured from the moment the program starts — not the plugin's log (`pspdb log`), the program's own writing. `pspdb output -f` follows it live until Ctrl-C. Over Wi-Fi and over USB alike.
- How: a small kernel IO driver with `sceKernelStdoutReopen`/`StderrReopen` catches what the program prints (the same mechanism pspsdk and PSPLink use), into a bounded ring in the plugin's own memory — nothing is taken from the program, and nothing costs anything while it prints nothing. Only in a game or homebrew, never in the XMB. With PSPLink loaded its shell keeps the output and pspdb's ring stays empty.
- `pspdb.ini`: `output_log=1` (on by default) and `output_kb=8` (the ring, 1..16 KB). The last `output_kb` KB are kept; when more is printed between reads, `pspdb output` says how much was dropped.
- A PC tool older than 2.17 cannot ask for it; an older plugin answers that it has no capture.

## 2.16.1
USB robustness, from a study of Sony's reverse-engineered bus driver (uofw `usbbus`). The protocol on the wire is unchanged; Wi-Fi is untouched. Copy the plugin over the old one and reboot; `pc/` is unchanged but take it from the same release.
- A USB transfer interrupted mid-packet no longer risks a rare full console freeze. `sceUsbbdReqCancelAll` can report the driver is still finishing a packet and leave the request in its queue; the plugin now waits for the driver to let go before it reuses the request, instead of re-arming it into a self-referencing loop walked with interrupts disabled.
- The bus driver now appends the terminating zero-length packet itself (the request's `unkc` flag) when a transfer is an exact multiple of the packet size, so the plugin no longer splits off the last byte by hand.
- Measured on a PSP-3000, 16 MB over USB: unchanged from 2.16.0 (PEEK ~16 MB/s, `get` ~7.9, `put` ~5.9) — the ceiling for file transfer is the Memory Stick, not the USB link. These are reliability fixes, not a speed change.

## 2.16.0
Faster file transfer over Wi-Fi, with the protocol on the wire unchanged and USB untouched. Update both the plugin and `pc/`.
- A `get` chunk now leaves in one TCP segment — its 4-byte length and the data together — instead of two. With `TCP_NODELAY` that was two packets per block; now it is one burst.
- In the XMB the network pool default rises 64 → 128 KB (it falls back to 64 KB if the larger pool will not allocate) and the TCP socket buffers rise 8 → 16 KB, so a transfer does not stall on ACKs. A game keeps its small pool and buffers unchanged.
- `pspdb info` and `pspdb.log` report the network pool size, its high-water mark and the free space (`net_pool`, `net_pool_max`, `net_pool_free`).
- Measured on a PSP-3000 with a 4 MiB file: XMB `get` 279 → 476 KB/s (+71%), `put` 474 → 542; in a game `get` 272 → 451 (+66%), `put` 416 → 520.

## 2.15.0
PSP Go and other models, by code and tests: nobody has run this on anything but a PSP-3000 yet. Update both the plugin and `pc/`.
- `pspdb info` has four new lines: `model=` (PSP-1000, PSP-2000, PSP-3000, PSP Go, PSP-E1000) with `model_code=`, `id=` (12 hex digits that stay the same for one PSP; made from its Wi-Fi address, which itself is not shown) and `root=` (the drive the plugin runs from: `ms0:` or `ef0:`). On a PSP Go also `ef_free_mb` and `ef_total_mb`.
- A plugin started from `ef0:` (the built-in storage of a PSP Go) checks the `PLUGINS.TXT` of `ef0:` at boot, not the one on the Memory Stick.
- The setup program installs to the drive it was started from: from `ef0:/PSP/GAME/pspdb_setup/` it writes the plugin to `ef0:/SEPLUGINS/pspdb/` and its lines to `ef0:/SEPLUGINS/PLUGINS.TXT`.
- The PC tool follows `root=`: `plugins`, `saves`, `settings`, `log`, `crash`, `battery`, `symbolize` and the crash check of `pspdb test` use `ef0:` when the plugin runs from there. With an older plugin, and on every PSP with a Memory Stick, nothing changes.
- The setup program started from `ef0:` switches off pspdb lines that point at the other drive, so the plugin is never loaded twice.
- Not done: `pspdb usb storage` offers the Memory Stick only.

## 2.14.0
- `pspdb modlog [TEXT]`: the journal of started modules. `pspdb ps` shows what is loaded now; this lists every module started since pspdb itself, in the order they were started, with the time of each (seconds since the PSP's kernel started), its address, size and version, and marks the ones unloaded since. It answers "what did the game load, and when" without a trace running. The plugin keeps the last 96 in 5 KB of its own memory, always; `modlog save FILE.json` writes the same as JSON. A module that failed to load is not in it. Update both the plugin and `pc/`.

## 2.13.0
The Wi-Fi link can be limited. Update both the plugin and `pc/`; with neither setting nothing changes, and old and new versions of the plugin, the PC tool and the app work with each other.
- `allow=` in `pspdb.ini`: the only addresses that may connect over Wi-Fi (`192.168.0.10`, or `192.168.0.0/24`; up to 8 lines). Others are turned away and do not find the PSP by search. A line the plugin cannot read lets nobody in and is named in `pspdb.log`. A client that does not log in is dropped after 15 seconds.
- `password=` in `pspdb.ini`: a word every Wi-Fi client has to know (up to 63 bytes; plain Latin letters and digits are the safe choice, other letters only if the ini is saved as UTF-8). On the PC: `pspdb password WORD` (kept in `pspdb.json`), or the `PSPDB_PASSWORD` variable; the Android app (0.3.0) asks for it. The word is not sent over the network; nothing else is encrypted, see SECURITY.md. `ping` is still answered to everybody and shows `auth=1`. The USB link does not ask.
- `pspdb test` also writes `junit.xml` next to `result.json`: the same result as a JUnit report, a test case per line of the scenario, for CI services that show such reports.
- A PC tool or app older than this cannot use a PSP with `password=`: every command but `ping` is refused with error -23.

## 2.12.3
The rest of the fixes from the review. Update both the plugin and `pc/`.
- A changed `PLUGINS.TXT` was taken back at the next boot when the PSP was switched off, or put to sleep, in the first 20 seconds of a working XMB. The power switch now starts the check over at the next boot, as long as the XMB was drawing just then. A black or frozen screen that is switched off by hand still takes the old list back.
- `pspdb profile`: when the PC tool was killed during a measurement, up to 1 MB of kernel memory stayed taken until the next `profile`. The plugin frees it two minutes after the measurement should have ended with no profiler command since.
- A folder that fails to read half-way (a bad card) is reported at once, with the error code and the link kept; over USB it used to look like a 40 second timeout.
- A new file gets its name only when it is whole, like a file that replaces another since 2.12.2: a transfer that breaks leaves nothing under the name.
- The XMB's USB Connection in the middle of a transfer left a half-written `NAME.pspdb-new` on the card. It is removed with the next command over the same link after the card is back.

## 2.12.2
Fixes found in a review of the whole code. Update both the plugin and `pc/`.
- Sending a file over one that is already on the PSP (`put`, `copy`, `settings on|off`, `cheat --db`, and the same from older tools and the Android app) no longer empties the old file first. The new content goes to `NAME.pspdb-new` and takes the name once it is whole; a transfer that breaks leaves the old file as it was, and no half-written file where there was none. `rename` over an existing file moves the old one aside (`NAME.pspdb-old`) until the new one has the name. Replacing a file therefore needs free space for both copies.
- `put` of a big file over Wi-Fi no longer fails after 40 seconds: the time allowed grows with the size.
- `watchdog=1` now stays off in programs that write the PSP's flash (the system update, ARK's loader and cIPL installers, ChronoSwitch, Infinity, recovery and Despertar tools) and in programs of the `exclude` list: switching the PSP off in the middle of such a write could leave it unable to start.
- `pspdb.log` past 32 KB is kept as `pspdb.old.log` instead of being emptied.
- `pspdb.ini` was read only up to 4095 bytes (the shipped file with a few lines added comes close); now 8 KB, and a longer file is noted in the log.
- A changed `PLUGINS.TXT` whose previous list was empty could not be taken back after a failed boot.
- A folder that fails to read half-way (a bad card) no longer looks like a shorter folder to `ls`, `pull` and `saves`: the command fails.
- `get` of a file of 2 GB or more is refused instead of sending a broken size.
- `pspdb exit` no longer prints `ok` when nothing was sent; `home` and `trace start` return an error code when refused; `wait` looks for the PSP again when its address changed; `rm` takes names with `[` literally; a path too long for the plugin is refused on the PC with a clear message; `pspdb.json` and the scan file are written whole or not at all; a bad number in a command is a short message, not a traceback; `get` writes to a temporary name first; the keys of `view` work in any keyboard layout.
- A button press sent while a game reads the buttons could be seen as let go for an instant.
- The trace leaves alone a function whose second instruction is a jump.
- Setup program: the message after the first change was cut off at "Restart".
- On Linux and macOS `pspdb saves` did not find the copies of a save whose name was typed in another letter case.
- The tests run in CI.

## 2.12.1
- Fix: `pspdb view` stretched a short press to the end of the frame being sent. With slow frames (full size in a busy game) that made a long press of every tap: Shattered Pixel Dungeon, which drops a click held for 0.5 s, did not react. The release now goes before the next frame, and a tap shorter than a frame is no longer lost. Update `pc/`; the plugin only has a new version number.

## 2.12.0
- For a PSP left unattended: `watchdog=1` in `pspdb.ini` makes a hung PSP turn off and back on by itself (syscon's hardware watchdog and the clock alarm), also when a program takes the whole CPU for two minutes. `stay_awake=1` stops the automatic sleep, so the PSP stays on the network. Both are off by default. Tried on a PSP-3000, 6.61 ARK. Update the plugin.
- PSPLink: with `usbhostfs.prx` and `usbhostfs_pc` from a psplinkusb build of 26 December 2026 or later, usbhostfs_pc can be restarted without replugging the cable (README: With PSPLink). No change in pspdb itself.

## 2.11.1
- Fix: over Wi-Fi in a game, a long read (memory search, a big `peek`) could drop the connection when the game's network pool ran out; the plugin now waits for room and goes on. Update the plugin.

## 2.11.0
- Fix: with the plugin on, the XMB's RSS Channel kept loading for ever. Opening it now turns the plugin's network off (as if the plugin were off) until the XMB restarts; the USB link stays. Update the plugin.
- Several `ssid=` lines in `pspdb.ini` (up to 4): the saved networks are tried in order, so the same card works at the router, on a phone's hotspot or on a Linux access point. README: Without a router. Update the plugin.
- `pspdb view` is faster: it sends only the parts of the screen that changed (16 x 16 tiles). Half size on a PSP-3000, before and after: XMB over Wi-Fi 8.4 to 12 frames a second (full size 2.6 to 8), over USB 20 to 30 (full 6.6 to 12); Patapon 2 over Wi-Fi 2.8 to 13, over USB 3.5 to 20 (full 2.2 to 2.8 and 3.3 to 6). Update both the plugin and `pc/`; with an older plugin the tool works as before.
- When a game leaves no room for a whole frame, screenshots are read in bigger bands (fewer waits for the screen refresh), with the same memory.
- `pspdb video FILE [SECONDS] [full]`: record the screen to a video file through ffmpeg; in `view`, F9 does the same. No sound. New file `pc/pspvideo.py`.

## 2.10.0
- Fix: with the XMB's own "USB Connection" the plugin kept writing to the Memory Stick (`battery.csv` every minute, the log, file commands over Wi-Fi) while the PC had it as a drive; both writing at once can damage the card's file system. The plugin now stops as it does with `pspdb usb storage`, also with `usb=0`. Update the plugin.
- `pspdb saves`: game saves copied to the PC with their history, compared and put back. Only changed files are sent (the PSP computes the SHA-1), and an interrupted copy or restore never counts as a whole one. New files `pc/pspsaves.py`, `pc/pspfiles.py`; update both the plugin and `pc/`.
- `pspdb plugins install / remove / history / rollback / confirm`, besides the list and on/off. If the XMB does not come up after a change, the next boot puts the old `PLUGINS.TXT` back and starts no plugins below pspdb; what this does not catch is in the README. New file `pc/pspplugins.py`. Update both the plugin and `pc/`.
- `pspdb profile [SECONDS]`: a sampling profiler. The hottest functions of the running program (functions and lines with `--elf`, else module + offset), and a file for speedscope. A flat profile; callers only where they are certain. Tried in the XMB, a test program and Patapon 2 on a PSP-3000; costs 0.2 % at 1000 samples per second. New file `pc/pspprof.py`; update both the plugin and `pc/`.
- Memory scanner: `freeze` is now held by the plugin (every frame, 16 addresses, the PC stays free; `freeze off`), `float` values, `scan undo`, `scan list` shows current values, `cheat --db` adds the code to a CWCheat database. Tried in Patapon 2 on a PSP-3000; a scan file made by 2.9.0 has to be started again. Update both the plugin and `pc/`.
- Buttons sent from the PC are now also given to the controller driver, so a plugin that waits for its key through a driver callback sees them: `pspdb --ms 100 press home+r` opens TempAR (in its menu use short presses). HOME in a combination is pressed as a button; HOME alone still opens the HOME menu.
- `pspdb record` / `replay`: the PSP records the buttons and the stick and plays them back frame by frame, from an editable text file. New file `pc/pspmacro.py`; update both the plugin and `pc/`.

## 2.9.0
- `pspdb scan`: find a value in the game's memory by narrowing down (equal, changed, up, down...), with `poke`, `freeze` and `cheat` (CWCheat code). New file `pc/pspscan.py`; the plugin has a new command that writes user memory, so update both.

## 2.8.1
- Fix: a screenshot failed with PSPLink and `trace=1` (no kernel memory left for it). It now borrows user memory for the moment of the shot. Tried on a PSP-3000.

## 2.8.0
- Fix: in the XMB, Network Settings failed while pspdb held the Wi-Fi ("an internal error has occurred" on a scan, "not possible while connected"). pspdb now lets the Wi-Fi go when a system network screen opens and connects again when it closes; over Wi-Fi it does not answer in between. Tried on a PSP-3000.
- `pspdb test SCENARIO`: run a scenario on the PSP, compare screenshots with reference pictures (tolerance, ignored areas, `--update`), report a crash with its call stack, `result.json`, exit codes 0 passed / 1 failed / 2 crashed / 3 timeout / 4 could not start. New file `pc/psptest.py`.
- Fix: with `usb=1` the debug link held the USB port and the Camera app (Go!Cam) crashed. The link now steps aside before the camera's USB drivers (`sceUSB_Acc_Driver`, `sceUSBCam_Driver`, GPS) start, and stays aside while they are loaded (the XMB keeps them until a reboot); `ping` shows `usb=accessory`. Tried on a PSP-3000 with Go!Cam (the XMB's Camera opened twice). Over Wi-Fi nothing changes.
- `pspdb symbolize ELF [LOG]`: a crash (`pspdb crash`, or a saved crash.log; `-` = stdin) as a call stack with `function + offset` and, for an ELF built with `-g`, `file:line`: EPC, RA and the return addresses on the stack. `--json` for tools, `--all` for every crash. Offline, no gdb, PSPLink or binutils. New file `pc/pspsym.py`.
- The crash log now ends with up to 1 KB of the crashed thread's stack (`Stack ...` lines) and the load addresses of the modules it points into (`Module ...` lines).
- Fix: with `trace=1` PSPLink could not start (its main thread's stack did not fit in the kernel memory the trace buffer left), and pspdb then kept the USB port. With PSPLink the trace buffer now leaves 384 KB of kernel memory free, shrinking or going without if it must; if PSPLink starts after the recording did, the buffer is made smaller and the records start over. Without PSPLink it leaves 128 KB.
- When PSPLink is launched, pspdb waits up to 30 s for PSPLink's USB module instead of 5 s, and logs why if it never appears.
- PSPLink: the PC tool no longer assumes usbhostfs_pc's default base port. It reads `-b` from the running usbhostfs_pc, or takes `--port N` (the number given to `pspsh -p`). With several running, it uses the one whose channel port is open, or asks for `--port`.

## 2.7.0
- Memory inspection, for comparing a game's memory layout on the PSP with an emulator's:
  - `pspdb mem [all]`: the memory partitions and every memory block in them (UID, address, size, name), with the free gaps; `pspdb mem save FILE.json` adds the threads and modules.
  - `pspdb ps`: threads show their stack range, `gp` and entry address.
  - `pspdb peek ADDR LEN [FILE]`: read RAM, VRAM or the scratchpad.
  - `pspdb trace`: a log of partition allocations and frees (kernel and user side, so thread stacks and module memory too), thread, FPL, VPL, message pipe and TLS pool creation and deletion, module loads and starts, and utility module loads. With `trace=1` in `pspdb.ini` it records from the plugin's start, before the game's main module loads.
  - None of it allocates in the user partition: the trace buffer (`trace_kb`) is in kernel memory.

## 2.6.1
- Fix: without `pyusb` the PC tool stopped with an error instead of using Wi-Fi (also on Windows). `pspdb view` without Tk now prints a clear message.
- Checked on Linux (Ubuntu 24.04 in WSL) over Wi-Fi: ping, info, shot, get, put, ls, rm, press, battery. Linux USB and macOS are still untested.
- CI builds PSPLink's `usbhostfs_pc` and `pspsh` for Linux and macOS (workflow "PSPLink host tools"; unmodified psplinkusb, not tried against a PSP).

## 2.6.0
- The setup program now carries the plugin itself: one `EBOOT.PBP` is the whole install. X writes `pspdb.prx` and `pspdb_net.prx` to `ms0:/SEPLUGINS/pspdb/` (keeps an existing `pspdb.ini`), verifies them, then switches the plugin on in `PLUGINS.TXT`. A newer setup program updates the plugin.

## 2.5.1
- Fix: the setup program showed a black screen on PSP-3000 / ARK 6.61 (it now sets the frame buffer itself). The debug link's `shot` can now capture it too.

## 2.5.0
- **Setup program** `PSP/GAME/pspdb_setup` in the zip: switches the plugin on in `PLUGINS.TXT` (X) or off (triangle), switches an old RemoteControl 1.x off, keeps a backup copy. No hand editing needed.
- Plugin icon `ICON0.PNG` and the `.pspdx` file for the PSPDX catalog.

## 2.4.3
- The PC tool (`pc/`) is in the release zip. `SECURITY.md`, `THIRD-PARTY-NOTICES.txt`, a "Status: beta" section.
- `put`, `copy`, `rm`, `mkdir` refuse the PSP's own flash and raw devices (`flash0:`, `lflash`, `ipl:`, ...).
- The PC tool warns when its version and the plugin's differ.

## 2.4.2
- PSPLink with the fix from pspdev/psplinkusb#85 is recognised by its error code; older PSPLink as before.

## 2.4.1
- `usb_charge` removed: the PSP charges from USB by itself at about 70 % or lower.

## 2.4
- `pspdb info`: `battery_full_mah`, `battery_remain_mah` (the battery controller's figures).

## 2.3.1
- Games that leave too little memory (God of War: Ghost of Sparta): no half-started Wi-Fi, `net=no_memory`; USB and buttons still work.

## 2.3
- Works next to PSPLink over one USB cable (pspdb uses PSPLink's channel 7 through usbhostfs_pc, TCP 10007).

## 2.2
- The XMB's "USB Connection" no longer takes the USB port for good with "USB Auto Connect" on; `usb=` field in `ping`/`info`.

## 2.1
- Crash log (`pspdb crash`). Faster USB transfers (get 8-9 MB/s, put 6.5-7 MB/s). Release zip built by GitHub Actions.

## 2.0
- RemoteControl became PSP Debug Bridge (`pspdb`): USB link as well as Wi-Fi, `usb storage` switch, own USB driver.

## RemoteControl 1.x
- 1.6 share the network with programs that start Wi-Fi themselves (ARK's FTP); 1.5 `fps`, `script`; 1.4 `ps`, `view`, `load`; 1.3 `screen`, HOME menu; 1.2 `reboot`, `run`, `info`; 1.1 homebrew, `ls`, `rm`; 1.0 screenshot, buttons, files over Wi-Fi.
