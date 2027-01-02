"""PSP Debug Bridge (pspdb): drive a PSP from the PC through the pspdb plugin,
over USB (libusb/WinUSB) or Wi-Fi.

Usage (python -X utf8 pspdb.py ...). Commands fall into three groups:

Core, like adb:
  pspdb ping                    info from the PSP (mode, game, link, free memory)
  pspdb find                    find the PSP on the LAN (UDP broadcast)
  pspdb shot [file.png]         screenshot -> shots/latest.png (prints the path)
  pspdb press X [down ...]      short presses, one after another (default 300 ms; use --ms 100 in the XMB)
  pspdb press L+R               several buttons at once
  pspdb hold R 2000             hold for N ms
  pspdb stick 0 -1 500          analog stick x y (-1..1) for N ms (up = -1)
  pspdb home                    HOME menu (in a game; close it with pspdb press o)
  pspdb release                 release everything
  pspdb run PSP_PATH            start an EBOOT.PBP (homebrew) or .ISO/.CSO; answers again after the reboot
  pspdb exit                    quit the game to the XMB (plugin answers again after ~1.5 min)
  pspdb reboot [xmb|cold|off]   back to the XMB (default) / full reboot / power off
  pspdb wait [S]                wait until the plugin answers (after reboot/run), max S s (120)
  pspdb get PSP_PATH [file]     copy a file from the PSP (e.g. ms0:/SEPLUGINS/pspdb/pspdb.log)
  pspdb put file PSP_PATH       copy a file to the PSP (re-read and compared)
  pspdb put folder PSP_DIR      copy a whole folder (PSP_DIR is created; same-size files skipped)
  pspdb mkdir PSP_DIR           create a folder (and its parents)
  pspdb ls PSP_DIR              list a folder (D/F, size, name)
  pspdb rm PSP_PATH [...]       delete files or empty folders; a name may end in * (e.g. ms0:/*.H2W)
  pspdb info                    battery, clocks, firmware/ARK, free space
  pspdb battery [N]             battery log (plugin writes it every minute): last N lines,
                                drain rate; full log -> battery/battery.csv
  pspdb log [N]                 last N lines of the plugin's own log (default 40)
  pspdb output [-f]             the running game's or homebrew's own stdout/stderr (printf); -f keeps
                                following it live until Ctrl-C (needs output_log=1 in pspdb.ini)
  pspdb view [full] [N]         live picture in a window (half size frames; full = 480x272, slower);
                                keys held in the window are held on the PSP; N = quit after N frames;
                                F9 starts/stops recording to shots/ (needs ffmpeg)
  pspdb video FILE [S] [full]   record the screen to FILE (.mp4; needs ffmpeg) for S seconds or until
                                Ctrl+C; half size frames unless full. No sound
  pspdb fps [S]                 frame rate on the PSP, measured over S seconds (default 1, max 10)
  pspdb screen on|off           backlight on/off, links stay up (instead of sleep: no wake-on-LAN on PSP)
  pspdb bright LEVEL            LCD brightness: a level 0..3 as the PSP's own button (0 dim, 3 bright,
                                AC only), or NN% for a raw value (e.g. 50%); see brightness= in pspdb.ini
  pspdb panel off|on            power the LCD panel itself off/on (matrix, not just the backlight: nothing
                                can burn in), links stay up; the system keeps running and answering
  pspdb usb storage             XMB only: the Memory Stick becomes a USB drive on the PC
                                (the debug link is off meanwhile; file commands are refused)
  pspdb usb back                back to the debug link (goes over Wi-Fi; unplugging the cable works too)
  pspdb password [WORD|-]       the word asked by a PSP with password= in its pspdb.ini (Wi-Fi): remember it
                                on this PC (in pspdb.json, as plain text), - forgets it; without WORD: is one
                                set? The PSPDB_PASSWORD variable is used first
  pspdb script FILE             run pspdb commands from a file, one per line; # starts a comment;
                                stops at the first error. Also: sleep S (seconds, may be 0.5)

For developers (details: docs/developer.md):
  pspdb crash [all|clear]       crash log: the latest crash (cause, EPC, registers, module + offset),
                                all of them, or delete the log
  pspdb symbolize ELF [LOG]     crash log -> call stack with functions and source lines (ELF built with -g):
                                EPC, RA and the return addresses found on the stack, latest crash
                                (--all: every one). LOG = a saved crash.log, or - for stdin; without LOG
                                it is read from the PSP. --json: machine format. --module NAME: which
                                module the ELF is (found by itself otherwise). No gdb or PSPLink.
  pspdb test SCENARIO           run a scenario (script commands + expect REF.png / timeout / elf), compare
                                screenshots, print the call stack of a crash; exit code 0 passed, 1 failed,
                                2 crashed, 3 timeout, 4 could not start. --update saves the reference
                                pictures; --elf, --out, --timeout
  pspdb profile [SECONDS]       where the running program spends its time (default 5 s): the hottest functions,
                                and a file for speedscope.app. --elf app.elf names functions and lines
                                (else module + offset); --rate HZ (1000), --thread NAME, --out FILE, --json
  pspdb bench [N] [MIB] [GAP]   measure the link: latency of N round trips (default 30; GAP ms idle
                                between them, default 60) and up/down throughput of a MIB-sized
                                transfer (default 1; 0 skips a part). Use --wifi for the Wi-Fi baseline
  pspdb ps [m|t] [TEXT]         loaded modules (m) and threads (t); TEXT filters by name
  pspdb modlog [TEXT]           the modules started since pspdb was, in order, with the time of each and
                                the ones unloaded since (the last 96); modlog save FILE.json: the same as JSON
  pspdb mem [all]               memory partitions and the blocks in them (user and volatile memory;
                                all: every partition), free gaps between blocks
  pspdb mem save FILE.json      the partitions, blocks, threads (with stacks) and modules as JSON
  pspdb peek ADDR LEN [FILE]    read memory (hex dump, or saved to FILE)
  pspdb trace start [KB]        record allocations from now on (KB: buffer size in kernel memory)
  pspdb trace stop|status       stop recording / how many records, dropped, hooks
  pspdb trace [show] [FILE.json]  the records in order (and saved as JSON); trace=1 in pspdb.ini
                                records from the plugin's start, before the game loads
  pspdb load PSP_PATH.prx       load and start a .prx from the Memory Stick (no reboot)
  pspdb load PSP_PATH.prx stop  stop and unload it (only modules loaded with pspdb load)
  pspdb plugins [on|off NAME]   list ARK plugins, or switch the lines whose path contains NAME
  pspdb plugins install FILE.prx|FOLDER WHERE   copy a plugin to the PSP and switch it on (WHERE: vsh,game...);
                                also: remove NAME [files], history, rollback [VERSION], confirm. If the XMB
                                does not come up after a change, the next boot puts the old list back
  pspdb settings [on|off NAME]  the same for ARK settings (ARK_01234/SETTINGS.TXT)

For games (details: docs/games.md):
  pspdb record FILE SECONDS     record the buttons and the stick on the PSP (also: record start, then
                                record stop FILE); FILE is text: FRAMES BUTTONS [LX LY] per line
  pspdb replay FILE             play such a file back on the PSP, frame by frame (replay stop to abort)
  pspdb saves                   the saves on the PSP; saves backup [NAME ...]: copy the changed ones to the PC,
                                every version kept; also: history [NAME], diff NAME [A [B]],
                                restore NAME VERSION, repair
  pspdb scan new [8|16|32|float] [VALUE]  start looking for a value in user memory (all, or VALUE)
  pspdb scan eq|ne|gt|lt VALUE  keep the addresses whose value is now =, !=, >, < VALUE
                                (integers are unsigned; float: 100 means 99.5..100.5)
  pspdb scan changed|same       ... changed / did not change since the step before
  pspdb scan up|down [BY]       ... went up / down (by BY)
  pspdb scan undo               take back the last step (once)
  pspdb scan list [N]           the addresses left, with their values (default 20)
  pspdb poke ADDR VALUE [8|16|32|float]    write a value into user memory
  pspdb freeze ADDR VALUE [TYPE]  the PSP keeps writing it every frame (16 addresses at most),
                                until freeze off or the program ends; the PC is free meanwhile
  pspdb freeze off [ADDR]       stop (all of them, or one)
  pspdb freeze                  what is frozen
  pspdb cheat ADDR VALUE [TYPE] [NAME]  the same as a CWCheat code (needs no PSP)
  pspdb cheat ADDR VALUE TYPE NAME --db PATH  add it to a CWCheat database under the running
                                game's ID: PATH on the PSP (ms0:/...; PATH.bak keeps the original,
                                e.g. ms0:/SEPLUGINS/TempAR/CHEAT.DB) or a file on the PC
                                (scan keeps its state in pspdb-scan.bin in the current folder)

Options: --usb / --wifi / --psplink (default: USB if the PSP is plugged in, else
         PSPLink's usbhostfs_pc if it runs on this PC, else Wi-Fi),
         --ip A.B.C.D (else PSP_IP env, else last known address, else discovery),
         --host0 DIR (PSPLink: usbhostfs_pc's root folder, for fast put; else found by itself),
         --port N (PSPLink: usbhostfs_pc's base port, the number given to its -b and to
         pspsh -p; else read from the running usbhostfs_pc, else 10000),
         --ms N (press length, default 300).
USB needs: pip install pyusb libusb-package, and the WinUSB driver for
054C:01CE installed once with Zadig (Windows).
PSPLink: with PSPLink loaded on the PSP, the plugin uses its USB connection (channel 7:
TCP port base + 7 of usbhostfs_pc on this PC, 10007 by default; PSPDB_PSPLINK_PORT env
gives the whole port).
Buttons: x o s t (or cross circle square triangle, ✕ ○ □ △), l r start select,
         up down left right, home, note, screen, volup voldown.
"""
from __future__ import annotations

import argparse
import codecs
import hashlib
import hmac
import json
import os
import re
import shlex
import signal
import socket
import struct
import sys
import time
import zlib
from pathlib import Path
from typing import Iterator

TCP_PORT = 5560
UDP_PORT = 5561
REQ_MAGIC = 0x31435250
RESP_MAGIC = 0x31525250
CHUNKED = 0xFFFFFFFF
CHUNK_ERROR, LIST_ERRORS = 0xFFFFFFFF, 1     # rc_protocol.h: a LIST that failed halfway says so
CMD_PING, CMD_SHOT, CMD_INPUT, CMD_HOME, CMD_EXIT, CMD_GETFILE, CMD_PUTFILE = 1, 2, 3, 4, 5, 6, 7
CMD_DELETE, CMD_LIST, CMD_MKDIR, CMD_INFO, CMD_REBOOT, CMD_RUN, CMD_SCREEN = 8, 9, 10, 11, 12, 13, 14
CMD_PS, CMD_LOAD, CMD_PAD, CMD_FPS, CMD_USB, CMD_COPY, CMD_SYNC = 15, 16, 17, 18, 19, 20, 21
CMD_MEM, CMD_PEEK, CMD_TRACE, CMD_POKE, CMD_FREEZE, CMD_MACRO = 22, 23, 24, 25, 26, 27
CMD_DELTA = 28
CMD_AUTH = 48
CMD_MODLOG = 49
CMD_OUTPUT = 50
CMD_BRIGHT = 51
CMD_PANEL = 52
BRIGHT_LEVEL, BRIGHT_RAW = 0, 1          # rc_protocol.h: how `bright` reads its value
OUTPUT_OFF = -24
AUTH_HELLO, AUTH_PROOF, AUTH_NONE = 0, 1, 1
MACRO_STATUS, MACRO_RECORD, MACRO_STOP, MACRO_PLAY, MACRO_READ, MACRO_LOAD = 0, 1, 2, 3, 4, 5
MACRO_IDLE, MACRO_RECORDING, MACRO_PLAYING = 0, 1, 2
FREEZE_ADD, FREEZE_REMOVE, FREEZE_CLEAR, FREEZE_LIST = 0, 1, 2, 3
TRACE_STATUS, TRACE_START, TRACE_STOP, TRACE_READ = 0, 1, 2, 3
TRACE_REC = struct.Struct("<IIHBBiI4IiII32s")   # rc_trace_rec
TRACE_EVENTS = [None, "alloc_k", "free_k", "alloc_u", "free_u", "alloc_block", "free_block",
                "thread_create", "thread_delete", "thread_exit_delete", "fpl_create", "fpl_delete",
                "vpl_create", "vpl_delete", "msgpipe_create", "msgpipe_delete", "tlspl_create",
                "tlspl_delete", "module_load", "module_load_id", "module_unload", "module_start",
                "util_load", "util_unload"]
USB_LINK, USB_STORAGE = 0, 1
USB_ERRORS = {-1: "bad mode", -2: "storage mode works in the XMB only (quit the game first)",
              -3: "the plugin's USB is off (usb=0 in pspdb.ini, or it failed to start: see pspdb log)",
              -4: "no USB cable in the PSP",
              -5: "the XMB's USB Connection or the Camera app has the port: leave it on the PSP first",
              -6: "PSPLink has the USB port (pspdb uses its connection)"}
ERR_BUSY, ERR_STORAGE, ERR_PROTECTED, ERR_AUTH = -20, -21, -22, -23
PC_VERSION = "2.20.0"     # the plugin version this tool was released with (tools/package.sh checks it)
USB_VID, USB_PID = 0x054C, 0x01CE
USB_EP_IN, USB_EP_OUT, USB_PACKET = 0x81, 0x02, 64
USB_REQ_RESET, USB_RESET_ACK = 1, -30
USB_WRITE_PIECE = 64 * 1024
PSPLINK_BASE = 10000              # usbhostfs_pc's default base port (its -b); pspsh is on the base
PSPLINK_CHANNEL = 7               # usbhostfs_pc: channel N is TCP port base + N
PUT_ACK = -31
SLOW_WIFI = 50 * 1024             # bytes/s: the slowest upload over Wi-Fi a PUT still waits for
# PSPLink: the PSP keeps what the PC sends in a 4 KB buffer and drops what does not fit,
# so a file goes in windows, each acknowledged; this many bytes at most are unacknowledged
PUT_WINDOW, PUT_INFLIGHT = 1016, 3048
LOAD_START, LOAD_STOP = 0, 1
LOAD_ERRORS = {
    -2: "path empty or too long", -3: "an earlier load/stop is still running",
    -4: "already loaded (stop it first)", -5: "not loaded by pspdb load (only those can be stopped)",
    -6: "too many modules loaded with pspdb load (8)", -7: "module_start/stop still running after 10 s",
    # system codes: pspkerror.h
    0x80010002: "no such file", 0x800200D9: "not enough memory", 0x80020190: "not enough memory",
    0x8002012C: "link error", 0x8002012D: "not a valid module", 0x8002012E: "unknown module",
    0x8002012F: "no such file", 0x80020130: "file read error", 0x80020132: "wrong memory partition",
    0x80020133: "already started", 0x80020134: "not started", 0x80020135: "already stopped",
    0x80020136: "module cannot be stopped (module_stop refused or missing)", 0x80020137: "not stopped",
    0x80020138: "module cannot be unloaded", 0x80020139: "module can only be loaded once",
    0x8002013C: "a library the module needs is missing", 0x8002013E: "its library is in use",
    0x8002013F: "already stopping", 0x80020148: "unsupported PRX type",
}
REBOOT_MODES = {"xmb": 0, "cold": 1, "off": 2}
RUN_EBOOT, RUN_ISO = 0, 1
SETTINGS_TXT = "ms0:/PSP/SAVEDATA/ARK_01234/SETTINGS.TXT"  # ARK keeps it in its savedata
PLUGIN_LOG = "ms0:/SEPLUGINS/pspdb/pspdb.log"
BATTERY_CSV = "ms0:/SEPLUGINS/pspdb/battery.csv"
CRASH_LOG = "ms0:/SEPLUGINS/pspdb/crash.log"

HERE = Path(__file__).resolve().parent
STATE_FILE = HERE / "pspdb.json"
OLD_STATE_FILE = HERE / "psp.json"   # 1.x name
SHOTS = HERE.parent / "shots"

BUTTONS = {
    "select": 0x000001, "start": 0x000008,
    "up": 0x000010, "right": 0x000020, "down": 0x000040, "left": 0x000080,
    "l": 0x000100, "r": 0x000200,
    "t": 0x001000, "o": 0x002000, "x": 0x004000, "s": 0x008000,
    "home": 0x010000, "note": 0x800000, "screen": 0x400000,
    "volup": 0x100000, "voldown": 0x200000,
}
ALIASES = {
    "triangle": "t", "△": "t", "tri": "t",
    "circle": "o", "○": "o", "◯": "o",
    "cross": "x", "✕": "x", "×": "x", "✖": "x",
    "square": "s", "□": "s", "sq": "s",
    "ltrigger": "l", "rtrigger": "r", "sel": "select",
    "u": "up", "d": "down",
}


class PspError(Exception):
    pass


STORAGE_TEXT = ("the Memory Stick is the PC's now (USB storage mode): `pspdb usb back` first, "
                "or leave USB Connection on the PSP")


class StorageMode(PspError):
    """Refused: the Memory Stick is the PC's (not worth retrying)."""


def parse_buttons(spec: str) -> int:
    mask = 0
    for part in spec.replace(",", "+").split("+"):
        p = part.strip().lower()
        if not p:
            continue
        p = ALIASES.get(p, p)
        if p not in BUTTONS:
            raise PspError(f"unknown button: {part!r} (known: {', '.join(BUTTONS)})")
        mask |= BUTTONS[p]
    return mask


# ---------------------------------------------------------------- address

def load_state() -> dict:
    for path in (STATE_FILE, OLD_STATE_FILE):
        try:
            st = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        if isinstance(st, dict):
            return st
    return {}


def password() -> str:
    """The word for a PSP with password= in its ini: the environment first, then `pspdb password`."""
    return (os.environ.get("PSPDB_PASSWORD") or str(load_state().get("password") or "")).strip(" \t")   # as the PSP reads its ini


def save_state(key: str, value: object) -> None:
    st = load_state()
    if st.get(key) != value:
        if value is None:
            st.pop(key, None)
        else:
            st[key] = value
        # renamed into place: another pspdb never reads half a file
        tmp = STATE_FILE.with_name(f"{STATE_FILE.name}.{os.getpid()}.tmp")
        try:
            tmp.write_text(json.dumps(st), encoding="utf-8")
            os.replace(tmp, STATE_FILE)
        except OSError:
            try:
                tmp.unlink()
            except OSError:
                pass


def save_ip(ip: str) -> None:
    save_state("ip", ip)


def broadcast_addrs() -> list[str]:
    """255.255.255.255 plus x.y.z.255 for each local IPv4 (Windows sends the
    global broadcast out of one interface only)."""
    out = ["255.255.255.255"]
    try:
        for ip in socket.gethostbyname_ex(socket.gethostname())[2]:
            if not ip.startswith("127."):
                out.append(ip.rsplit(".", 1)[0] + ".255")
    except OSError:
        pass
    return out


def discover(timeout: float = 3.0) -> list[tuple[str, str]]:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.settimeout(0.5)
    found: dict[str, str] = {}
    end = time.monotonic() + timeout
    try:
        while time.monotonic() < end and not found:
            for dst in broadcast_addrs():
                try:
                    s.sendto(b"RCFIND", (dst, UDP_PORT))
                except OSError:
                    pass
            t_end = time.monotonic() + 0.7
            while time.monotonic() < t_end:
                try:
                    data, (ip, _) = s.recvfrom(512)
                except socket.timeout:
                    break
                except OSError:
                    break
                found[ip] = data.decode("utf-8", "replace")
    finally:
        s.close()
    return list(found.items())


# ---------------------------------------------------------------- links

class TcpLink:
    """Wi-Fi: one TCP connection to the plugin's server."""
    kind = "wifi"
    idle_limit = 25.0   # the PSP drops a client after 30 s without a request

    def __init__(self, ip: str):
        s = socket.create_connection((ip, TCP_PORT), timeout=6)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.settimeout(40)
        self.sock = s

    def send(self, data: bytes) -> None:
        self.sock.sendall(data)

    def recv(self, n: int) -> bytes:
        buf = bytearray()
        while len(buf) < n:
            part = self.sock.recv(n - len(buf))
            if not part:
                raise PspError("connection closed by PSP")
            buf += part
        return bytes(buf)

    def close(self) -> None:
        self.sock.close()


def windows_has_process(prefix: str) -> bool:
    """A quick look for a program by name (milliseconds; asking PowerShell takes over a
    second). True when the list cannot be read: then PowerShell is asked anyway."""
    try:
        import ctypes
        from ctypes import wintypes

        class Entry(ctypes.Structure):
            _fields_ = [("dwSize", wintypes.DWORD), ("cntUsage", wintypes.DWORD),
                        ("th32ProcessID", wintypes.DWORD), ("th32DefaultHeapID", ctypes.c_size_t),
                        ("th32ModuleID", wintypes.DWORD), ("cntThreads", wintypes.DWORD),
                        ("th32ParentProcessID", wintypes.DWORD), ("pcPriClassBase", wintypes.LONG),
                        ("dwFlags", wintypes.DWORD), ("szExeFile", wintypes.WCHAR * 260)]

        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
        k32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
        for name in ("Process32FirstW", "Process32NextW"):
            getattr(k32, name).argtypes = [wintypes.HANDLE, ctypes.POINTER(Entry)]
        k32.CloseHandle.argtypes = [wintypes.HANDLE]
        snap = k32.CreateToolhelp32Snapshot(2, 0)        # TH32CS_SNAPPROCESS
        if snap == wintypes.HANDLE(-1).value:
            return True
        try:
            e = Entry()
            e.dwSize = ctypes.sizeof(e)
            ok = k32.Process32FirstW(snap, ctypes.byref(e))
            if not ok:
                return True
            while ok:
                if e.szExeFile.lower().startswith(prefix):
                    return True
                ok = k32.Process32NextW(snap, ctypes.byref(e))
            return False
        finally:
            k32.CloseHandle(snap)
    except (ImportError, OSError, AttributeError, ValueError):
        return True


def usbhostfs_processes() -> list[tuple[str, list[str]]]:
    """The running usbhostfs_pc programs on this PC: (executable, arguments)."""
    out: list[tuple[str, list[str]]] = []
    try:
        import subprocess
        if os.name == "nt":
            if not windows_has_process("usbhostfs_pc"):
                return out
            r = subprocess.run(["powershell", "-NoProfile", "-Command",
                                "Get-CimInstance Win32_Process -Filter \"Name like 'usbhostfs_pc%'\" | "
                                "ForEach-Object { $_.ExecutablePath + '|' + $_.CommandLine }"],
                               capture_output=True, text=True, timeout=10)
            for line in r.stdout.splitlines():
                exe, _, cmdline = line.partition("|")
                try:
                    args = shlex.split(cmdline, posix=False)[1:]
                except ValueError:              # an unbalanced quote
                    args = cmdline.split()[1:]
                out.append((exe, [a.strip('"') for a in args]))
        elif os.path.isdir("/proc"):
            for d in os.listdir("/proc"):
                if not d.isdigit():
                    continue
                try:
                    with open(f"/proc/{d}/cmdline", "rb") as f:
                        argv = [a.decode(errors="replace") for a in f.read().split(b"\0") if a]
                except OSError:
                    continue
                if argv and os.path.basename(argv[0]).startswith("usbhostfs_pc"):
                    out.append((argv[0], argv[1:]))
        else:
            r = subprocess.run(["ps", "-axo", "args="], capture_output=True, text=True, timeout=10)
            for line in r.stdout.splitlines():
                argv = line.split()
                if argv and os.path.basename(argv[0]).startswith("usbhostfs_pc"):
                    out.append((argv[0], argv[1:]))
    except (OSError, ValueError):
        pass
    return out


def usbhostfs_base(args: list[str]) -> int:
    """usbhostfs_pc's base port from its arguments (-b N or -bN)."""
    for i, a in enumerate(args):
        v = a[2:] if a.startswith("-b") else ""
        if a == "-b" and i + 1 < len(args):
            v = args[i + 1]
        if v.isdigit():
            return int(v)
    return PSPLINK_BASE


_psplink_port: int | None = None


def psplink_port() -> int:
    """Our channel's TCP port: PSPDB_PSPLINK_PORT, else --port's base (PSPDB_PSPLINK_BASE),
    else the base of the one running usbhostfs_pc (of several, the one whose channel port
    is open), else the default base."""
    global _psplink_port
    if _psplink_port is not None:
        return _psplink_port
    for env, add in (("PSPDB_PSPLINK_PORT", 0), ("PSPDB_PSPLINK_BASE", PSPLINK_CHANNEL)):
        v = os.environ.get(env)
        if v:
            try:
                _psplink_port = int(v) + add
                return _psplink_port
            except ValueError:
                raise PspError(f"{env}={v} is not a port number")
    bases = sorted({usbhostfs_base(args) for _, args in usbhostfs_processes()})
    if len(bases) > 1:
        bases = [b for b in bases if port_open(b + PSPLINK_CHANNEL)]
        if len(bases) > 1:
            raise PspError("several usbhostfs_pc run (base ports " + ", ".join(map(str, bases)) +
                           "): say which PSP with --port N (the number given to pspsh -p)")
    if not bases:       # none runs yet: the default for now, look again next time
        return PSPLINK_BASE + PSPLINK_CHANNEL
    _psplink_port = bases[0] + PSPLINK_CHANNEL
    return _psplink_port


def port_open(port: int) -> bool:
    try:
        socket.create_connection(("127.0.0.1", port), timeout=0.5).close()
        return True
    except OSError:
        return False


def psplink_up() -> bool:
    """usbhostfs_pc (PSPLink's PC side) listens on our channel's port."""
    return port_open(psplink_port())


class PspLinkLink:
    """PSPLink loaded on the PSP: the plugin's stream goes through one of PSPLink's
    channels; usbhostfs_pc on this PC serves it as a TCP port on localhost."""
    kind = "psplink"
    idle_limit = None

    def __init__(self, sync_s: float = 30.0):
        port = psplink_port()
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=2)
        except OSError as e:
            raise PspError(f"PSPLink's usbhostfs_pc does not listen on port {port} ({e}): is it running? "
                           "(--port N: its base port, the number given to pspsh -p)")
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock = s
        self.buf = bytearray()
        try:
            self._sync(sync_s)
        except BaseException:
            self.close()
            raise

    def _sync(self, limit: float) -> None:
        """The channel outlives a PC tool, and the PSP may still be finishing what a
        killed one asked. Send SYNC (again every 2 s: one may be lost while the PSP
        catches up) and skip everything up to the ack of the last one sent."""
        base = int.from_bytes(os.urandom(4), "little") & 0x7FFF0000
        got = bytearray()
        end = time.monotonic() + limit
        attempt = 0
        ack = b""
        while time.monotonic() < end:
            attempt += 1
            session = base | attempt
            self.sock.sendall(struct.pack("<5I", REQ_MAGIC, CMD_SYNC, session, 0, 0))
            ack = struct.pack("<IiI", RESP_MAGIC, USB_RESET_ACK, session)
            t = time.monotonic() + 2
            while time.monotonic() < min(t, end):
                self.sock.settimeout(max(0.05, min(t, end) - time.monotonic()))
                try:
                    part = self.sock.recv(65536)
                except socket.timeout:
                    break
                if not part:
                    raise PspError("usbhostfs_pc closed the connection")
                got += part
                i = got.find(ack)
                if i >= 0:
                    self.buf = got[i + len(ack):]
                    self.sock.settimeout(40)
                    return
                del got[:max(0, len(got) - len(ack))]   # keep a possible partial ack
        raise PspError(f"the PSP does not answer on PSPLink's channel (TCP port {psplink_port()}) in {limit:.0f} s: "
                       "is the pspdb plugin loaded, PSPLink connected (usbhostfs_pc says 'Connected to device')?")

    def send(self, data: bytes) -> None:
        self.sock.sendall(data)

    def recv(self, n: int) -> bytes:
        while len(self.buf) < n:
            try:
                part = self.sock.recv(65536)
            except socket.timeout:
                raise PspError("no answer from the PSP over PSPLink in 40 s")
            if not part:
                raise PspError("usbhostfs_pc closed the connection")
            self.buf += part
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out

    def close(self) -> None:
        self.sock.close()


def host0_candidates() -> Iterator[Path]:
    """Folders usbhostfs_pc may serve as host0:, best guess first (the rest only looked
    up if the caller asks for more)."""
    seen: set[str] = set()

    def fresh(d: Path) -> bool:
        k = str(d).lower()
        if k in seen or not d.is_dir():
            return False
        seen.add(k)
        return True

    st = load_state().get("host0")
    if isinstance(st, str) and fresh(Path(st)):
        yield Path(st)
    out: list[Path] = []
    if os.name == "nt":
        # its command line: usbhostfs_pc [options] [rootdir0 ...]; a relative root is not resolvable.
        # The Windows build is a Cygwin program: its roots are /cygdrive/e/... (E:/... does not work)
        def win_path(a: str) -> str:
            m = re.match(r"^/cygdrive/([a-zA-Z])(/.*)?$", a)
            return f"{m.group(1)}:{m.group(2) or '/'}" if m else a

        for exe, args in usbhostfs_processes():
            roots = [win_path(a) for a in args if not a.startswith("-")]
            roots = [a for a in roots if Path(a).is_absolute()]
            out += [Path(x) for x in roots[:1]]
            if exe:
                out.append(Path(exe).parent)
    out.append(Path.cwd())
    for d in out:
        if fresh(d):
            yield d


class UsbUnavailable(Exception):
    """No USB link: the reason, for the error message (or a quiet fall back to Wi-Fi)."""

    def __init__(self, msg: str, plugged: bool = False):
        super().__init__(msg)
        self.plugged = plugged   # the PSP is on the cable, but we cannot use it


def _usb_backend():
    try:
        import usb.core  # noqa: F401
    except ImportError:
        raise UsbUnavailable("USB needs pyusb: pip install pyusb libusb-package")
    try:
        import libusb_package
        return libusb_package.get_libusb1_backend()
    except ImportError:
        return None          # pyusb finds a libusb-1.0 of its own (or says it cannot)


def usb_present() -> bool:
    """The pspdb USB device is on the bus (driver or not)."""
    try:
        import usb.core
        return usb.core.find(idVendor=USB_VID, idProduct=USB_PID, backend=_usb_backend()) is not None
    except Exception:
        return False


class UsbLink:
    """USB: the plugin's own device, bulk OUT 0x02 / IN 0x81 (one stream each way)."""
    kind = "usb"
    idle_limit = None

    def __init__(self) -> None:
        try:
            import usb.core
            import usb.util
        except ImportError:
            raise UsbUnavailable("USB needs pyusb: pip install pyusb libusb-package")
        try:
            dev = usb.core.find(idVendor=USB_VID, idProduct=USB_PID, backend=_usb_backend())
        except usb.core.NoBackendError:
            raise UsbUnavailable("no libusb found: pip install libusb-package")
        if dev is None:
            raise UsbUnavailable("PSP not found on USB (cable in? pspdb plugin loaded? usb=1 in pspdb.ini? "
                                 "'pspdb --wifi ping' shows who has the PSP's USB port: usb=...)")
        try:
            # Windows (WinUSB) and Linux configure the device themselves; a SET_CONFIGURATION
            # on every run would make the PSP drop and re-arm its endpoints (a reconnect)
            try:
                configured = dev.get_active_configuration() is not None
            except usb.core.USBError:
                configured = False
            if not configured:
                dev.set_configuration()
            usb.util.claim_interface(dev, 0)
        except (NotImplementedError, usb.core.USBError, ValueError) as e:
            raise UsbUnavailable(
                f"the PSP is on USB but cannot be opened ({e}). Install the WinUSB driver for "
                f"{USB_VID:04X}:{USB_PID:04X} with Zadig (Options, List All Devices, pick that USB ID): https://zadig.akeo.ie", plugged=True)
        self.dev = dev
        self.usb = usb
        self.buf = bytearray()
        try:
            self._new_session()
        except BaseException:
            self.close()
            raise

    def _new_session(self) -> None:
        """The USB stream outlives a PC tool: one killed halfway may have left a
        request or a reply half done. Ask the PSP to drop all that (a vendor
        request), then skip what it still sends up to its acknowledgement."""
        usb = self.usb
        session = int.from_bytes(os.urandom(2), "little") or 1
        try:
            self.dev.ctrl_transfer(0x41, USB_REQ_RESET, session, 0, None, timeout=2000)
        except usb.core.USBError as e:
            raise PspError(f"the PSP does not take a new USB session ({e}); plug the cable in again")
        # the ack carries our session number: one left over from an earlier run is skipped
        ack = struct.pack("<IiI", RESP_MAGIC, USB_RESET_ACK, session)
        got = bytearray()
        end = time.monotonic() + 8      # a button hold or a file write may finish first
        while time.monotonic() < end:
            try:
                got += bytes(self.dev.read(USB_EP_IN, 65536, timeout=500))
            except usb.core.USBTimeoutError:
                continue
            except usb.core.USBError as e:
                raise PspError(f"USB read failed: {e}")
            i = got.find(ack)
            if i >= 0:
                self.buf = got[i + len(ack):]
                return
        raise PspError("the PSP does not answer on USB (no reply to a new session in 8 s)")

    def send(self, data: bytes) -> None:
        # no transfer may end on a 64-byte boundary (that would need a zero-length packet):
        # the last byte goes on its own
        if len(data) % USB_PACKET == 0:
            self._write(data[:-1])
            data = data[-1:]
        self._write(data)

    def _write(self, data: bytes) -> None:
        # in pieces: the timeout is per transfer, and a big file goes at the Memory Stick's pace
        pos = 0
        while pos < len(data):
            try:
                pos += self.dev.write(USB_EP_OUT, data[pos:pos + USB_WRITE_PIECE], timeout=10000)
            except self.usb.core.USBError as e:
                raise PspError(f"USB write failed: {e}")

    def recv(self, n: int) -> bytes:
        while len(self.buf) < n:
            try:
                part = self.dev.read(USB_EP_IN, 65536, timeout=40000)
            except self.usb.core.USBTimeoutError:
                raise PspError("no answer from the PSP over USB in 40 s")
            except self.usb.core.USBError as e:
                raise PspError(f"USB read failed: {e}")
            self.buf += bytes(part)
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out

    def close(self) -> None:
        try:
            self.usb.util.dispose_resources(self.dev)
        except Exception:
            pass


# ---------------------------------------------------------------- connection

class Psp:
    db: str | None = None          # cheat --db
    def __init__(self, ip: str | None, link: str = "auto"):
        self._root: str | None = None
        self.explicit = ip or os.environ.get("PSP_IP")
        self.ip = self.explicit or load_state().get("ip")
        self.want = "wifi" if ip and link == "auto" else link   # --ip alone means Wi-Fi
        self.link: TcpLink | UsbLink | PspLinkLink | None = None
        self.host0: Path | None = None       # PSPLink: usbhostfs_pc's root, once found
        self.host0_tried = False
        self.last_io = 0.0
        # when reboot/run/exit was sent (wall clock: `pspdb wait` is often a run of its own)
        left = load_state().get("left_at")
        self.left_at: float | None = left if isinstance(left, (int, float)) and 0 <= time.time() - left < 60 else None
        self.warned = False

    def connect(self) -> None:
        if self.want == "psplink":
            self.link = PspLinkLink()
            return
        if self.want in ("usb", "auto"):
            try:
                self.link = UsbLink()
                return
            except UsbUnavailable as e:
                if self.want == "usb":
                    raise PspError(str(e))
                if e.plugged and not self.warned:
                    print(f"note: {e}; using Wi-Fi", file=sys.stderr)
                    self.warned = True
        if self.want == "auto" and psplink_up():
            # our own device is not on the bus, PSPLink's PC side runs: the plugin may be on its channel
            try:
                self.link = PspLinkLink(sync_s=4)
                return
            except PspError as e:
                if not self.warned:
                    print(f"note: {e}; using Wi-Fi", file=sys.stderr)
                    self.warned = True
        self.link = self._connect_tcp()
        self.last_io = time.monotonic()     # new: not the idle link that request() would drop
        self._login()

    def _login(self) -> None:
        """Wi-Fi: prove to a PSP with password= that we know the word (it is not sent itself)."""
        word = password()
        if not word:
            return                  # a PSP that wants one says so at the first command
        st, nonce = self.request(CMD_AUTH, AUTH_HELLO)
        if st != 0 or len(nonce) != 16:
            return                  # no password on the PSP (AUTH_NONE), or a plugin before 2.13 (-1)
        proof = hmac.new(word.encode("utf-8"), nonce, hashlib.sha1).digest()
        try:
            st, _ = self.request(CMD_AUTH, AUTH_PROOF, len(proof), extra=proof)
        except PspError as e:
            if getattr(e, "refused", False):
                raise
            raise PspError("the PSP closed the connection at the password")
        if st < 0:
            self.close()
            raise PspError(f"login failed on the PSP: {st}")

    def _connect_tcp(self) -> TcpLink:
        last: Exception | None = None
        if not self.ip:
            hits = discover()
            if not hits:
                raise PspError("PSP not found on USB or on the LAN (UDP broadcast); pass --ip or set PSP_IP"
                               if self.want == "auto" else
                               "PSP not found on the LAN (UDP broadcast); pass --ip or set PSP_IP")
            self.ip = hits[0][0]
        for attempt in range(4):
            try:
                link = TcpLink(self.ip)
                save_ip(self.ip)
                return link
            except OSError as e:
                last = e
                if attempt == 1 and not self.explicit:
                    hits = discover()
                    if hits:
                        self.ip = hits[0][0]
                time.sleep(1)
        raise PspError(f"no connection to PSP {self.ip}:{TCP_PORT}: {last}. "
                       "Is the PSP on, Wi-Fi switch on, auto-sleep off, plugin loaded?"
                       + (" (and not on USB)" if self.want == "auto" else ""))

    def close(self) -> None:
        if self.link:
            self.link.close()
            self.link = None

    def _recv(self, n: int) -> bytes:
        assert self.link
        return self.link.recv(n)

    def request(self, cmd: int, a: int = 0, b: int = 0, c: int = 0, extra: bytes = b"") -> tuple[int, bytes]:
        # Wi-Fi: the PSP drops a client after 30 s without a request (e.g. a long sleep in a script)
        if self.link and self.link.idle_limit and time.monotonic() - self.last_io > self.link.idle_limit:
            self.close()
        if not self.link:
            self.connect()
        link = self.link
        assert link
        # Windows: sendall returns before the bytes are gone, so the reply's timeout covers the upload too
        upload = cmd == CMD_PUTFILE and isinstance(link, TcpLink)
        if upload:
            link.sock.settimeout(40 + b / SLOW_WIFI)
        try:
            try:
                link.send(struct.pack("<5I", REQ_MAGIC, cmd, a, b, c) + extra)
            except (OSError, PspError):
                self.close()        # half a request is out: this stream is out of step now
                raise
            try:
                st, data = self._reply()
            except (OSError, PspError) as e:
                self.close()        # a reply left half read would answer the next request
                e.sent = True       # the whole request went: the PSP may have acted on it
                raise
            finally:
                self.last_io = time.monotonic()
        finally:
            if upload and self.link is link:
                link.sock.settimeout(40)
        if st == ERR_BUSY:
            raise PspError("the PSP is busy with a command from the other link (USB or Wi-Fi); try again")
        if st == ERR_PROTECTED:
            raise PspError("refused: pspdb does not write to the PSP's own flash (flash0: flash1: ...)")
        if st == ERR_STORAGE:
            raise StorageMode(STORAGE_TEXT)
        if st == ERR_AUTH:
            wrong = cmd == CMD_AUTH
            self.close()
            e = PspError("wrong password for this PSP (password= in its pspdb.ini): `pspdb password WORD`" if wrong else
                         "this PSP asks for a password (password= in its pspdb.ini): `pspdb password WORD`, "
                         "or set PSPDB_PASSWORD" if not password() else
                         "the PSP did not take the password; is the plugin older than 2.13?")
            e.refused = True
            raise e
        return st, data

    def _reply(self) -> tuple[int, bytes]:
        magic, status, length = struct.unpack("<IiI", self._recv(12))
        if magic != RESP_MAGIC:
            raise PspError(f"bad reply magic {magic:#x}")
        if status == USB_RESET_ACK:
            # only SYNC is answered so: its "length" is a session number. Seen over PSPLink
            # when the PSP leaves PSPLink: the last ack came again and again
            raise PspError("the link is out of step (a SYNC ack in place of a reply)")
        if length == CHUNKED:
            out = bytearray()
            while True:
                (n,) = struct.unpack("<I", self._recv(4))
                if n == 0:
                    break
                if n == CHUNK_ERROR:        # the command failed halfway; the link is still in step
                    return struct.unpack("<i", self._recv(4))[0], b""
                out += self._recv(n)
            return status, bytes(out)
        return status, self._recv(length) if length else b""

    def retrying(self, cmd: int, *args: int) -> tuple[int, bytes]:
        """For commands that are safe to repeat (ping, shot)."""
        for attempt in range(3):
            try:
                return self.request(cmd, *args)
            except StorageMode:
                raise
            except (OSError, PspError) as e:
                self.close()
                if attempt == 2 or getattr(e, "refused", False):    # the password: once is enough
                    raise
                time.sleep(1)
        raise AssertionError

    # ------------------------------------------------------------ commands

    def ping(self) -> str:
        st, data = self.retrying(CMD_PING)
        text = data.decode("utf-8", "replace")
        self.warn_version(text)
        return text

    def ping1(self) -> str:
        """ping without retries (the version probe must not delay a command on a dead link)"""
        st, data = self.request(CMD_PING)
        text = data.decode("utf-8", "replace")
        self.warn_version(text)
        return text

    _version_warned = False

    def warn_version(self, text: str) -> None:
        """one warning when the plugin's major.minor differs from this tool's (the protocol may differ)"""
        m = re.search(r"PSP Debug Bridge (\d+)\.(\d+)", text)
        if not m or Psp._version_warned:
            return
        if (m.group(1), m.group(2)) != tuple(PC_VERSION.split(".")[:2]):
            Psp._version_warned = True
            print(f"warning: the plugin on the PSP is {text.split()[3]}, this tool is {PC_VERSION}; "
                  "copy the matching pc/pspdb.py and SEPLUGINS/pspdb/ from the same release",
                  file=sys.stderr)

    def frame(self, half: bool = False, retry: bool = True) -> tuple[bytes, int, int]:
        """(rgb, w, h) of the PSP screen; half = 240 x 136"""
        st, data = (self.retrying if retry else self.request)(CMD_SHOT, 1 if half else 0)
        if st < 0:
            raise PspError(f"screenshot failed on PSP: {st}")
        w, h, fmt, src = struct.unpack("<4H", data[:8])
        raw = zlib.decompress(data[8:])
        if len(raw) < w * h * 2:
            raise PspError(f"short frame: {len(raw)} bytes")
        return to_rgb(raw, w, h, fmt), w, h

    def ps(self) -> tuple[list[list[str]], list[list[str]]]:
        """(modules, threads): fields as in rc_protocol.h, numbers still hex text"""
        st, data = self.retrying(CMD_PS)
        if st < 0:
            raise PspError(f"ps failed: {st}")
        mods, threads = [], []
        for line in data.decode("utf-8", "replace").splitlines():
            f = line.split("|")
            if f[0] == "E" and len(f) == 3:
                print(f"warning: listing {'modules' if f[1] == '0' else 'threads'} failed on the PSP: 0x{f[2]}",
                      file=sys.stderr)
            elif f[0] == "M" and len(f) == 8 or f[0] == "T" and len(f) >= 8:
                (mods if f[0] == "M" else threads).append(f[1:])
        return mods, threads

    def modlog(self) -> dict:
        """the journal of started modules (rc_protocol.h MODLOG lines), numbers as ints"""
        st, data = self.retrying(CMD_MODLOG)
        if st < 0:
            raise PspError(f"modlog failed: {st}" + (" (plugin older than 2.14?)" if st == -1 else ""))
        out: dict = {"total": 0, "now_ms": 0, "modules": [], "lost": 0}
        for line in data.decode("utf-8", "replace").splitlines():
            f = line.split("|")
            try:
                if f[0] == "H" and len(f) == 4:
                    out["total"], out["now_ms"] = int(f[1], 16), int(f[3], 16)
                elif f[0] == "S" and len(f) == 12:
                    seq, ms, uid = (int(x, 16) for x in f[1:4])
                    ta, ts, size, attr, major, minor = (int(x, 16) for x in f[5:11])
                    out["modules"].append({"seq": seq, "ms": ms, "uid": uid, "name": f[4], "text_addr": ta,
                                           "text_size": ts, "size": size, "attr": attr,
                                           "version": f"{major}.{minor}", "loaded": f[11] == "1"})
                elif f[0] == "X":
                    out["lost"] += 1
            except ValueError:
                raise PspError(f"modlog: a line the PSP sent makes no sense: {line!r}") from None
        return out

    def output(self, cursor: int) -> tuple[int, int, int, bytes]:
        """The running program's own stdout/stderr from byte `cursor`.
        Returns (status, total, dropped, data): status 0 ok (data = the new bytes,
        total = bytes ever written, dropped = oldest byte still kept); status < 0 is
        the PSP's code (OUTPUT_OFF: capture off; -1: plugin older than 2.17)."""
        st, data = self.retrying(CMD_OUTPUT, cursor & 0xFFFFFFFF)
        if st < 0:
            return st, 0, 0, b""
        if len(data) < 8:
            raise PspError("output: short reply from the PSP")
        total, dropped = struct.unpack_from("<II", data, 0)
        return 0, total, dropped, data[8:]

    def mem(self) -> dict:
        """partitions, UID types and memory blocks (rc_protocol.h MEM lines), numbers as ints"""
        st, data = self.request(CMD_MEM)
        if st < 0:
            raise PspError(f"mem failed: {st}" + (" (plugin older than 2.7?)" if st == -1 else ""))
        out: dict = {"partitions": [], "types": [], "blocks": [], "gaps": [], "errors": []}
        for line in data.decode("utf-8", "replace").splitlines():
            f = line.split("|")
            if f[0] == "P" and len(f) == 7:
                pid, start, size, attr, maxfree, totalfree = (int(x, 16) for x in f[1:])
                out["partitions"].append({"pid": pid, "start": start, "size": size, "attr": attr,
                                          "max_free": maxfree, "total_free": totalfree})
            elif f[0] == "Y" and len(f) == 3:
                out["types"].append({"name": f[1], "count": int(f[2], 16)})
            elif f[0] == "B" and len(f) >= 8:
                uid, pid, addr, size, attr, ext = (int(x, 16) for x in f[1:7])
                out["blocks"].append({"uid": uid, "pid": pid, "addr": addr, "size": size, "attr": attr,
                                      "extent": ext, "name": "|".join(f[7:])})
            elif f[0] == "G" and len(f) == 6:
                pid, start, end, ret, uid = (int(x, 16) for x in f[1:])
                out["gaps"].append({"pid": pid, "start": start, "end": end,
                                    "ret": ret - (1 << 32) if ret & 0x80000000 else ret, "uid": uid})
            elif f[0] == "E":
                out["errors"].append(line)
        return out

    def peek(self, addr: int, length: int) -> bytes:
        st, data = self.request(CMD_PEEK, addr, length)
        if st < 0:
            why = {-1: "bad length (or plugin older than 2.7)", -2: "not RAM, VRAM or scratchpad"}.get(st, "")
            raise PspError(f"peek {addr:08X}+{length:X}: {st}" + (f" ({why})" if why else ""))
        if len(data) != length:
            raise PspError(f"peek: got {len(data)} of {length} bytes")
        return data

    def poke(self, addr: int, value: int, width: int) -> None:
        st, _ = self.request(CMD_POKE, addr, value, width)
        if st < 0:
            why = {-1: "plugin older than 2.9?", -2: "not the PSP's user memory, or not aligned"}.get(st, "")
            raise PspError(f"poke {addr:08X}: {st}" + (f" ({why})" if why else ""))

    def freeze(self, op: int, addr: int = 0, value: int = 0, width: int = 0) -> list[tuple[int, int, int]]:
        st, data = self.request(CMD_FREEZE, addr, value, op << 8 | width)
        if st < 0:
            why = {-1: "plugin older than 2.10?", -2: "not frozen" if op == FREEZE_REMOVE
                   else "not the PSP's user memory, or not aligned", -4: "16 addresses are frozen already"}.get(st, "")
            raise PspError(f"freeze: {st}" + (f" ({why})" if why else ""))
        return [struct.unpack_from("<3I", data, i * 12) for i in range(len(data) // 12)]

    def macro(self, op: int, arg: int = 0, data: bytes = b"") -> tuple[int, bytes]:
        st, out = self.request(CMD_MACRO, op, arg, len(data), extra=data)
        if st < 0:
            why = {-1: "plugin older than 2.10?", -2: "a recording or a replay is running (record stop / replay stop)",
                   -3: "nothing to replay", -4: "too long"}.get(st, "")
            raise PspError(f"record/replay: {st & 0xFFFFFFFF:#x}" if st < -100 else
                           f"record/replay: {st}" + (f" ({why})" if why else ""))
        return st, out

    def macro_status(self) -> tuple[int, int, int]:
        """(state, steps, step being played)"""
        return struct.unpack_from("<3I", self.macro(MACRO_STATUS)[1])

    def trace_cmd(self, op: int, arg: int = 0) -> int:
        st, _ = self.request(CMD_TRACE, op, arg)
        return st

    def trace_status(self) -> dict:
        st, data = self.request(CMD_TRACE, TRACE_STATUS)
        if st < 0 or len(data) < 32:
            raise PspError(f"trace status failed: {st}" + (" (plugin older than 2.7?)" if st == -1 else ""))
        keys = ("count", "dropped", "capacity", "armed", "hooks", "rec_size", "seq", "buffer")
        return dict(zip(keys, struct.unpack("<8I", data[:32])))

    def trace_read(self) -> list[dict]:
        st, data = self.request(CMD_TRACE, TRACE_READ, 0)
        if st < 0:
            raise PspError(f"trace read failed: {st}")
        recs = []
        for i in range(0, len(data) - TRACE_REC.size + 1, TRACE_REC.size):
            (seq, t, ev, depth, flags, thid, ra, a0, a1, a2, a3, ret, addr, size,
             name) = TRACE_REC.unpack_from(data, i)
            recs.append({"seq": seq, "time_us": t, "event": TRACE_EVENTS[ev] if ev < len(TRACE_EVENTS) else ev,
                         "depth": depth, "user": bool(flags & 1), "thid": thid, "ra": ra,
                         "args": [a0, a1, a2, a3], "ret": ret, "addr": addr, "size": size,
                         "name": name.split(b"\0", 1)[0].decode("latin-1")})
        recs.sort(key=lambda r: r["seq"])
        return recs

    def fps(self, seconds: float) -> tuple[float, int, int, float]:
        """(frames per second, flips, vblanks, seconds measured)"""
        ms = max(100, min(10000, int(seconds * 1000)))
        st, data = self.retrying(CMD_FPS, ms)
        if st < 0:
            raise PspError("fps: not supported by the plugin (older than 1.5?)" if st == -1
                           else f"fps failed on the PSP: {st}")
        if len(data) < 12:
            raise PspError("fps: no data (plugin older than 1.5?)")
        flips, vblanks, us = struct.unpack("<3I", data[:12])
        sec = us / 1e6 if us else ms / 1000
        return flips / sec, flips, vblanks, sec

    def load(self, path: str, stop: bool) -> int:
        enc = encoded(path)
        st, _ = self.request(CMD_LOAD, len(enc), LOAD_STOP if stop else LOAD_START, extra=enc)
        if st < 0:
            code = st if st > -100 else st & 0xFFFFFFFF
            why = LOAD_ERRORS.get(code, "")
            raise PspError(f"{'stop' if stop else 'load'} {path}: {code if st > -100 else hex(code)}"
                           + (f" ({why})" if why else ""))
        return st

    def shot(self, path: Path) -> Path:
        rgb, w, h = self.frame()
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(png(rgb, w, h))
        return path

    def get_file(self, path: str) -> bytes:
        enc = encoded(path)
        for attempt in range(3):
            try:
                st, data = self.request(CMD_GETFILE, len(enc), extra=enc)
                break
            except (OSError, PspError) as e:
                self.close()
                if attempt == 2 or getattr(e, "refused", False):
                    raise
                time.sleep(1)
        if st < 0:
            raise PspError(f"cannot read {path}: {st & 0xFFFFFFFF:#x}")
        if len(data) != st:
            raise PspError(f"short read: {len(data)} of {st}")
        return data

    def put_file(self, data: bytes, path: str, verify: bool = True) -> None:
        enc = encoded(path)
        if not self.link:
            self.connect()
        if isinstance(self.link, PspLinkLink):
            st = self._put_host0(data, path) if self._find_host0() else self._put_acked(data, path)
        else:
            st, _ = self.request(CMD_PUTFILE, len(enc), len(data), extra=enc + data)
        if st != len(data):
            raise PspError(f"write failed {path}: {st & 0xFFFFFFFF:#x}")
        if verify and self.get_file(path) != data:
            raise PspError("verify failed: file on the PSP differs")

    def _find_host0(self) -> Path | None:
        """PSPLink: the PC folder the PSP sees as host0: (a marker file is looked for there)."""
        if self.host0 or self.host0_tried:
            return self.host0
        self.host0_tried = True
        want = os.environ.get("PSPDB_HOST0")
        cands = [Path(want)] if want else host0_candidates()
        name = f"pspdb-probe-{os.urandom(4).hex()}"
        for d in cands:
            marker = d / name
            try:
                marker.write_bytes(b"")
            except OSError:
                continue
            try:
                enc = f"host0:/{name}".encode()
                st, _ = self.request(CMD_GETFILE, len(enc), extra=enc)
                if st == 0:
                    self.host0 = d
                    save_state("host0", str(d))
                    return d
            finally:
                try:
                    marker.unlink()
                except OSError:
                    pass
        if want:
            print(f"note: {want} is not usbhostfs_pc's root (PSPDB_HOST0 / --host0); "
                  "sending through the channel (slower)", file=sys.stderr)
        return None

    def _put_host0(self, data: bytes, path: str) -> int:
        """PSPLink: the file goes into usbhostfs_pc's folder; the plugin copies it from host0:."""
        assert self.host0
        name = f"pspdb-put-{os.urandom(4).hex()}.tmp"
        tmp = self.host0 / name
        tmp.write_bytes(data)
        link = self.link
        assert isinstance(link, PspLinkLink)
        try:
            src, dst = f"host0:/{name}".encode(), path.encode()
            # one answer at the end: the PSP copies at ~3 MB/s, allow 1 MB/s
            link.sock.settimeout(40 + len(data) / (1 << 20))
            st, _ = self.request(CMD_COPY, len(src), len(dst), extra=src + dst)
        finally:
            if self.link is link:
                link.sock.settimeout(40)
            try:
                tmp.unlink()
            except OSError:
                pass
        return st

    def _put_acked(self, data: bytes, path: str) -> int:
        """PSPLink without host0: the bytes in windows the PSP acknowledges."""
        link = self.link
        assert isinstance(link, PspLinkLink)
        enc = path.encode()
        try:
            link.send(struct.pack("<5I", REQ_MAGIC, CMD_PUTFILE, len(enc), len(data), PUT_WINDOW) + enc)
            st, _ = self._reply()
            if st == ERR_BUSY:
                raise PspError("the PSP is busy with a command from the other link (USB or Wi-Fi); try again")
            if st == ERR_STORAGE:
                raise StorageMode(STORAGE_TEXT)
            if st == ERR_PROTECTED:
                raise PspError("refused: pspdb does not write to the PSP's own flash (flash0: flash1: ...)")
            if st != PUT_ACK:
                return st                       # refused: no data goes
            sent = acked = 0
            while acked < len(data):
                while sent < len(data) and sent - acked < PUT_INFLIGHT:
                    n = min(PUT_WINDOW - sent % PUT_WINDOW, len(data) - sent)
                    link.send(data[sent:sent + n])
                    sent += n
                magic, st, got = struct.unpack("<IiI", link.recv(12))
                if magic != RESP_MAGIC:
                    raise PspError(f"bad reply magic {magic:#x}")
                if st != PUT_ACK:
                    return st
                acked = got
            st, _ = self._reply()
            return st
        except (OSError, PspError):
            self.close()
            raise
        finally:
            self.last_io = time.monotonic()

    def list_dir(self, path: str) -> list[tuple[bool, int, str]]:
        """[(is_dir, size, name)]"""
        enc = encoded(path)
        st, data = self.request(CMD_LIST, len(enc), LIST_ERRORS, extra=enc)
        if st < 0:
            raise PspError(f"cannot list {path}: {st & 0xFFFFFFFF:#x}")
        out = []
        for line in data.decode("utf-8", "replace").splitlines():
            kind, size, name = line.split(" ", 2)
            out.append((kind == "D", int(size), name))
        return out

    def mkdir(self, path: str) -> None:
        """Create path and its missing parents ("ms0:/A/B")."""
        dev, sep, rest = path.rstrip("/").partition(":/")
        if not sep or "/" in dev:
            raise PspError(f"path must start with a device, e.g. ms0:/ ({path!r})")
        cur = dev + ":"
        for part in [x for x in rest.split("/") if x]:
            cur += "/" + part
            enc = encoded(cur)
            st, _ = self.request(CMD_MKDIR, len(enc), extra=enc)
            if st < 0:
                raise PspError(f"cannot create {cur}: {st & 0xFFFFFFFF:#x}")

    def put_tree(self, local: Path, remote: str) -> tuple[int, int]:
        """Upload a folder; files of the same size are skipped. -> (sent, skipped)"""
        sent = skipped = 0
        remote = remote.rstrip("/")
        self.mkdir(remote)
        for d, dirs, files in os.walk(local):
            dirs.sort()
            rel = Path(d).relative_to(local).as_posix()
            rdir = remote if rel == "." else f"{remote}/{rel}"
            if rel != ".":
                self.mkdir(rdir)
            have = {n.lower(): s for is_dir, s, n in self.list_dir(rdir + "/") if not is_dir}
            for name in sorted(files):
                data = (Path(d) / name).read_bytes()
                if have.get(name.lower()) == len(data):
                    skipped += 1
                    continue
                self.put_file(data, f"{rdir}/{name}", verify=False)
                sent += 1
                print(f"  {rdir}/{name} ({len(data)} bytes)")
            # check sizes of everything in this folder in one listing
            have = {n.lower(): s for is_dir, s, n in self.list_dir(rdir + "/") if not is_dir}
            for name in files:
                size = (Path(d) / name).stat().st_size
                if have.get(name.lower()) != size:
                    raise PspError(f"size check failed: {rdir}/{name}")
        return sent, skipped

    def info(self) -> dict[str, str]:
        st, data = self.retrying(CMD_INFO)
        if st < 0:
            raise PspError(f"info failed: {st}")
        out = {}
        for line in data.decode("utf-8", "replace").splitlines():
            k, _, v = line.partition("=")
            out[k] = v
        return out

    def root(self) -> str:
        """The drive the plugin runs from: "ms0:" (Memory Stick) or "ef0:" (the storage of a PSP Go).
        PLUGINS.TXT, the plugin's own files, the saves and ARK's settings are on it. A plugin older
        than 2.15 does not say: ms0:."""
        if self._root is None:
            r = self.info().get("root", "ms0:")
            self._root = r if r in ("ms0:", "ef0:") else "ms0:"
        return self._root

    def at(self, path: str) -> str:
        """an "ms0:/..." path of this program moved to the plugin's drive"""
        return self.root() + path[4:] if path.startswith("ms0:") else path

    def reboot(self, mode: str) -> None:
        st, _ = self.request(CMD_REBOOT, REBOOT_MODES[mode])
        if st < 0:
            raise PspError(f"reboot failed: {st & 0xFFFFFFFF:#x}")

    def run(self, path: str) -> None:
        low = path.lower()
        if low.endswith((".iso", ".cso")):
            kind = RUN_ISO
        elif low.endswith("eboot.pbp") and "/psp/game" in low:
            kind = RUN_EBOOT
        else:
            raise PspError("run: only .iso/.cso or a homebrew EBOOT.PBP under PSP/GAME"
                           " (PS1 and PSN EBOOTs are not supported)")
        enc = encoded(path)
        st, _ = self.request(CMD_RUN, len(enc), kind, extra=enc)
        if st < 0:
            raise PspError(f"cannot start {path}: {st & 0xFFFFFFFF:#x}"
                           + (" (no such file)" if st & 0xFFFFFFFF == 0x80010002 else ""))

    def delete(self, path: str) -> None:
        enc = encoded(path)
        st, _ = self.request(CMD_DELETE, len(enc), extra=enc)
        if st < 0:
            raise PspError(f"cannot delete {path}: {st & 0xFFFFFFFF:#x}")

    def input(self, mask: int, ms: int, analog: int = 0) -> None:
        # Not retried once sent: a repeat would press twice.
        try:
            st, _ = self.request(CMD_INPUT, mask, ms, analog)
        except (OSError, PspError):
            self.close()
            raise
        if st < 0:
            raise PspError(f"input failed: {st}")


def encoded(path: str) -> bytes:
    """a PSP path as sent; a longer one than the plugin takes would make it drop the link"""
    pspfiles = sibling("pspfiles")
    try:
        return pspfiles.encoded(path)
    except pspfiles.Error as e:
        raise PspError(str(e)) from None


def ark_lines(text: str) -> list[tuple[int, list[str]]]:
    """(line index, [runlevel, path_or_key, value]) of the active lines of PLUGINS/SETTINGS.TXT."""
    out = []
    for i, line in enumerate(text.splitlines()):
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        parts = [p.strip() for p in s.split(",")]
        if len(parts) >= 3:
            out.append((i, parts))
    return out


def ark_toggle(text: str, name: str, value: str) -> tuple[str, list[str]]:
    """Set the last field of every line whose 2nd field contains name. -> (new text, changed lines)"""
    nl = "\r\n" if "\r\n" in text else "\n"
    lines = text.splitlines()
    changed = []
    for i, parts in ark_lines(text):
        if name.lower() in parts[1].lower():
            parts[-1] = value
            lines[i] = ", ".join(parts)
            changed.append(lines[i])
    return nl.join(lines) + (nl if text.endswith(("\n", "\r")) else ""), changed


def ark_cmd(p: "Psp", path: str, args: list[str]) -> None:
    # surrogateescape: bytes that are not UTF-8 (old cp1251 comments) go back unchanged
    text = p.get_file(path).decode("utf-8", "surrogateescape")
    if not args:
        for _i, parts in ark_lines(text):
            print(f"{parts[-1]:>4}  {parts[0]:<9} {', '.join(parts[1:-1])}")
        return
    force = "force" in args
    args = [a for a in args if a != "force"]
    if len(args) != 2 or args[0] not in ("on", "off"):
        raise PspError("usage: on|off NAME [force]")
    new, changed = ark_toggle(text, args[1], args[0])
    if not changed:
        raise PspError(f"no line contains {args[1]!r}")
    if args[0] == "off" and not force and any("pspdb" in line.lower() for line in changed):
        raise PspError("that switches off pspdb itself: no remote access after a reboot "
                       "(add the word force if you mean it)")
    if new != text:
        pspfiles = sibling("pspfiles")
        try:
            pspfiles.put_whole(p, new.encode("utf-8", "surrogateescape"), path)
        except pspfiles.Error as e:
            raise PspError(str(e))
    for line in changed:
        print(line)
    print("takes effect after `pspdb reboot`")


_RGB_LUT: dict[int, list[bytes]] = {}


def _rgb_lut(fmt: int) -> list[bytes]:
    """16-bit pixel -> 3 RGB bytes, for every pixel value (built once per format)"""
    if fmt not in _RGB_LUT:
        out = []
        for p in range(65536):
            if fmt == 0:  # 565, red in the low bits
                r, g, b = (p & 0x1F) * 255 // 31, ((p >> 5) & 0x3F) * 255 // 63, ((p >> 11) & 0x1F) * 255 // 31
            elif fmt == 1:  # 5551
                r, g, b = (p & 0x1F) * 255 // 31, ((p >> 5) & 0x1F) * 255 // 31, ((p >> 10) & 0x1F) * 255 // 31
            else:  # 4444
                r, g, b = (p & 0xF) * 17, ((p >> 4) & 0xF) * 17, ((p >> 8) & 0xF) * 17
            out.append(bytes((r, g, b)))
        _RGB_LUT[fmt] = out
    return _RGB_LUT[fmt]


def to_rgb(raw: bytes, w: int, h: int, fmt: int) -> bytes:
    px = struct.unpack(f"<{w * h}H", raw[: w * h * 2])
    return b"".join(map(_rgb_lut(fmt).__getitem__, px))


def png(rgb: bytes, w: int, h: int) -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    stride = w * 3
    rows = b"".join(b"\x00" + rgb[y * stride:(y + 1) * stride] for y in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


THREAD_STATUS = {1: "run", 2: "ready", 4: "wait", 8: "susp", 16: "dormant", 32: "dead"}
WAIT_TYPES = {0: "", 1: "sleep", 2: "delay", 3: "sema", 4: "evflag", 5: "mbox", 6: "vpl", 7: "fpl",
              8: "msgpipe", 9: "thread-end", 10: "event", 11: "callback", 12: "mutex", 13: "lwmutex"}


def ps_text(mods: list[list[str]], threads: list[list[str]], which: str, flt: str) -> list[str]:
    out = []
    flt = flt.lower()
    if which in ("", "m"):
        rows = [m for m in mods if flt in m[1].lower()]
        out.append(f"modules: {len(rows)}" + (f" of {len(mods)}" if flt else ""))
        out.append("     uid  text_addr  text_size   data    bss  attr  name")
        for uid, name, ta, ts, ds, bs, attr in rows:
            kind = "k" if int(ta, 16) & 0x80000000 else "u"
            out.append(f"{int(uid, 16):08X}   {int(ta, 16):08X} {int(ts, 16):10d} {int(ds, 16):6d} {int(bs, 16):6d}"
                       f"  {int(attr, 16):04X}  {name} [{kind}]")
    if which in ("", "t"):
        rows = [t for t in threads if flt in t[1].lower()]
        if out:
            out.append("")
        out.append(f"threads: {len(rows)}" + (f" of {len(threads)}" if flt else ""))
        out.append("     uid  pri  status   wait         stack  stack_range        gp        entry     mode  name")
        for uid, name, pri, status, attr, stack, wait, *more in rows:
            stv = int(status, 16)
            sts = "+".join(v for k, v in THREAD_STATUS.items() if stv & k) or str(stv)
            wt = WAIT_TYPES.get(int(wait, 16), wait) if stv & 4 else ""
            mode = "user" if int(attr, 16) & 0x80000000 else "kern"
            # plugins before 2.7 send no stack address, gp or entry
            base, gp, entry = (int(x, 16) for x in more[:3]) if len(more) >= 3 else (0, 0, 0)
            rng = f"{base:08X}-{base + int(stack, 16):08X}" if base else " " * 17
            out.append(f"{int(uid, 16):08X} {int(pri, 16):4d}  {sts:<8} {wt:<11} {int(stack, 16):6d}  {rng}  "
                       f"{gp:08X}  {entry:08X}  {mode}  {name}")
    return out


def thread_dicts(threads: list[list[str]]) -> list[dict]:
    out = []
    for t in threads:
        d = {"uid": int(t[0], 16), "name": t[1], "priority": int(t[2], 16), "status": int(t[3], 16),
             "attr": int(t[4], 16), "stack_size": int(t[5], 16), "wait_type": int(t[6], 16)}
        if len(t) >= 11:
            d.update(stack=int(t[7], 16), gp=int(t[8], 16), entry=int(t[9], 16), init_priority=int(t[10], 16))
        out.append(d)
    return out


def modlog_text(j: dict, flt: str) -> list[str]:
    flt = flt.lower()
    rows = [m for m in j["modules"] if flt in m["name"].lower()]
    head = f"modules started since pspdb: {j['total']}"
    missing = j["total"] - len(j["modules"])
    if missing:
        head += f", {missing} of them are no longer kept"
    if flt:
        head += f"; {len(rows)} match"
    out = [head + f" (the PSP's kernel has been up for {j['now_ms'] / 1000:.1f} s)",
           "   #     time s  uid       text_addr       size  ver    name"]
    for m in rows:
        kind = "k" if m["text_addr"] & 0x80000000 else "u"
        out.append(f"{m['seq']:4d} {m['ms'] / 1000:10.3f}  {m['uid']:08X}  {m['text_addr']:08X} {m['size']:10d}  "
                   f"{m['version']:<5}  {m['name']} [{kind}]" + ("" if m["loaded"] else "  (unloaded since)"))
    return out


def output_cmd(p: "Psp", follow: bool) -> None:
    """Print the running program's own stdout/stderr. One shot, or -f to follow."""
    def explain(st: int) -> str:
        if st == OUTPUT_OFF:
            return ("the program's output is not being captured: either you are in the XMB "
                    "(start a game or homebrew first), or output_log=0 in pspdb.ini")
        if st == -1:
            return "this plugin is older than 2.17 and has no program-output capture; update the plugin"
        return f"output failed: {st}"

    dec = codecs.getincrementaldecoder("utf-8")("replace")
    cursor = 0
    warned_dropped = False
    synced = False                         # have we established a baseline cursor yet?

    def pull() -> bool:
        """Fetch from the cursor and print new bytes. Returns False to stop (capture off / old plugin)."""
        nonlocal cursor, warned_dropped, synced
        st, total, dropped, data = p.output(cursor)
        if st < 0:
            raise PspError(explain(st))
        if total < cursor:                 # the ring was cleared: the program restarted
            cursor = 0
            synced = False                 # treat the first read of the new program as a fresh sync
            warned_dropped = False         # let a real overrun in it warn again
            dec.reset()
            print("\n--- program restarted ---", file=sys.stderr)
            st, total, dropped, data = p.output(cursor)
            if st < 0:
                raise PspError(explain(st))
        first = not synced                 # the initial sync shows the tail; that is not a loss we caused
        if dropped > cursor and not first and not warned_dropped:
            # mid-follow: output outran the ring between polls, so bytes we had not read are gone.
            print(f"--- {dropped - cursor} bytes were dropped (buffer full; raise output_kb) ---",
                  file=sys.stderr)
            warned_dropped = True
        elif dropped and first:
            # the ring only ever keeps the last output_kb: earlier output simply predates this read.
            print(f"--- earlier output not shown (showing the last {len(data)} bytes the buffer holds) ---",
                  file=sys.stderr)
        if data:
            sys.stdout.write(dec.decode(data))
            sys.stdout.flush()
        cursor = total
        synced = True
        return True

    pull()
    if not follow:
        return
    try:
        while True:
            time.sleep(0.3)
            pull()
    except KeyboardInterrupt:
        tail = dec.decode(b"", True)
        if tail:
            sys.stdout.write(tail)
        sys.stdout.flush()
        print()


def module_dicts(mods: list[list[str]]) -> list[dict]:
    return [{"uid": int(m[0], 16), "name": m[1], "text_addr": int(m[2], 16), "text_size": int(m[3], 16),
             "data_size": int(m[4], 16), "bss_size": int(m[5], 16), "attr": int(m[6], 16)} for m in mods]


def kb(n: int) -> str:
    return f"{n / 1024:.0f} KB" if n % 1024 == 0 or n >= 64 * 1024 else f"{n} B"


def mem_text(m: dict, everything: bool) -> list[str]:
    """blocks by partition and address, with the free gaps between them"""
    out = [f"error on the PSP: {e}" for e in m["errors"]]
    # the user partition and volatile memory unless asked for all
    parts = [p for p in m["partitions"] if everything or p["pid"] in (2, 5)]
    for p in parts:
        seg = p["start"] & 0xE0000000      # shown in the partition's own segment (88... for the kernel)
        start, end = p["start"], p["start"] + p["size"]
        blocks = sorted((b for b in m["blocks"] if b["pid"] == p["pid"]), key=lambda b: b["addr"] & 0x1FFFFFFF)
        out.append(f"partition {p['pid']}: {p['start']:08X}-{p['start'] + p['size']:08X} ({kb(p['size'])}), "
                   f"{len(blocks)} blocks, free {kb(p['total_free'])} (largest {kb(p['max_free'])}), attr {p['attr']:X}")
        out.append("  start     end       size        uid       name")
        gaps = [g for g in m.get("gaps", []) if g["pid"] == p["pid"]]
        # sysmem answers uid -1 both for free memory and for memory allocated without a UID (a
        # game's VPL can be): a run bigger than the largest free block can't be free
        for g in gaps:
            g["no_uid"] = g["ret"] >= 0 and g["uid"] == 0xFFFFFFFF and g["end"] - g["start"] > p["max_free"]
        unclear = sum(g["end"] - g["start"] for g in gaps if g["ret"] >= 0 and g["uid"] == 0xFFFFFFFF
                      and not g["no_uid"])

        def gap_rows(lo: int, hi: int) -> None:
            """lo..hi has no listed block: what sysmem said about it, (free) where it wasn't asked"""
            at = lo
            for g in sorted(gaps, key=lambda g: g["start"] & 0x1FFFFFFF):
                gs, ge = (g["start"] & 0x1FFFFFFF) | seg, (g["end"] & 0x1FFFFFFF) | seg
                if ge <= lo or gs >= hi:
                    continue
                if gs > at:
                    out.append(f"  {at:08X}  {gs:08X}  {kb(gs - at):>10}  (free)")
                if g["ret"] < 0:
                    what = f"(free? sysmem error {g['ret'] & 0xFFFFFFFF:08X})"
                elif g["no_uid"]:
                    what = "(allocated, no UID: bigger than the largest free block)"
                elif g["uid"] == 0xFFFFFFFF:
                    what = "(free)" if unclear == p["total_free"] else "(free, or allocated without a UID)"
                else:
                    what = f"(not listed; sysmem says uid {g['uid']:X})"
                out.append(f"  {max(gs, at):08X}  {ge:08X}  {kb(ge - max(gs, at)):>10}  {what}")
                at = ge
            if at < hi:
                out.append(f"  {at:08X}  {hi:08X}  {kb(hi - at):>10}  (free)")

        at = start
        for b in blocks:
            a = (b["addr"] & 0x1FFFFFFF) | seg
            size = b["size"] or b["extent"]
            if a > at:
                gap_rows(at, a)
            mark = ""
            if b["extent"] and b["size"] and b["extent"] != b["size"]:
                mark = f"   ! extent {b['extent']:X}"
            out.append(f"  {a:08X}  {a + size:08X}  {kb(size):>10}  {b['uid']:08X}  {b['name']}{mark}")
            at = max(at, a + size)
        if at < end:
            gap_rows(at, end)
        out.append("")
    if everything and m["types"]:
        out.append("UID types: " + ", ".join(f"{t['name']} {t['count']}" for t in m["types"]))
    return out


def trace_text(recs: list[dict]) -> list[str]:
    out = []
    t0 = recs[0]["time_us"] if recs else 0
    for r in recs:
        ev, a = r["event"], r["args"]
        if ev in ("alloc_k", "alloc_u"):
            what = f"pid {a[0]} type {a[1]} size {a[2]:X}" + (f" at {a[3]:08X}" if a[3] else "")
        elif ev == "alloc_block":
            what = f"type {a[0]} size {a[1]:X}"
        elif ev == "thread_create":
            what = f"entry {a[0]:08X} prio {a[1]:X} stack {a[2]:X} attr {a[3]:X}"
        elif ev in ("fpl_create", "tlspl_create"):
            what = f"pid {a[0]} attr {a[1]:X} block {a[2]:X} x {a[3]}"
        elif ev in ("vpl_create", "msgpipe_create"):
            what = f"pid {a[0]} attr {a[1]:X} size {a[2]:X}"
        elif ev in ("util_load", "util_unload"):
            what = f"{['module', 'av', 'net', 'usb'][a[1] & 3]} {a[0]:X}"
        elif ev == "module_start":
            what = f"modid {a[0]:X}"
        else:
            what = f"{a[0]:X}"
        where = f" -> {r['addr']:08X}+{r['size']:X}" if r["addr"] else ""
        ret = r["ret"] if -0x1000 < r["ret"] < 0x1000 else r["ret"] & 0xFFFFFFFF
        out.append(f"{(r['time_us'] - t0) & 0xFFFFFFFF:>10}us {r['thid'] & 0xFFFFFFFF:08X} {'u' if r['user'] else 'k'}"
                   f" {'  ' * min(r['depth'], 8)}{ev} {r['name']!r} {what} = {ret:X}{where}")
    return out


def hexdump(data: bytes, base: int) -> list[str]:
    out = []
    for i in range(0, len(data), 16):
        row = data[i:i + 16]
        text = "".join(chr(c) if 32 <= c < 127 else "." for c in row)
        out.append(f"{base + i:08X}  {row.hex(' '):<47}  {text}")
    return out


class Screen:
    """The PSP screen as the PC has it. A delta shot brings only the 16 x 16 tiles
    that changed; a plugin older than 2.11 has no delta shots and sends whole frames."""
    TILE, COLS, ROWS = 16, 30, 17

    def __init__(self, p: "Psp", half: bool):
        self.p, self.half = p, half
        self.w, self.h = (240, 136) if half else (480, 272)
        self.rgb = bytearray(self.w * self.h * 3)
        self.delta = True
        self.have = 0                                       # number of the shot self.rgb holds
        self.next = int.from_bytes(os.urandom(3), "little")   # another viewer must not share numbers

    def grab(self, retry: bool = True) -> bytes:
        """the screen now, as w * h * 3 bytes of RGB"""
        if self.delta:
            self.next = self.next % 0x7FFFFFFF + 1
            send = self.p.retrying if retry else self.p.request
            st, data = send(CMD_DELTA, 1 if self.half else 0, self.have, self.next)
            if st == -1 and not data:                       # "no such command"
                self.delta = False
            elif st < 0:
                raise PspError(f"screenshot failed on PSP: {st}")
            else:
                self.apply(data)
                self.have = self.next
                return bytes(self.rgb)
        return self.p.frame(self.half, retry)[0]

    def apply(self, data: bytes) -> None:
        w, h, fmt, _ = struct.unpack("<4H", data[:8])
        if (w, h) != (self.w, self.h):
            raise PspError(f"unexpected frame size {w}x{h}")
        raw = zlib.decompress(data[8:])
        lut = _rgb_lut(fmt).__getitem__
        t = self.TILE // 2 if self.half else self.TILE      # tile side in frame pixels
        unpack = struct.Struct(f"<{t}H").unpack_from
        pos = 0
        try:
            for row in range(self.ROWS):
                (mask,) = struct.unpack_from("<I", raw, pos)
                pos += 4
                for col in range(self.COLS):
                    if not mask >> col & 1:
                        continue
                    for y in range(row * t, row * t + t):
                        i = (y * self.w + col * t) * 3
                        self.rgb[i:i + t * 3] = b"".join(map(lut, unpack(raw, pos)))
                        pos += t * 2
        except struct.error:
            raise PspError(f"short frame: {len(raw)} bytes")


VIDEO_MAX_RATE = 30.0       # shots per second: more only loads the PSP


def video(p: "Psp", path: Path, seconds: float, half: bool) -> None:
    """Record the screen to a file, for `seconds` (0: until Ctrl+C)."""
    pspvideo = sibling("pspvideo")
    screen = Screen(p, half)
    rgb = screen.grab()                                     # fails before any file is made
    t0 = time.monotonic()
    try:
        out = pspvideo.Video(path, screen.w, screen.h)
    except (pspvideo.VideoError, OSError) as e:
        raise PspError(str(e))
    stop = [False]

    def on_interrupt(*_: object) -> None:
        stop[0] = True
        signal.signal(signal.SIGINT, old)                   # a second Ctrl+C: give up

    old = signal.signal(signal.SIGINT, on_interrupt)
    print(f"recording to {path}" + (f" for {seconds:g} s" if seconds else " (Ctrl+C to stop)"), flush=True)
    shots = 1
    lost = False
    try:
        out.add(rgb, t0)
        while not stop[0] and (not seconds or time.monotonic() - t0 < seconds):
            t = time.monotonic()
            try:
                rgb = screen.grab(retry=False)              # this loop is the retry
            except (OSError, PspError, zlib.error, struct.error) as e:
                # a game starting or quitting takes the plugin away for a while: keep
                # the last picture and go on when it is back
                if not lost:
                    print(f"note: {e}; waiting for the PSP", file=sys.stderr)
                    lost = True
                p.close()
                time.sleep(1)
                continue
            lost = False
            shots += 1
            out.add(rgb, t)
            time.sleep(max(0.0, t + 1 / VIDEO_MAX_RATE - time.monotonic()))
        end = time.monotonic()
        out.close(min(end, t0 + seconds) if seconds else end)
    except pspvideo.VideoError as e:
        raise PspError(str(e))
    finally:
        signal.signal(signal.SIGINT, old)
        if out.proc.poll() is None:     # some other error: still end the file
            try:
                out.close(time.monotonic())
            except pspvideo.VideoError:
                pass
    took = time.monotonic() - t0
    print(f"{path} ({out.seconds:.1f} s, {shots} screen updates, {shots / max(took, 0.001):.1f} per second)")


# PC key (Tk keysym, lower case) -> PSP button, PPSSPP's default layout
VIEW_KEYS = {
    "up": "up", "down": "down", "left": "left", "right": "right",
    "z": "x", "x": "o", "a": "s", "s": "t", "q": "l", "w": "r",
    "space": "start", "return": "start", "v": "select",
}
# A press is a click only when it is short: some games take 0.5 s for a long press. A slow
# frame between press and release would make one of every tap, so the release goes first.
VIEW_SLOW_FRAME = 0.15      # seconds
VIEW_TAP = 0.4              # held longer: the picture goes on meanwhile
VIEW_MIN_PRESS = 0.08       # a game must see the press
VIEW_STICK = {"i": (0, -1), "k": (0, 1), "j": (-1, 0), "l": (1, 0)}
VIEW_HELP = "arrows, Z=✕ X=○ A=□ S=△ Q=L W=R Space=START V=SELECT IJKL=stick H=HOME F9=record Esc=quit"


def view_key(keysym: str, keycode: int) -> str:
    """The key's name as VIEW_KEYS has it. In a non-Latin layout (Russian...) letters come with
    other names: then the physical key counts (Windows: keycode = the Latin capital's code)."""
    k = keysym.lower()
    known = k in VIEW_KEYS or k in VIEW_STICK or k in ("escape", "f9", "h")
    if not known and os.name == "nt" and ord("A") <= keycode <= ord("Z"):
        return chr(keycode).lower()
    return k


def ppm(rgb: bytes, w: int, h: int) -> bytes:
    return b"P6 %d %d 255\n" % (w, h) + rgb


def view(p: "Psp", half: bool, frames: int = 0) -> None:
    """Live picture in a Tk window; keys held in the window are held on the PSP.
    One worker thread does all network traffic: button changes first, then a frame."""
    import queue
    import threading

    pspvideo = sibling("pspvideo")
    try:
        import tkinter as tk
    except ImportError:
        raise PspError("'view' needs Tk (Linux: sudo apt install python3-tk); 'shot' works without it")

    root = tk.Tk()
    root.title("PSP — connecting")
    label = tk.Label(root, bg="black")
    label.pack()
    tk.Label(root, text=VIEW_HELP, anchor="w").pack(fill="x")
    lock = threading.Lock()
    down: set[str] = set()
    tapped: set[str] = set()        # pressed since the last look: a tap shorter than a frame still counts
    lifted: dict[str, float] = {}   # let go since the last look, and when
    told: set[str] = set()          # the keys the PSP was last told of
    home = [0]
    frames_q: "queue.Queue[tuple[bytes, int, int]]" = queue.Queue(maxsize=1)
    title = ["PSP — connecting"]
    stop = threading.Event()
    shown = [0]
    rec = [False]           # F9 asks for recording
    filming = [False]       # a video file is still open
    screen = Screen(p, half)

    def wanted() -> tuple[int, int]:
        with lock:
            keys = down | tapped
            # let go and pressed again between two looks: the PSP must see the gap
            again = keys & told & set(lifted)
            keys -= again
            tapped.clear()
            tapped.update(again)
            lifted.clear()
            told.clear()
            told.update(keys)
        mask = 0
        for k in keys:
            if k in VIEW_KEYS:
                mask |= BUTTONS[VIEW_KEYS[k]]
        analog = 0
        if any(k in VIEW_STICK for k in keys):
            sx = max(-1, min(1, sum(VIEW_STICK[k][0] for k in keys if k in VIEW_STICK)))
            sy = max(-1, min(1, sum(VIEW_STICK[k][1] for k in keys if k in VIEW_STICK)))
            analog = stick_value(str(sx)) | (stick_value(str(sy)) << 8) | (1 << 16)
        return mask, analog

    def released(pressed: int) -> bool:
        """wait for one of these buttons to be let go; False: they are held on"""
        t = time.monotonic()
        while not stop.is_set():
            with lock:
                now = 0
                for k in down:
                    if k in VIEW_KEYS and k not in lifted:
                        now |= BUTTONS[VIEW_KEYS[k]]
            took = time.monotonic() - t
            if now & pressed != pressed and took >= VIEW_MIN_PRESS:
                return True
            if took >= VIEW_TAP:
                return False
            time.sleep(0.01)
        return True

    def worker() -> None:
        sent = (0, 0)
        last = 0.0
        fresh = 0           # pressed since the last frame, not let go yet
        frame_s = 0.5
        n, t0 = 0, time.monotonic()
        film: "pspvideo.Video | None" = None
        note = ""           # the recording, in the window title

        def end_film() -> None:
            nonlocal film, note
            if film:
                f, film, note = film, None, ""
                try:
                    f.close(time.monotonic())
                    print(f"recorded {f.path} ({f.seconds:.1f} s)", flush=True)
                except pspvideo.VideoError as e:
                    print(f"error: {e}", file=sys.stderr, flush=True)
                filming[0] = False

        while not stop.is_set():
            try:
                if not p.link:
                    p.connect()
                    with lock:
                        tapped.clear()  # what was tapped while nothing answered
                        lifted.clear()
                        told.clear()
                with lock:
                    h, home[0] = home[0], 0
                if h:
                    p.request(CMD_HOME)
                cur = wanted()
                now = time.monotonic()
                held = cur != (0, 0)
                if cur != sent or (held and now - last > 0.5):
                    # The PSP lets go by itself after the deadline (lost connection, closed window).
                    # It is refreshed only between frames: keep it well past a slow frame, or a
                    # held button would be released and pressed again.
                    hold_ms = min(5000, max(1500, int(frame_s * 4000))) if held else 0
                    p.request(CMD_PAD, cur[0], hold_ms, cur[1])
                    fresh = fresh & cur[0] | cur[0] & ~sent[0]
                    sent, last = cur, now
                    if fresh and frame_s > VIEW_SLOW_FRAME and released(fresh):
                        continue
                fresh = 0
                t = time.monotonic()
                fr = (screen.grab(retry=False), screen.w, screen.h)
                try:
                    if rec[0] and not film:
                        name = time.strftime("view-%Y%m%d-%H%M%S.mp4")
                        film, note = pspvideo.Video(SHOTS / name, screen.w, screen.h), "  ● REC"
                        filming[0] = True
                    if film:
                        film.add(fr[0], t)
                        if not rec[0]:
                            end_film()
                except (pspvideo.VideoError, OSError) as e:
                    print(f"error: {e}", file=sys.stderr, flush=True)
                    rec[0] = False
                    end_film()
                frame_s = max(time.monotonic() - t, frame_s * 0.8)   # follows slow frames at once
                try:
                    frames_q.get_nowait()   # drop a frame the window did not show yet
                except queue.Empty:
                    pass
                frames_q.put_nowait(fr)
                n += 1
                if "fps" not in title[0]:
                    title[0] = "PSP — live"
                if time.monotonic() - t0 >= 2:
                    title[0] = f"PSP — {n / (time.monotonic() - t0):.1f} fps"
                    n, t0 = 0, time.monotonic()
                title[0] = title[0].replace("  ● REC", "") + note
                stop.wait(max(0.0, t + 1 / VIDEO_MAX_RATE - time.monotonic()))
            except (OSError, PspError, zlib.error, struct.error) as e:
                p.close()
                sent = (0, 0)
                title[0] = f"PSP — reconnecting ({e})"
                stop.wait(1)
        end_film()
        try:
            p.request(CMD_PAD, 0, 0, 0)
        except (OSError, PspError):
            pass

    img_ref: list = [None]

    def poll() -> None:
        if stop.is_set():
            return
        if root.title() != title[0]:
            root.title(title[0])
        try:
            rgb, w, h = frames_q.get_nowait()
        except queue.Empty:
            pass
        else:
            img = tk.PhotoImage(data=ppm(rgb, w, h), format="PPM")
            if w < 480:
                img = img.zoom(480 // w)
            label.configure(image=img)
            img_ref[0] = img
            shown[0] += 1
            if frames and shown[0] >= frames:
                close()
                return
        root.after(15, poll)

    def key(ev: "tk.Event", is_down: bool) -> None:
        k = view_key(ev.keysym, ev.keycode)
        if k == "escape":
            close()
            return
        with lock:
            if k == "f9" and is_down and k not in down:
                rec[0] = not rec[0]
            if k == "h" and is_down and k not in down:
                home[0] = 1
            if is_down:
                if k not in down and k in VIEW_KEYS:
                    if time.monotonic() - lifted.get(k, 0.0) < 0.005:
                        del lifted[k]       # X11 repeats a held key as release + press at once
                    else:
                        tapped.add(k)
                down.add(k)
            else:
                if k in down and k in VIEW_KEYS:
                    lifted[k] = time.monotonic()
                down.discard(k)

    def release_all(_ev: object = None) -> None:
        with lock:
            down.clear()
            tapped.clear()
            lifted.clear()

    def close() -> None:
        if stop.is_set():   # Esc and the close button together: destroy once
            return
        stop.set()
        root.after(0, root.destroy)

    root.bind("<KeyPress>", lambda e: key(e, True))
    root.bind("<KeyRelease>", lambda e: key(e, False))
    root.bind("<FocusOut>", release_all)
    root.protocol("WM_DELETE_WINDOW", close)
    th = threading.Thread(target=worker, daemon=True)
    th.start()
    root.after(15, poll)
    root.mainloop()
    stop.set()
    th.join(timeout=5)
    if filming[0]:
        th.join(timeout=65)      # a video file is still open: it has to be finished
    print(f"view closed, {shown[0]} frames shown")


def stick_value(v: str) -> int:
    f = float(v)
    if -1.0 <= f <= 1.0 and ("." in v or f in (-1.0, 0.0, 1.0)):
        return max(0, min(255, round(128 + f * 127.5)))
    return max(0, min(255, int(f)))


# ---------------------------------------------------------------- CLI

def battery_report(text: str, last: int) -> list[str]:
    """Last lines of the battery log and the drain rate over the latest run on battery."""
    import datetime as dt
    rows = []
    for line in text.splitlines()[1:]:
        f = line.split(",")
        if len(f) < 8:
            continue
        try:
            t = dt.datetime.strptime(f[0], "%Y-%m-%d %H:%M:%S")
            mah = int(f[8]) if len(f) > 8 else None     # logs before 2.19 have no mAh
            rows.append((t, int(f[1]), int(f[2]), int(f[3]), int(f[4]), int(f[5]), int(f[6]), f[7], mah))
        except ValueError:
            continue
    if not rows:
        return ["battery log is empty"]
    out = ["time                 %    left   mV    C  chg ac  mode       mAh"]
    for r in rows[-last:]:
        out.append(f"{r[0]:%Y-%m-%d %H:%M}  {r[1]:3d}  {r[2]:5d}  {r[3]:4d}  {r[4]:3d}  {r[5]:2d}  {r[6]:2d}  {r[7]:<8}  "
                   + ("    -" if r[8] is None else f"{r[8]:5d}"))
    # latest stretch on battery: back to the last line with AC, the start, or a
    # gap of more than 5 min (sleep / off would make the rate look far too low)
    i = len(rows) - 1
    while (i > 0 and rows[i - 1][6] == 0 and rows[i][6] == 0
           and (rows[i][0] - rows[i - 1][0]).total_seconds() <= 300):
        i -= 1
    a, b = rows[i], rows[-1]
    hours = (b[0] - a[0]).total_seconds() / 3600
    if b[6] == 0 and hours >= 0.25 and a[1] > b[1]:
        rate = (a[1] - b[1]) / hours
        out.append(f"on battery since {a[0]:%H:%M}: {a[1]}% -> {b[1]}% in {hours:.1f} h, "
                   f"{rate:.1f} %/h, {a[3]} -> {b[3]} mV"
                   + (f"; at this rate ~{b[1] / rate:.1f} h left" if rate > 0 else ""))
    return out


def press_or_home(p: "Psp", mask: int, ms: int) -> None:
    """HOME alone goes through the system call that opens the HOME menu. In a
    combination it is pressed like any button, so plugins see it (HOME+R: TempAR)."""
    if mask == BUTTONS["home"]:
        st, _ = p.request(CMD_HOME)
        if st < 0:
            raise PspError(f"home not available ({st})")
    else:
        p.input(mask, ms)


def symbolize(elf: str, text: str, o_json: bool, module: str = "", every: bool = False) -> str:
    here = str(Path(__file__).resolve().parent)     # python -I leaves it out of sys.path
    if here not in sys.path:
        sys.path.append(here)
    import pspsym
    try:
        result = pspsym.symbolize(elf, text, module, every)
    except pspsym.SymError as e:
        raise PspError(str(e)) from None
    return json.dumps(result, indent=1) if o_json else "\n".join(pspsym.render(result))


def make_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(prog="pspdb", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ip")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--usb", dest="link", action="store_const", const="usb", help="USB only")
    g.add_argument("--wifi", dest="link", action="store_const", const="wifi", help="Wi-Fi only")
    g.add_argument("--psplink", dest="link", action="store_const", const="psplink",
                   help="through PSPLink's USB connection (usbhostfs_pc on this PC)")
    ap.set_defaults(link="auto")
    ap.add_argument("--host0", help="PSPLink: usbhostfs_pc's root folder (fast put)")
    ap.add_argument("--port", type=int, help="PSPLink: usbhostfs_pc's base port (its -b, pspsh -p)")
    ap.add_argument("--ms", type=int, default=300, help="press length, ms (games miss shorter ones)")
    ap.add_argument("--json", action="store_true", help="symbolize, profile: machine-readable output")
    ap.add_argument("--all", action="store_true", help="symbolize: every crash in the log")
    ap.add_argument("--module", default="", help="symbolize, profile: the module your ELF is")
    ap.add_argument("--db", help="cheat: the CWCheat database to add the code to")
    ap.add_argument("--elf", help="test, profile: your unstripped ELF, to name functions")
    ap.add_argument("--out", help="test: folder for result.json, junit.xml and pictures (default test-out/NAME); profile: file")
    ap.add_argument("--rate", type=int, default=1000, help="profile: samples per second")
    ap.add_argument("--thread", default="", help="profile: only threads whose name contains this")
    ap.add_argument("--timeout", type=float, help="test: seconds for the whole test")
    ap.add_argument("--update", action="store_true", help="test: save the screen as the reference pictures")
    ap.add_argument("-f", "--follow", action="store_true", help="output: keep following live until Ctrl-C")
    ap.add_argument("cmd")
    ap.add_argument("args", nargs="*")
    return ap


def strip_comment(line: str) -> str:
    """cut a # comment: one at the line start or after a space, outside quotes (x#y and "a #b" stay)"""
    quote = ""
    for i, c in enumerate(line):
        if quote:
            if c == quote:
                quote = ""
        elif c in "'\"":
            quote = c
        elif c == "#" and (i == 0 or line[i - 1].isspace()):
            return line[:i]
    return line


def script_lines(text: str) -> list[tuple[int, list[str]]]:
    """(line number, words) of the commands in a script; quotes group words, # starts a comment"""
    import shlex
    out = []
    for no, line in enumerate(text.splitlines(), 1):
        line = strip_comment(line)
        lex = shlex.shlex(line, posix=True)
        lex.whitespace_split = True
        lex.escape = ""          # keep Windows paths (C:\x) as they are
        lex.commenters = ""
        try:
            words = list(lex)
        except ValueError as e:
            raise PspError(f"line {no}: {e}")
        if words:
            out.append((no, words))
    return out


def sibling(name: str):
    """a module next to this file (python -I leaves the folder out of sys.path)"""
    here = str(Path(__file__).resolve().parent)
    if here not in sys.path:
        sys.path.append(here)
    return __import__(name)


def files_cmd(p: "Psp", module: str, args: list[str]) -> None:
    """saves (pspsaves.py), plugins (pspplugins.py)"""
    mod = sibling(module)
    try:
        mod.run(p, args)
    except (mod.Error, OSError) as e:
        raise PspError(str(e))


SCAN_FILE = "pspdb-scan.bin"


def scan_cmd(p: "Psp", args: list[str]) -> None:
    pspscan = sibling("pspscan")
    usage = ("usage: pspdb scan new [8|16|32|float] [VALUE] | eq|ne|gt|lt VALUE | changed | same | "
             "up [BY] | down [BY] | undo | list [N]")
    if not args:
        raise PspError(usage)
    op, rest = args[0], args[1:]
    path = Path(SCAN_FILE)
    undo = Path(SCAN_FILE + ".undo")
    try:
        if op == "undo":
            if rest:
                raise PspError(usage)
            if not undo.is_file():
                raise PspError("scan: nothing to undo")
            os.replace(undo, path)
            scan = pspscan.Scan.load(path)
        elif op == "new":
            if len(rest) > 2:
                raise PspError(usage)
            kind = pspscan.type_of(rest[0]) if rest else "32"
            value = pspscan.text_value(rest[1], kind) if len(rest) == 2 else None
            user = [x for x in p.mem()["partitions"] if x["pid"] == 2]     # a game's memory
            if not user:
                raise PspError("scan: the PSP did not report its user memory")
            scan = pspscan.Scan.new(p.peek, user[0]["start"], user[0]["size"], kind, value)
            scan.game = p.info().get("game", "")
        else:
            scan = pspscan.Scan.load(path)
            if op != "list":
                if len(rest) > 1 or op not in pspscan.OPS:
                    raise PspError(usage)
                value = pspscan.text_value(rest[0], scan.kind) if rest else None
                game = p.info().get("game", "")
                if game != scan.game:
                    print(f"note: the scan was started in {scan.game or '?'}, the PSP now runs {game or '?'}",
                          file=sys.stderr)
                scan.refine(p.peek, op, value)
        if op not in ("list", "undo"):
            # the new state is written in full first: stopped at any point, there is still a scan file
            new = Path(SCAN_FILE + ".new")
            scan.save(new)
            if path.is_file():
                sibling("pspfiles").write_local(undo, path.read_bytes())
            os.replace(new, path)
        show = 20
        if op == "list" and rest:
            if len(rest) > 1 or not rest[0].isdigit():
                raise PspError(usage)
            show = int(rest[0])
        print(f"{scan.count} address(es), {scan.label}")
        if op == "list" or scan.count <= show:
            found = scan.peek_first(p.peek, show) if op == "list" else scan.first(show)
            for addr, value in found:
                print(f"  {addr:08X}  {scan.show(value)}")
    except pspscan.ScanError as e:
        raise PspError(str(e))


def poke_cmd(p: "Psp", cmd: str, args: list[str]) -> None:
    pspscan = sibling("pspscan")
    try:
        if cmd == "freeze" and (not args or args[0] == "off"):
            if not args:
                frozen = p.freeze(FREEZE_LIST)
                for addr, value, width in frozen:
                    print(f"  {addr:08X}  {value}  0x{value:0{width * 2}X}")
                print(f"{len(frozen)} frozen")
            elif len(args) <= 2:
                if len(args) == 2:
                    p.freeze(FREEZE_REMOVE, pspscan.address(args[1], 1))
                else:
                    p.freeze(FREEZE_CLEAR)
                print("ok")
            else:
                raise PspError("usage: pspdb freeze off [ADDR]")
            return
        top = 4 if cmd == "cheat" else 3
        if not 2 <= len(args) <= top:
            raise PspError(f"usage: pspdb {cmd} ADDR VALUE [8|16|32|float]" + (" [NAME]" if cmd == "cheat" else ""))
        kind = pspscan.type_of(args[2]) if len(args) > 2 else "32"
        width = pspscan.WIDTHS[kind]
        addr, value = pspscan.address(args[0], width), pspscan.bits(args[1], kind)
        if cmd == "cheat":
            name = args[3] if len(args) > 3 else f"{addr:08X}"
            lines = pspscan.cheat_lines(addr, value, width, name)
            if p.db:
                cheat_db_add(p, p.db, lines)
            else:
                print("\n".join(lines))
            return
    except pspscan.ScanError as e:
        raise PspError(str(e))
    if cmd == "poke":
        p.poke(addr, value, width)
    else:
        p.freeze(FREEZE_ADD, addr, value, width)
    print("ok")


def bench_cmd(p: "Psp", args: list[str]) -> None:
    """Latency and throughput of the active link, for a baseline and before/after a change.

    bench [N] [MIB] [GAP_MS]
      N       round trips to time for latency (default 30; 0 skips)
      MIB     payload size for the up/down throughput test (default 1; 0 skips)
      GAP_MS  idle gap between latency pings (default 60). A gap lets the radio settle
              between requests, so the number matches real input lag rather than a warm pipe;
              GAP 0 measures back-to-back round trips.
    """
    import statistics
    pings, size_mib, gap_ms = 30, 1.0, 60.0
    try:
        if len(args) >= 1:
            pings = int(args[0])
        if len(args) >= 2:
            size_mib = float(args[1])
        if len(args) >= 3:
            gap_ms = float(args[2])
        if len(args) > 3:
            raise ValueError
    except ValueError:
        raise PspError("usage: pspdb bench [N] [MIB] [GAP_MS]")
    if pings < 0 or size_mib < 0 or gap_ms < 0:
        raise PspError("usage: pspdb bench [N] [MIB] [GAP_MS]")

    text = p.ping1()            # connect, and warn on a plugin/tool version mismatch, before timing
    print(text.strip())

    if pings:
        rtt: list[float] = []
        loss = 0
        for i in range(pings):
            if i and gap_ms:
                time.sleep(gap_ms / 1000.0)
            t = time.perf_counter()
            try:
                p.request(CMD_PING)
            except (PspError, OSError):
                loss += 1
                continue
            rtt.append((time.perf_counter() - t) * 1000.0)
        if rtt:
            rtt.sort()
            pct = lambda q: rtt[min(len(rtt) - 1, int(q * len(rtt)))]
            jitter = f"  jitter {statistics.pstdev(rtt):.1f}" if len(rtt) > 1 else ""
            print(f"latency ({len(rtt)}/{pings} ok, {loss} lost, {gap_ms:.0f} ms gap):")
            print(f"  min {rtt[0]:.1f}  median {statistics.median(rtt):.1f}  "
                  f"p90 {pct(0.90):.1f}  p95 {pct(0.95):.1f}  max {rtt[-1]:.1f} ms{jitter}")
        else:
            print(f"latency: all {pings} pings lost")

    if size_mib:
        size = int(size_mib * 1024 * 1024)
        data = os.urandom(size)
        path = f"{p.root()}/PSP/pspdb-bench.tmp"
        got = b""
        try:
            t = time.perf_counter()
            p.put_file(data, path, verify=False)
            up = time.perf_counter() - t
            t = time.perf_counter()
            got = p.get_file(path)
            down = time.perf_counter() - t
        finally:
            try:
                p.delete(path)
            except (PspError, OSError):
                pass
        mb = size / 1e6
        print(f"throughput ({mb:.1f} MB):")
        print(f"  up   (PC->PSP) {mb / up:5.2f} MB/s  ({up:.1f} s)")
        print(f"  down (PSP->PC) {mb / down:5.2f} MB/s  ({down:.1f} s)"
              + ("" if got == data else "   [DATA MISMATCH — transfer is corrupt]"))


def replace_file(path: Path, data: bytes) -> None:
    """write a whole file, or leave the old one as it was"""
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_bytes(data)
    os.replace(tmp, path)


def cheat_db_backup(p: "Psp", db: str, size: int) -> None:
    """PATH.bak on the PSP, made once and known to be whole"""
    folder, name = db.rsplit("/", 1)
    have = [e for e in p.list_dir(folder + "/") if e[2].lower() == name.lower() + ".bak"]
    if have:
        # 2.12.1 and older copied straight to .bak, so a power loss could cut it short. It is smaller
        # than the database by our own codes only, which add very little
        if size - have[0][1] > min(64 * 1024, max(size // 2, 4096)):
            raise PspError(f"cheat --db: {db}.bak is much smaller than {db}; check it, "
                           "then delete or rename it")
        return
    pspfiles = sibling("pspfiles")
    bak = db + ".bak"
    try:
        # copied under another name first: a .bak that exists is then a whole one
        part = bak + ".tmp" if pspfiles.supported(p) else bak
        src, dst = encoded(db), encoded(part)
        done = False
        try:
            st, _ = p.request(CMD_COPY, len(src), len(dst), extra=src + dst)
            if st != size:
                raise PspError(f"cheat --db: cannot back up {db}: {st & 0xFFFFFFFF:#x} (is the card full?)")
            if part != bak:
                pspfiles.rename(p, part, bak)
            done = True
        finally:
            if not done:                     # a half-made copy would pass for the backup next time
                try:
                    p.delete(part)
                except (OSError, PspError):
                    print(f"note: delete {part} by hand, it is not complete", file=sys.stderr)
    except pspfiles.Error as e:
        raise PspError(str(e))


def cheat_db_add(p: "Psp", db: str, lines: list[str]) -> None:
    """add a code to a CWCheat database under the running game's ID"""
    pspscan = sibling("pspscan")
    game = p.info().get("game", "")
    if not re.fullmatch(r"[A-Z]{4}-?\d{5}", game):
        raise PspError(f"cheat --db: start the game first (the PSP runs {game or 'no game'!r})")
    if not re.match(r"(ms0|ef0):", db, re.I):
        path, bak = Path(db), Path(db + ".bak")
        old = path.read_bytes() if path.is_file() else b""
        if old and not bak.exists():
            replace_file(bak, old)
        replace_file(path, pspscan.db_add(old, game, lines))
    else:
        if "/" not in db:
            raise PspError("cheat --db: give the path as ms0:/folder/file")
        old = p.get_file(db)
        cheat_db_backup(p, db, len(old))
        pspfiles = sibling("pspfiles")
        try:
            pspfiles.put_whole(p, pspscan.db_add(old, game, lines), db)
        except (OSError, PspError, pspfiles.Error) as e:
            raise PspError(f"{e}; the original database is in {db}.bak")
    print(f"added to {db} under {pspscan.db_id(game)}")


def run_line(p: "Psp", words: list[str], ms: int) -> None:
    """one line of a script or test scenario: a pspdb command"""
    try:
        o = make_parser().parse_args(["--ms", str(ms), *words])
    except SystemExit:
        raise PspError("cannot parse the line")
    if o.ip or o.link != "auto" or o.host0 or o.port:
        raise PspError("--ip/--usb/--wifi/--psplink/--host0/--port are not allowed inside a script "
                       "(give them to pspdb itself)")
    if o.cmd in ("script", "find", "test", "symbolize"):
        raise PspError(f"{o.cmd} cannot run inside a script")
    try:
        p.db, p.opts = o.db, o
        rc = command(p, o.cmd, o.args, o.ms)
    except (OSError, ValueError, struct.error, zlib.error) as e:
        p.close()
        raise PspError(str(e))
    if rc:
        raise PspError(f"unknown command {o.cmd!r}")


def run_test(o: argparse.Namespace) -> int:
    """pspdb test SCENARIO: see pc/psptest.py for the scenario and the exit codes"""
    here = str(Path(__file__).resolve().parent)     # python -I leaves it out of sys.path
    if here not in sys.path:
        sys.path.append(here)
    import pspsym
    import psptest
    if len(o.args) != 1:
        print("error: usage: pspdb test SCENARIO", file=sys.stderr)
        return psptest.SETUP
    scenario = Path(o.args[0])
    out = Path(o.out) if o.out else Path("test-out") / scenario.stem
    psp = Psp(o.ip, o.link)
    try:
        (out / "result.json").unlink(missing_ok=True)   # an old "passed" must not outlive this run
        (out / "junit.xml").unlink(missing_ok=True)
        lines = script_lines(scenario.read_text(encoding="utf-8-sig"))
        test = psptest.Test(scenario, lines, psp, lambda words: run_line(psp, words, o.ms), png,
                            lambda elf, text: pspsym.symbolize(elf, text, o.module), out,
                            update=o.update, timeout=o.timeout, elf=o.elf)
        code = test.run(watchdog=True)
    except (psptest.ScenarioError, PspError, OSError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        return psptest.SETUP
    finally:
        psp.close()
    if test.crash:
        if "stack" in test.crash:
            print("\n".join(pspsym.render(test.crash["stack"])))
        else:
            print(test.crash["log"])
            print(test.crash.get("symbolize_error") or "(give the scenario `elf PATH` for function names)")
    error = test.result["error"]
    print(f"test {test.result['result'].upper()}{': ' + error if error else ''}  ({out / 'result.json'})")
    return code


def run_script(p: "Psp", path: Path, ms: int) -> None:
    try:
        text = path.read_text(encoding="utf-8-sig")
    except OSError as e:
        raise PspError(f"cannot read script {path}: {e}")
    lines = script_lines(text)
    t0 = time.monotonic()
    for no, words in lines:
        where = f"{path.name}:{no}"
        print(f"[{time.monotonic() - t0:6.1f}] > {' '.join(words)}", flush=True)
        if words[0] == "sleep":
            if len(words) != 2:
                raise PspError(f"{where}: usage: sleep SECONDS")
            try:
                sec = float(words[1])
            except ValueError:
                raise PspError(f"{where}: sleep: not a number: {words[1]!r}")
            time.sleep(max(0.0, sec))
            continue
        try:
            run_line(p, words, ms)
        except PspError as e:
            raise PspError(f"{where}: {e}")
    print(f"script done: {len(lines)} commands, {time.monotonic() - t0:.1f} s")


def macro_module():
    here = str(Path(__file__).resolve().parent)     # python -I leaves it out of sys.path
    if here not in sys.path:
        sys.path.append(here)
    import pspmacro
    return pspmacro


def record_cmd(p: "Psp", args: list[str]) -> None:
    usage = "usage: pspdb record FILE SECONDS | record start | record stop FILE"
    pspmacro = macro_module()

    def save(path: str) -> None:
        p.macro(MACRO_STOP)
        data = p.macro(MACRO_READ)[1]
        if not data:
            raise PspError("record: nothing was recorded (record start first)")
        Path(path).write_text(pspmacro.to_text(data, BUTTONS), encoding="utf-8")
        print(f"{path}: {pspmacro.seconds(data):.1f} s, {len(data) // pspmacro.STEP.size} steps")

    if args == ["start"]:
        p.macro(MACRO_RECORD)
        print("recording; `pspdb record stop FILE` saves it")
    elif len(args) == 2 and args[0] == "stop":
        save(args[1])
    elif len(args) == 2:
        try:
            limit = int(args[1])
        except ValueError:
            raise PspError(usage)
        if not 1 <= limit <= 3600:
            raise PspError("record: 1 to 3600 seconds")
        p.macro(MACRO_RECORD, limit)
        print(f"recording {limit} s")
        p.close()
        time.sleep(limit * 1.001 + 0.3)      # the PSP counts 59.94 vblanks a second
        save(args[0])
    else:
        raise PspError(usage)


def replay_cmd(p: "Psp", args: list[str]) -> None:
    if len(args) != 1:
        raise PspError("usage: pspdb replay FILE | replay stop")
    if args[0] == "stop":
        p.macro(MACRO_STOP)
        print("ok")
        return
    pspmacro = macro_module()
    try:
        data = pspmacro.from_text(Path(args[0]).read_text(encoding="utf-8-sig"), parse_buttons)
    except pspmacro.MacroError as e:
        raise PspError(f"replay: {args[0]}: {e}")
    size = pspmacro.CHUNK * pspmacro.STEP.size
    for i in range(0, len(data), size):
        p.macro(MACRO_LOAD, i // pspmacro.STEP.size, data[i:i + size])
    p.macro(MACRO_PLAY)
    length = pspmacro.seconds(data)
    print(f"replaying {length:.1f} s")
    try:
        p.close()           # the PSP serves one client at a time: leave room for `replay stop`
        time.sleep(length)
        end = time.monotonic() + 10
        while p.macro_status()[0] == MACRO_PLAYING:
            if time.monotonic() > end:
                raise PspError("replay: still running (replay stop)")
            p.close()
            time.sleep(0.2)
    except KeyboardInterrupt:
        p.macro(MACRO_STOP)
        raise
    print("ok")


def command(p: "Psp", cmd: str, args: list[str], ms: int) -> int:
    """Run one command; 2 = unknown command. Errors raise PspError."""
    if cmd in ("shot", "put", "get", "rm", "run", "load", "view", "video", "press", "info", "ls", "mkdir") and not Psp._version_warned:
        try:
            p.ping1()           # one cheap round trip: warns when plugin and tool are from different releases
        except (PspError, OSError) as e:
            if getattr(e, "refused", False):    # the password: the command would only fail the same way
                raise
    if cmd == "ping":
        print(p.ping())
    elif cmd == "shot":
        path = Path(args[0]) if args else SHOTS / "latest.png"
        t = time.monotonic()
        p.shot(path)
        print(f"{path} ({time.monotonic() - t:.1f} s)")
    elif cmd == "press":
        if not args:
            raise PspError("press what? e.g. pspdb press x")
        for spec in args:
            press_or_home(p, parse_buttons(spec), ms)
        print("ok")
    elif cmd == "hold":
        if len(args) != 2:
            raise PspError("usage: pspdb hold BUTTON MS")
        press_or_home(p, parse_buttons(args[0]), int(args[1]))
        print("ok")
    elif cmd == "stick":
        if len(args) != 3:
            raise PspError("usage: pspdb stick X Y MS   (X, Y from -1 to 1)")
        x, y = stick_value(args[0]), stick_value(args[1])
        p.input(0, int(args[2]), x | (y << 8) | (1 << 16))
        print("ok")
    elif cmd == "release":
        p.input(0, 0)
        print("ok")
    elif cmd == "get":
        if not args:
            raise PspError("usage: pspdb get PSP_PATH [file]")
        name = args[1] if len(args) > 1 else args[0].rsplit("/", 1)[-1]
        if not name or name.endswith(":"):
            raise PspError(f"get: {args[0]!r} names no file; give a file (get copies one file, not a folder)")
        out = Path(name)
        data = p.get_file(args[0])
        try:
            if out.exists() and not out.is_file():      # a device (NUL); a folder is refused here
                out.write_bytes(data)
            else:
                sibling("pspfiles").write_local(out, data)
        except OSError as e:
            raise PspError(f"cannot write {out}: {e}")
        print(f"{out} ({len(data)} bytes)")
    elif cmd == "put":
        if len(args) != 2:
            raise PspError("usage: pspdb put file|folder PSP_PATH")
        src = Path(args[0])
        if src.is_dir():
            t = time.monotonic()
            sent, skipped = p.put_tree(src, args[1])
            print(f"sent {sent}, skipped {skipped} (same size), sizes checked ({time.monotonic() - t:.0f} s)")
        else:
            data = src.read_bytes()
            p.put_file(data, args[1])
            print(f"verify: OK {len(data)}")
    elif cmd == "screen":
        if len(args) != 1 or args[0] not in ("on", "off"):
            raise PspError("usage: pspdb screen on|off")
        st, _ = p.request(CMD_SCREEN, 1 if args[0] == "on" else 0)
        if st < 0:
            raise PspError("screen control not available on this firmware")
        print("ok")
    elif cmd == "bright":
        if len(args) != 1:
            raise PspError("usage: pspdb bright LEVEL  (a level 0..3, or a percentage like 50%)")
        a = args[0]
        if a.endswith("%"):
            try:
                value = int(a[:-1])
            except ValueError:
                raise PspError("usage: pspdb bright LEVEL  (a level 0..3, or a percentage like 50%)")
            if not 0 <= value <= 100:
                raise PspError("a brightness percentage is 0..100")
            raw = BRIGHT_RAW
        else:
            try:
                value = int(a)
            except ValueError:
                raise PspError("usage: pspdb bright LEVEL  (a level 0..3, or a percentage like 50%)")
            if not 0 <= value <= 3:
                raise PspError("a brightness level is 0..3 (or give a percentage like 50%)")
            raw = BRIGHT_LEVEL
        st, _ = p.request(CMD_BRIGHT, value, raw)
        if st < 0:
            raise PspError("brightness control needs plugin 2.18 or newer")
        print(f"ok (brightness {st})")
    elif cmd == "panel":
        if len(args) != 1 or args[0] not in ("on", "off"):
            raise PspError("usage: pspdb panel on|off")
        st, _ = p.request(CMD_PANEL, 1 if args[0] == "on" else 0)
        if st < 0:
            raise PspError("panel control needs plugin 2.18 or newer")
        print("ok")
    elif cmd == "wait":
        wait_cmd(p, float(args[0]) if args else 120)
    elif cmd == "mkdir":
        if len(args) != 1:
            raise PspError("usage: pspdb mkdir PSP_DIR")
        p.mkdir(args[0])
        print("ok")
    elif cmd == "info":
        for k, v in p.info().items():
            print(f"{k}={v}")
    elif cmd == "battery":
        last = int(args[0]) if args else 15
        if not any(name == "battery.csv" for _, _, name in p.list_dir(p.at(BATTERY_CSV).rsplit("/", 1)[0])):
            raise PspError("no battery log on the PSP yet (battery_log=0 in pspdb.ini, "
                           "or the plugin has not run a minute since the update)")
        data = p.get_file(p.at(BATTERY_CSV))
        local = Path(__file__).resolve().parent.parent / "battery" / "battery.csv"
        local.parent.mkdir(exist_ok=True)
        local.write_bytes(data)
        print("\n".join(battery_report(data.decode("ascii", "replace"), last)))
        print(f"full log: {local}")
    elif cmd == "reboot":
        mode = args[0] if args else "xmb"
        if mode not in REBOOT_MODES:
            raise PspError("usage: pspdb reboot [xmb|cold|off]")
        p.reboot(mode)
        print({"xmb": "ok, back in the XMB; the plugin answers again in ~1 min",
               "cold": "ok, rebooting; the plugin answers again in ~1 min",
               "off": "ok, powering off"}[mode])
    elif cmd == "run":
        if len(args) != 1:
            raise PspError("usage: pspdb run PSP_PATH (EBOOT.PBP, .iso or .cso)")
        p.run(args[0])
        print("ok, starting")
    elif cmd == "plugins":
        files_cmd(p, "pspplugins", args)
    elif cmd == "saves":
        files_cmd(p, "pspsaves", args)
    elif cmd == "settings":
        ark_cmd(p, p.at(SETTINGS_TXT), args)
    elif cmd == "log":
        n = int(args[0]) if args else 40
        text = p.get_file(p.at(PLUGIN_LOG)).decode("utf-8", "replace")
        print("\n".join(text.splitlines()[-n:]))
    elif cmd == "output":
        # -f / --follow is a parsed flag (p.opts.follow); also accept a trailing
        # "-f" left in args, in case this came via `pspdb script` word-splitting.
        follow = getattr(p.opts, "follow", False)
        if args and args[0] in ("-f", "--follow"):
            follow = True
            args = args[1:]
        if args:
            raise PspError("usage: pspdb output [-f]")
        output_cmd(p, follow)
    elif cmd == "crash":
        what = args[0] if args else "last"
        if len(args) > 1 or what not in ("last", "all", "clear"):
            raise PspError("usage: pspdb crash [all|clear]")
        folder, _, name = p.at(CRASH_LOG).rpartition("/")
        if not any(n.lower() == name for _d, _s, n in p.list_dir(folder)):
            print("no crashes logged (crash.log is not there)")
        elif what == "clear":
            p.delete(p.at(CRASH_LOG))
            print("ok, crash.log deleted")
        else:
            text = p.get_file(p.at(CRASH_LOG)).decode("utf-8", "replace").strip()
            if what == "last" and "=== crash" in text:
                text = "=== crash" + text.rsplit("=== crash", 1)[1]
            print(text)
    elif cmd == "ls":
        if len(args) != 1:
            raise PspError("usage: pspdb ls PSP_DIR")
        for is_dir, size, name in sorted(p.list_dir(args[0]), key=lambda e: (not e[0], e[2].lower())):
            print(f"{'D' if is_dir else 'F'} {size:>11} {name}")
    elif cmd == "rm":
        if not args:
            raise PspError("usage: pspdb rm PSP_PATH [...]")
        for spec in args:
            folder, _, pattern = spec.rpartition("/")
            folder = folder or "ms0:"
            if "*" in pattern or "?" in pattern:
                import fnmatch
                mask = pattern.lower().replace("[", "[[]")     # [EU] is part of the name, not a set
                names = [n for d, _s, n in p.list_dir(folder + "/")
                         if not d and fnmatch.fnmatch(n.lower(), mask)]
                if not names:
                    print(f"{spec}: nothing matches")
                targets = [f"{folder}/{n}" for n in names]
            else:
                targets = [spec]
            for t in targets:
                p.delete(t)
                print(f"deleted {t}")
    elif cmd == "ps":
        which = args[0] if args and args[0] in ("m", "t") else ""
        flt = " ".join(args[1:] if which else args)
        print("\n".join(ps_text(*p.ps(), which, flt)))
    elif cmd == "modlog":
        if args and args[0] == "save":
            if len(args) != 2:
                raise PspError("usage: pspdb modlog save FILE.json")
            replace_file(Path(args[1]), json.dumps(p.modlog(), indent=1).encode())
            print(f"saved {args[1]}")
        else:
            print("\n".join(modlog_text(p.modlog(), " ".join(args))))
    elif cmd == "mem":
        if args and args[0] == "save":
            if len(args) != 2:
                raise PspError("usage: pspdb mem save FILE.json")
            m = p.mem()
            mods, threads = p.ps()
            m["threads"] = thread_dicts(threads)
            m["modules"] = module_dicts(mods)
            m["time"] = time.strftime("%Y-%m-%d %H:%M:%S")
            Path(args[1]).write_text(json.dumps(m, indent=1))
            print(f"{args[1]}: {len(m['partitions'])} partitions, {len(m['blocks'])} blocks, "
                  f"{len(m['threads'])} threads, {len(m['modules'])} modules")
        elif len(args) > 1 or (args and args[0] != "all"):
            raise PspError("usage: pspdb mem [all] | pspdb mem save FILE.json")
        else:
            print("\n".join(mem_text(p.mem(), bool(args))))
    elif cmd == "peek":
        if len(args) not in (2, 3):
            raise PspError("usage: pspdb peek ADDR LEN [FILE]  (hex; e.g. peek 08800000 100)")
        try:
            addr, length = int(args[0], 16), int(args[1], 16)
        except ValueError:
            raise PspError("peek: ADDR and LEN are hex numbers")
        data = p.peek(addr, length)
        if len(args) == 3:
            Path(args[2]).write_bytes(data)
            print(f"{args[2]}: {len(data)} bytes from {addr:08X}")
        else:
            print("\n".join(hexdump(data, addr)))
    elif cmd == "scan":
        scan_cmd(p, args)
    elif cmd == "record":
        record_cmd(p, args)
    elif cmd == "replay":
        replay_cmd(p, args)
    elif cmd in ("poke", "freeze", "cheat"):
        poke_cmd(p, cmd, args)
    elif cmd == "trace":
        op = args[0] if args else "show"
        if op == "start":
            st = p.trace_cmd(TRACE_START, int(args[1]) if len(args) > 1 else 0)
            why = {-1: "plugin older than 2.7?", -2: "no kernel memory for the buffer",
                   -3: "no functions could be hooked"}.get(st, "")
            if st <= 0:
                raise PspError(f"trace start failed: {st} ({why})")
            print(f"recording, {st} functions hooked")
        elif op == "stop":
            p.trace_cmd(TRACE_STOP)
            print("stopped")
        elif op == "status":
            s = p.trace_status()
            print(f"{'recording' if s['armed'] else 'stopped'}: {s['count']} of {s['capacity']} records, "
                  f"{s['dropped']} dropped, {s['hooks']} functions hooked, buffer at {s['buffer']:08X}")
        else:
            rest = args[1:] if op == "show" else args
            if len(rest) > 1:
                raise PspError("usage: pspdb trace start [KB] | stop | status | [show] [FILE.json]")
            s = p.trace_status()
            recs = p.trace_read()
            if rest:
                Path(rest[0]).write_text(json.dumps({"status": s, "records": recs}, indent=1))
            print("\n".join(trace_text(recs)))
            print(f"{len(recs)} records, {s['dropped']} dropped" + (f"; saved to {rest[0]}" if rest else ""))
    elif cmd == "profile":
        pspprof = sibling("pspprof")
        try:
            pspprof.command(p, args, p.opts)
        except (pspprof.ProfError, pspprof.pspsym.SymError) as e:
            raise PspError(str(e)) from None
    elif cmd == "load":
        if not args or len(args) > 2 or (len(args) == 2 and args[1] != "stop"):
            raise PspError("usage: pspdb load PSP_PATH.prx [stop]")
        if not args[0].lower().endswith(".prx"):
            raise PspError("load: only .prx files")
        stop = len(args) == 2
        uid = p.load(args[0], stop)
        print("stopped and unloaded" if stop else f"loaded and started, module id {uid:08X}")
    elif cmd == "view":
        half = "full" not in args
        rest = [a for a in args if a != "full"]
        if len(rest) > 1 or (rest and not rest[0].isdigit()):
            raise PspError("usage: pspdb view [full] [N]")
        view(p, half, int(rest[0]) if rest else 0)
    elif cmd == "video":
        half = "full" not in args
        rest = [a for a in args if a != "full"]
        try:
            seconds = float(rest[1]) if len(rest) == 2 else 0.0
        except ValueError:
            seconds = -1.0
        if not 1 <= len(rest) <= 2 or not seconds >= 0:
            raise PspError("usage: pspdb video FILE [SECONDS] [full]")
        video(p, Path(rest[0]), seconds, half)
    elif cmd == "home":
        st, _ = p.request(CMD_HOME)
        if st < 0:
            raise PspError(f"home not available ({st})")
        print("ok")
    elif cmd == "exit":
        # the game (and our server in it) usually goes away before replying
        try:
            st, _ = p.request(CMD_EXIT)
        except (OSError, PspError) as e:
            if not getattr(e, "sent", False):       # the PSP was never asked
                raise PspError(f"exit not sent: {e}")
            st = 0
        if st < 0:
            raise PspError(f"exit failed ({st}); in the XMB already?")
        print("ok, back in the XMB in ~1.5 min")
    elif cmd == "fps":
        if len(args) > 1:
            raise PspError("usage: pspdb fps [SECONDS]")
        try:
            sec = float(args[0]) if args else 1.0
        except ValueError:
            raise PspError(f"fps: not a number: {args[0]!r}")
        if not 0.1 <= sec <= 10:
            raise PspError("fps: from 0.1 to 10 seconds")
        fps, flips, vblanks, real = p.fps(sec)
        print(f"{fps:.1f} fps ({flips} frame changes in {vblanks} vblanks, {real:.2f} s)"
              + ("; 0 = still screen, or drawn in place without flipping buffers" if flips == 0 else ""))
    elif cmd == "bench":
        bench_cmd(p, args)
    elif cmd == "usb":
        if len(args) != 1 or args[0] not in ("storage", "back"):
            raise PspError("usage: pspdb usb storage|back")
        mode = USB_STORAGE if args[0] == "storage" else USB_LINK
        st, _ = p.request(CMD_USB, mode)
        if st < 0:
            raise PspError(f"usb {args[0]}: {USB_ERRORS.get(st, st)}")
        if mode == USB_STORAGE:
            print("ok: in a few seconds the Memory Stick shows up on the PC as a drive.\n"
                  "Eject it on the PC, then `pspdb usb back` (over Wi-Fi) or unplug the cable.")
        else:
            print("ok: the Memory Stick is the PSP's again; the USB debug link is back in a few seconds")
        p.close()            # the USB link goes down either way
    elif cmd == "script":
        if len(args) != 1:
            raise PspError("usage: pspdb script FILE")
        run_script(p, Path(args[0]), ms)
    else:
        return 2
    # the PSP leaves (reboot, launch, exit): the next command connects again
    if cmd in ("reboot", "run", "exit"):
        p.close()
        p.left_at = time.time()
        save_state("left_at", p.left_at)
    return 0


def _tcp_up(p: "Psp") -> bool:
    if not p.ip:
        return False
    try:
        socket.create_connection((p.ip, TCP_PORT), timeout=1).close()
        return True
    except OSError:
        return False


def wait_cmd(p: "Psp", limit: float) -> None:
    t = time.monotonic()
    # reboot/run/exit act a moment after replying, and an exit to the XMB takes a
    # while: first see the old instance go away, so the wait does not catch it
    if p.left_at is not None:
        end = p.left_at + 30
        while time.time() < end and ((p.want in ("usb", "auto") and usb_present())
                                     or (p.want in ("wifi", "auto") and _tcp_up(p))):
            time.sleep(0.5)
        p.left_at = None
        save_state("left_at", None)
    misses = 0          # tries over Wi-Fi that found nothing at p.ip
    while True:
        if p.want == "psplink" or (p.want == "auto" and psplink_up()):
            try:
                p.close()
                p.link = PspLinkLink(sync_s=3)
                break
            except PspError:
                pass                           # usbhostfs_pc runs, the plugin is not on its channel yet
        if p.want in ("usb", "auto"):
            try:
                p.close()
                p.link = UsbLink()
                break
            except UsbUnavailable as e:
                if p.want == "usb" and e.plugged:
                    raise PspError(str(e))
            except PspError:
                pass                           # on the bus, not serving yet
        if p.want in ("wifi", "auto"):
            # no address known yet, or the known one stays silent (DHCP gave the PSP another): look on the LAN
            if not p.ip or (not p.explicit and misses % 5 == 4):
                hits = discover(1.0)
                if hits:
                    p.ip = hits[0][0]
            if _tcp_up(p):
                break
            misses += 1
        if time.monotonic() - t > limit:
            raise PspError(f"no answer in {limit:.0f} s")
        time.sleep(1)
    print(f"{time.monotonic() - t:.0f} s: {p.ping()}")


def main(argv: list[str]) -> int:
    ap = make_parser()
    try:
        o = ap.parse_args(argv)
    except SystemExit as e:
        if e.code and "test" in argv:       # argparse's 2 would read as "a program crashed"
            return 4
        raise

    if o.cmd == "find":
        hits = discover()
        if not hits:
            print("PSP not found (no reply to broadcast)")
            return 1
        for ip, info in hits:
            print(ip, info)
        save_ip(hits[0][0])
        return 0

    if o.cmd == "password":                 # this PC's own setting: no PSP needed
        if len(o.args) > 1:
            print("error: usage: pspdb password [WORD|-]", file=sys.stderr)
            return 1
        if o.args:
            word = None if o.args[0] == "-" else o.args[0].strip(" \t")
            if word is not None and not 0 < len(word.encode("utf-8")) <= 63:
                print("error: the PSP takes a password of 1 to 63 bytes", file=sys.stderr)
                return 1
            save_state("password", word)
            if load_state().get("password") != word:
                print(f"error: cannot write {STATE_FILE}", file=sys.stderr)
                return 1
            print("forgotten" if word is None else f"remembered in {STATE_FILE} (plain text)")
        else:
            print("from PSPDB_PASSWORD" if os.environ.get("PSPDB_PASSWORD") else
                  "set" if load_state().get("password") else "not set")
        return 0

    if o.host0:
        os.environ["PSPDB_HOST0"] = o.host0
    if o.port:
        os.environ["PSPDB_PSPLINK_BASE"] = str(o.port)
    if o.cmd == "symbolize":                # no PSP needed when a saved log is given
        if not 1 <= len(o.args) <= 2:
            print("error: usage: pspdb symbolize ELF [LOG]", file=sys.stderr)
            return 1
        psp = None
        try:
            if len(o.args) == 1:
                psp = Psp(o.ip, o.link)
                text = psp.get_file(psp.at(CRASH_LOG)).decode("utf-8", "replace")
            elif o.args[1] == "-":
                text = sys.stdin.read()
            else:
                text = Path(o.args[1]).read_text("utf-8", "replace")
            print(symbolize(o.args[0], text, o.json, o.module, o.all))
        except (PspError, OSError) as e:
            print(f"error: {e}", file=sys.stderr)
            return 1
        finally:
            if psp:
                psp.close()
        return 0

    if o.cmd == "test":
        return run_test(o)
    p = Psp(o.ip, o.link)
    try:
        p.db, p.opts = o.db, o
        if command(p, o.cmd, o.args, o.ms) == 2:
            ap.print_help()
            return 2
    except PspError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    except UnicodeError as e:               # a file that is not text: not the arguments' fault
        print(f"error: {e}", file=sys.stderr)
        return 1
    except ValueError as e:                 # int("x") and the like
        print(f"error: bad argument to {o.cmd}: {e} (usage: pspdb -h)", file=sys.stderr)
        return 2
    finally:
        p.close()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
