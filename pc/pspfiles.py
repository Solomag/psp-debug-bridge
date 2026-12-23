"""File operations on the PSP that pspsaves.py and pspplugins.py share (used by pspdb.py).

p is pspdb's Psp. Its own errors (PspError, OSError) pass through; ours are Error.
"""
from __future__ import annotations

import hashlib
import os
import re
import struct
import time
from pathlib import Path

CMD_RENAME, CMD_HASH = 45, 46       # rc_protocol.h
PATH_MAX = 199                      # bytes; the plugin drops the link on a longer one (cmds.c)
NOT_FOUND = 0x80010002
BAD_NAME = re.compile(r'[<>:"/\\|?*\x00-\x1f\ufffd]|[. ]$|^$|^(con|prn|aux|nul|com\d|lpt\d)(\.|$)', re.I)


class Error(Exception):
    pass


def supported(p) -> bool:
    """does the plugin have RENAME and HASH (and the PLUGINS.TXT guard)? An older one answers -1"""
    if getattr(p, "file_commands", None) is None:
        p.file_commands = p.request(CMD_RENAME)[0] == -2
    return p.file_commands


def need_support(p) -> None:
    if not supported(p):
        raise Error("the plugin on the PSP is too old for this: update SEPLUGINS/pspdb/ from the release "
                    "this tool came with, then reboot the PSP")


def encoded(path: str) -> bytes:
    enc = path.encode()
    if len(enc) > PATH_MAX:
        raise Error(f"path too long for the PSP: {path}")
    return enc


def safe_name(name: str) -> bool:
    """usable as a file name on the PC as well, and cannot lead out of its folder"""
    return not BAD_NAME.search(name)


def listing(p, folder: str) -> dict[str, tuple[bool, int]]:
    """{name: (is_dir, size)}"""
    encoded(folder + "/")
    return {name: (is_dir, size) for is_dir, size, name in p.list_dir(folder.rstrip("/") + "/")}


def find(names, name: str) -> str | None:
    """the entry as the card spells it (FAT names have no case)"""
    return next((n for n in names if n.lower() == name.lower()), None)


def sha1(p, path: str) -> tuple[int, str]:
    """(size, SHA-1) of a file, read on the PSP"""
    enc = encoded(path)
    for attempt in range(3):
        try:
            st, data = p.request(CMD_HASH, len(enc), extra=enc)
            break
        except Exception:               # harmless to repeat
            p.close()
            if attempt == 2:
                raise
            time.sleep(1)
    if st < 0 or len(data) != 20:
        raise Error(f"cannot read {path}: {st & 0xFFFFFFFF:#x}")
    return st, data.hex()


def rename(p, old: str, new: str, replace: bool = False) -> None:
    """within one folder; with replace the file `new` may exist"""
    a, b = encoded(old), encoded(new)
    try:
        st, _ = p.request(CMD_RENAME, len(a), len(b), int(replace), extra=a + b)
    except Exception:
        # sent, no answer: it may have been done
        p.close()
        time.sleep(1)
        names = listing(p, old.rsplit("/", 1)[0])
        if find(names, old.rsplit("/", 1)[1]) or not find(names, new.rsplit("/", 1)[1]):
            raise
        return
    if st < 0:
        raise Error(f"cannot rename {old} to {new.rsplit('/', 1)[1]}: {st & 0xFFFFFFFF:#x}")


def put_whole(p, data: bytes, path: str) -> None:
    """write a file so that `path` is either the old one or the whole new one"""
    if not supported(p):
        p.put_file(data, path)
        return
    tmp = path + ".new"
    encoded(tmp)
    try:
        p.put_file(data, tmp)           # read back and compared
    except Exception:
        try:
            p.delete(tmp)
        except Exception:
            pass
        raise
    rename(p, tmp, path, replace=True)


def write_local(path: Path, data: bytes) -> None:
    """a file on the PC, on the disk before it gets its name"""
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    with open(tmp, "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


def digest(data: bytes) -> str:
    return hashlib.sha1(data).hexdigest()


def new_stamp(folder: Path, suffix: str = "") -> str:
    """the time now, not yet used in folder"""
    stamp = base = time.strftime("%Y-%m-%d_%H%M%S")
    n = 2
    while (folder / (stamp + suffix)).exists():
        stamp = f"{base}-{n}"
        n += 1
    return stamp


def stamp_text(stamp: str) -> str:
    return f"{stamp[:10]} {stamp[11:13]}:{stamp[13:15]}:{stamp[15:]}"


def pick(stamps: list[str], ref: str, what: str) -> str:
    """a version by number (1 = the oldest), `last`, or the beginning of its date"""
    if not stamps:
        raise Error(f"no {what} on this PC yet")
    if ref == "last":
        return stamps[-1]
    if ref.isdigit() and len(ref) < 4:
        if not 1 <= int(ref) <= len(stamps):
            raise Error(f"no number {ref}: {what} 1 to {len(stamps)}")
        return stamps[int(ref) - 1]
    hits = [s for s in stamps if s == ref] or [s for s in stamps if s.startswith(ref)]
    if len(hits) != 1:
        raise Error(f"{'several' if hits else 'no'} {what} match {ref!r}")
    return hits[0]


def parse_sfo(data: bytes) -> dict[str, str]:
    """the text values of a PARAM.SFO ({} when it is not one)"""
    out: dict[str, str] = {}
    try:
        magic, _ver, keys, values, count = struct.unpack_from("<4s4I", data, 0)
        if magic != b"\0PSF":
            return {}
        for i in range(min(count, 256)):
            koff, fmt, size, _room, voff = struct.unpack_from("<HHIII", data, 20 + 16 * i)
            key = data[keys + koff:data.index(b"\0", keys + koff)].decode("ascii", "replace")
            if fmt == 0x0204:
                raw = data[values + voff:values + voff + size].split(b"\0", 1)[0]
                out[key] = raw.decode("utf-8", "replace")
    except (struct.error, ValueError):
        pass
    return out
