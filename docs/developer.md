# For developers

[← pspdb README](../README.md)

Commands for building and debugging your own programs: the program's own output, scripted testing, memory layout, a profiler, the live screen, and the plugin manager.

## Program output

`pspdb output` prints the running game's or homebrew's own `stdout` and `stderr` — its `printf` — captured from the moment the program starts. This is the program's own output; `pspdb log` is the plugin's own diagnostics.

```
pspdb output        # what the program has printed so far
pspdb output -f     # keep following it live until Ctrl+C
```

It works over USB and over Wi-Fi. The plugin points the kernel's stdout and stderr at a small ring buffer in its own memory (the same mechanism pspsdk and PSPLink use), so a homebrew's `printf` lands there without the program being changed, and nothing is taken from the program. Capturing costs nothing while the program prints nothing.

Only in a game or homebrew, never in the XMB (there is one kernel stdout per system, and the plugin leaves the XMB's alone). With PSPLink loaded its shell keeps the output — its stdout redirect wins, since it loads after the plugin — and `pspdb output` reports that nothing is captured.

Settings in `pspdb.ini`: `output_log=1` turns it on (the default), `output_kb=8` sets the ring size in KB (1..16). The last `output_kb` KB are kept; if more is printed between reads, `pspdb output` says how many bytes were dropped. A plugin older than 2.17 has no capture and `pspdb output` says so.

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

For a CI run against a real PSP (a self-hosted runner, started by hand) see [ci-psp.md](ci-psp.md).

`pspdb test scenario.txt --update` saves the reference pictures, each once the screen has not changed for 2 s (or after `within`); if your program reacts later than that, add a `sleep`, and look at the pictures before you trust them. `expect` takes `tolerance=16` (per colour channel), `max=0.5` (% of the pixels), `within=10` (seconds to keep trying), `ignore=x,y,w,h`. Every other line is a `pspdb` command. Results go to `test-out/scenario/` (`--out`): `result.json`, the same as a JUnit report in `junit.xml` (a test case per line of the scenario; CI services show it), and for a failed picture `*.actual.png` and `*.diff.png` (differences in red).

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

## Live view and video

```
pspdb view                    # live picture, half size (240 x 136, shown twice as large)
pspdb view full               # 480 x 272, slower
pspdb video run.mp4 30        # record 30 seconds; without a number, until Ctrl+C
pspdb video run.mp4 30 full
```

Both send only the 16 x 16 tiles of the screen that changed since the previous picture: a still screen costs almost nothing, a scene where everything moves costs as much as a screenshot. The PSP keeps a 2 KB table of tile checksums for this, not a second copy of the frame, so it works in games with little free memory. With a plugin older than 2.11, the PC tool falls back to whole frames.

`video` needs [ffmpeg](https://ffmpeg.org) in PATH. The file is always 480 x 272 at 30 frames a second in real time: a picture is repeated until the next one arrives, so how smooth it is depends on the link and on how much of the screen moves. There is no sound. If the PSP is away for a while (a game starting or quitting), the last picture stays and the recording goes on. In `view`, F9 starts and stops a recording to `shots/`.

## Plugin manager

```
pspdb plugins                              # list
pspdb plugins install myplugin.prx game    # copy into ms0:/SEPLUGINS/myplugin/ and turn on
pspdb plugins on myplugin                  # or off
pspdb plugins remove myplugin files        # drop the lines; `files`: delete the .prx too
pspdb plugins rollback                     # the list before the last change (or: rollback 3 from history)
pspdb plugins history                      # every replaced list, kept on the PC in plugins-history/
```

The last word of `install` says where the plugin loads: `vsh` (XMB), `umd` and `game` (games), `homebrew`, `pops` (PS1), `always` or a game ID; several, comma-separated. `install` also takes a folder with a single `.prx`; other files already on the PSP (settings) are left alone. A replaced or removed `.prx` is kept on the PC in `plugins-history/files/`. The history does not tell consoles apart: with more than one, check the list before calling `rollback` with a number.

**If the PSP does not boot after a change,** switch it off and on again. pspdb keeps the previous list next to the new one. On the first boot it waits for the XMB to run for about 20 seconds; if that does not happen, the second boot puts the previous list back and does not start the plugins below pspdb, so the PSP reaches the XMB. Restart it once more and the previous plugins work again. If the PSP froze on the second boot too (a plugin that hangs while loading into memory, or an ARK too old to hold the other plugins back), switch it off and on once more: the previous list is already in place. After that `pspdb plugins` reports the change was undone.

That does not help if:

- a plugin hangs before pspdb starts: ARK starts plugins in line order, so keep pspdb's `vsh` line above the others (`install` adds lines at the end, and the tool warns if a plugin sits before pspdb);
- pspdb itself is off, broken or too old;
- the XMB hangs later than those 20 seconds, or only in some menu;
- a `game` plugin hangs a game: the XMB loads then, so use `pspdb plugins rollback`;
- the plugin is in another list (in ARK's folder, or on a PSP Go's `ef0:`);
- power is lost at the very moment the list is being replaced: then `PLUGINS.TXT` may be missing altogether and no plugin starts, pspdb included. Put the card in a reader and rename `PLUGINS.TXT.pspdb-trying` to `PLUGINS.TXT`, or `PLUGINS.TXT.pspdb-prev` if that is not there.

Then switch the PSP on holding **R**: ARK's recovery menu opens, turn the plugin off there. The previous list is on the Memory Stick too, as `PLUGINS.TXT.pspdb-prev`.

If you switch the PSP off, restart it or open a PS1 game within the first 20 seconds of a good boot, the next boot undoes the change even though all was well; just make it again.

If ARK is set to launch its own launcher instead of the XMB, pspdb never sees a running XMB and cannot tell a change succeeded. When the PSP has booted fine, run `pspdb plugins confirm`; otherwise a later rollback puts back the list from before all the unconfirmed changes.
