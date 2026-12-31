# For games

[← pspdb README](../README.md)

Commands for playing with games: finding and changing values in memory, cheats, save backups, and recording and replaying the buttons.

## Memory scanner and cheats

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

## Recording the buttons

```
pspdb record start            # play on the PSP itself, then
pspdb record stop jump.txt    # save what was pressed (or `pspdb record jump.txt 10` for 10 seconds)
pspdb replay jump.txt         # the PSP plays it back; `pspdb replay stop` aborts
```

The PSP records and replays by itself, once per screen refresh, so the link does not affect the timing. The file is text, one state per line: `FRAMES BUTTONS [LX LY]` (59.94 frames a second, `-` for no button, stick 0..255), so it can be edited or written by hand; `replay` also works inside `pspdb script` and `pspdb test` scenarios. It replays in real time: a game that lags or draws random things will not do exactly the same.
