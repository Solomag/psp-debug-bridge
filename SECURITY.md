# Security and safety

PSP Debug Bridge is a developer tool for a PSP you own, on a network and a cable you trust. **It has no login.**

- **Wi-Fi:** the plugin listens on TCP 5560 and answers UDP 5561 on whatever network the PSP is connected to. Anyone on that network can read and write files on the Memory Stick, press buttons, take screenshots, read the memory and write the user memory, start programs and load modules (code runs as kernel code). Use it only on a network you control; do not leave it on at a cafe, school or hotel network. There is no setting that turns Wi-Fi off in the XMB: if you do not want the port open, keep the plugin lines in `PLUGINS.TXT` set to `off` (or switch the PSP's WLAN switch off). In games and homebrew, `games=0` / `homebrew=0` in `pspdb.ini` keep the network off, and so does a PC on USB (`usb_skips_wifi=1`).
- **USB:** whoever holds the cable (or the PC it is plugged into) has the same power. Do not plug the PSP into a PC you do not trust while the plugin is on.
- **Flash is protected:** `put`, `copy`, `rm` and `mkdir` refuse the PSP's own flash and raw storage devices (`flash0:`, `flash1:`, `lflash`, `ipl:`, `msstor`, ...), from plugin 2.4.3 on. There is no setting to switch this off. Everything else on the Memory Stick can be overwritten or deleted, including `PLUGINS.TXT` and game saves: do not run `reboot` or `exit` while a game is saving.
- **A bad plugin line or a bad build can stop the PSP booting.** Recovery: hold R while powering on to get ARK's recovery menu and turn the plugin off, or remove the three `pspdb.prx` lines from `ms0:/SEPLUGINS/PLUGINS.TXT` from a PC. To uninstall: remove those lines and delete `ms0:/SEPLUGINS/pspdb/`.
- **Use at your own risk** (GPL-3.0, no warranty). Not affiliated with or endorsed by Sony.

Report a vulnerability: open a private security advisory on GitHub (Security tab of the repository), or an issue that does not include details if that is not possible.
