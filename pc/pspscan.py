"""`pspdb scan`: find a value (health, money...) in the PSP's memory by narrowing
down, as cheat engines do. All the work is on the PC: the PSP only sends memory.

A scan starts with every aligned address of the range (or those holding VALUE);
each following step reads the memory again and keeps the addresses that changed
the way you say. The state is kept in a file between the commands.
"""
from __future__ import annotations

import json
import re
import struct
import sys
from array import array
from pathlib import Path
from typing import Callable

RAM_BASE = 0x08800000          # CWCheat offsets count from here
WIDTHS = {"8": 1, "16": 2, "32": 4, "float": 4}
FORMATS = {"8": "B", "16": "H", "32": "I", "float": "f"}
CHUNK = 1024 * 1024            # one peek request while reading a large range
PAGE = 4096
Read = Callable[[int, int], bytes]

OPS = {                        # name: (needs a value, takes an optional one)
    "eq": (True, False), "ne": (True, False), "gt": (True, False), "lt": (True, False),
    "changed": (False, False), "same": (False, False),
    "up": (False, True), "down": (False, True),
}


class ScanError(Exception):
    pass


def number(text: str, width: int) -> int:
    """VALUE as the unsigned number of `width` bytes (negative: two's complement)"""
    bits = width * 8
    try:
        v = int(text, 0)
    except ValueError:
        raise ScanError(f"not a whole number: {text!r} (decimal, or 0x... hex)")
    if not -(1 << (bits - 1)) <= v < (1 << bits):
        raise ScanError(f"{text} does not fit in {bits} bits")
    return v & ((1 << bits) - 1)


def type_of(text: str) -> str:
    if text not in WIDTHS:
        raise ScanError(f"type is 8, 16, 32 or float, not {text!r}")
    return text


def text_value(text: str, kind: str) -> tuple[float, float]:
    """VALUE as (number, tolerance): integers are exact; a float matches to half of
    the last digit typed (100 means 99.5..100.5, 3.5 means 3.45..3.55)"""
    if kind != "float":
        return number(text, WIDTHS[kind]), 0
    m = re.fullmatch(r"[-+]?\d+(?:\.(\d*))?", text)
    if not m:
        raise ScanError(f"not a number: {text!r}")
    return float(text), 0.5 * 10 ** -len(m.group(1) or "")


def bits(text: str, kind: str) -> int:
    """VALUE as the number that goes into memory"""
    if kind != "float":
        return number(text, WIDTHS[kind])
    v = text_value(text, kind)[0]
    try:
        return struct.unpack("<I", struct.pack("<f", v))[0]
    except OverflowError:
        raise ScanError(f"{text} does not fit in a float")


def address(text: str, width: int) -> int:
    try:
        a = int(text, 16)
    except ValueError:
        raise ScanError(f"ADDR is a hex number, not {text!r}")
    if not 0 <= a <= 0xFFFFFFFF:
        raise ScanError(f"ADDR is a 32-bit hex number, not {text!r}")
    if a % width:
        raise ScanError(f"{a:08X} is not aligned to {width} bytes")
    return a


def cheat_lines(addr: int, value: int, width: int, name: str) -> list[str]:
    """a CWCheat code that writes value to addr while it is on"""
    off = addr - RAM_BASE
    if not 0 <= off < 0x10000000:
        raise ScanError(f"{addr:08X} is not in the PSP's user memory")
    kind = {1: 0, 2: 1, 4: 2}[width]
    return [f"_C0 {name}", f"_L 0x{kind:X}{off:07X} 0x{value:08X}"]


def db_id(game: str) -> str:
    """a CWCheat database's spelling of a game ID: ULES-01431"""
    return f"{game[:4]}-{game[-5:]}"


def db_add(old: bytes, game: str, lines: list[str]) -> bytes:
    """the database with the code added at the end of the game's section (made if missing);
    the other bytes stay as they are"""
    nl = b"\r\n" if b"\r\n" in old or not old else b"\n"
    code = nl.join(x.encode("utf-8") for x in lines) + nl
    head = re.search(rb"^(?:\xef\xbb\xbf)?_S[ \t]+" + db_id(game).encode() + rb"[ \t]*\r?$", old, re.M)
    if old and not old.endswith(b"\n"):
        old += nl
    if not head:
        return old + b"_S " + db_id(game).encode() + nl + b"_G " + db_id(game).encode() + nl + code
    following = re.compile(rb"^_S[ \t]", re.M).search(old, head.end())
    at = following.start() if following else len(old)
    return old[:at] + code + old[at:]


def read_all(read: Read, start: int, length: int, progress: bool = True) -> bytearray:
    out = bytearray()
    while len(out) < length:
        n = min(CHUNK, length - len(out))
        out += read(start + len(out), n)
        if progress and length > CHUNK:
            print(f"\rreading {len(out) >> 20} / {length >> 20} MB", end="", file=sys.stderr, flush=True)
    if progress and length > CHUNK:
        print(file=sys.stderr)
    return out


class Scan:
    def __init__(self, start: int, kind: str, memory: bytearray, found: array | None, game: str = ""):
        self.start = start
        self.kind = kind           # 8, 16, 32, float
        self.width = WIDTHS[kind]
        self.memory = memory       # as last read (only the found addresses are sure to be fresh)
        self.found = found         # element numbers; None = every one
        self.game = game           # what ran when the scan started

    @property
    def label(self) -> str:
        return "float" if self.kind == "float" else f"{self.kind}-bit"

    def show(self, value: float) -> str:
        return f"{value:g}" if self.kind == "float" else f"{value}  0x{value:0{self.width * 2}X}"

    @property
    def count(self) -> int:
        return len(self.memory) // self.width if self.found is None else len(self.found)

    def values(self, memory: bytearray | None = None) -> memoryview:
        return memoryview(self.memory if memory is None else memory).cast(FORMATS[self.kind])

    @classmethod
    def new(cls, read: Read, start: int, length: int, kind: str, value: tuple | None = None,
            progress: bool = True) -> "Scan":
        width = WIDTHS[kind]
        length -= length % width
        if start % width or length <= 0:
            raise ScanError(f"bad range {start:08X}+{length:X}")
        s = cls(start, kind, read_all(read, start, length, progress), None)
        if value is not None:
            want, tol = value
            v = s.values()
            if tol:
                s.found = array("I", (i for i, x in enumerate(v) if -tol <= x - want <= tol))
            else:
                s.found = array("I", (i for i, x in enumerate(v) if x == want))
        return s

    def _pages(self) -> list[tuple[int, int]] | None:
        """the parts to read again when little is left: (offset, length); None = read all"""
        if self.found is None or len(self.found) > 4096:
            return None
        ranges: list[list[int]] = []
        for i in self.found:
            a = i * self.width // PAGE * PAGE
            if ranges and a <= ranges[-1][1] + 16 * PAGE:      # close: one request is cheaper than two
                ranges[-1][1] = max(ranges[-1][1], a + PAGE)
            else:
                ranges.append([a, a + PAGE])
        size = sum(min(b, len(self.memory)) - a for a, b in ranges)
        if len(ranges) > 256 or size > len(self.memory) // 4:
            return None
        return [(a, min(b, len(self.memory)) - a) for a, b in ranges]

    def peek_first(self, read: Read, n: int) -> list[tuple[int, int]]:
        """first(n) with the values as they are now (the scan itself is left as it was)"""
        fmt = "<" + FORMATS[self.kind]
        return [(a, struct.unpack(fmt, read(a, self.width))[0]) for a, _ in self.first(n)]

    def refine(self, read: Read, op: str, value: tuple | None = None, progress: bool = True) -> None:
        if op not in OPS:
            raise ScanError(f"unknown scan step {op!r}: {', '.join(OPS)}")
        if OPS[op][0] and value is None:
            raise ScanError(f"scan {op} needs a VALUE")
        if value is not None and not any(OPS[op]):
            raise ScanError(f"scan {op} takes no VALUE")
        pages = self._pages()
        if pages is None:
            memory = read_all(read, self.start, len(self.memory), progress)
        else:
            memory = bytearray(self.memory)
            for off, n in pages:
                memory[off:off + n] = read_all(read, self.start + off, n, False)
        old, new = self.values(), self.values(memory)
        index = range(len(new)) if self.found is None else self.found
        want, tol = value if value is not None else (None, 0)
        if op == "eq":
            keep = (i for i in index if -tol <= new[i] - want <= tol)
        elif op == "ne":
            keep = (i for i in index if not -tol <= new[i] - want <= tol)
        elif op == "gt":
            keep = (i for i in index if new[i] > want)
        elif op == "lt":
            keep = (i for i in index if new[i] < want)
        elif op in ("changed", "same"):
            # the bytes, not the numbers: a NaN is not equal to itself
            a, b = (memoryview(m).cast("B").cast({1: "B", 2: "H", 4: "I"}[self.width]) for m in (self.memory, memory))
            keep = ((i for i in index if a[i] != b[i]) if op == "changed"
                    else (i for i in index if a[i] == b[i]))
        elif op == "up":
            keep = ((i for i in index if new[i] > old[i]) if value is None
                    else (i for i in index if new[i] > old[i] and -tol <= new[i] - old[i] - want <= tol))
        else:
            keep = ((i for i in index if new[i] < old[i]) if value is None
                    else (i for i in index if new[i] < old[i] and -tol <= old[i] - new[i] - want <= tol))
        # a generator: there can be tens of millions, too many for a list
        self.memory, self.found = memory, array("I", keep)

    def first(self, n: int) -> list[tuple[int, int]]:
        """(address, value) of the first n found"""
        v = self.values()
        index = range(min(n, len(v))) if self.found is None else self.found[:n]
        return [(self.start + i * self.width, v[i]) for i in index]

    def save(self, path: Path) -> None:
        head = {"pspdb_scan": 2, "start": self.start, "type": self.kind, "game": self.game, "length": len(self.memory),
                "found": None if self.found is None else len(self.found)}
        with open(path, "wb") as f:
            f.write(json.dumps(head).encode() + b"\n")
            f.write(self.memory)
            if self.found is not None:
                f.write(self.found.tobytes())

    @classmethod
    def load(cls, path: Path) -> "Scan":
        if not path.is_file():
            raise ScanError(f"no scan yet ({path} is not there): start with `pspdb scan new`")
        data = path.read_bytes()
        try:
            end = data.index(b"\n")
            head = json.loads(data[:end])
            if head["pspdb_scan"] != 2:
                raise ValueError
            start, kind, length, n = head["start"], head["type"], head["length"], head["found"]
            memory = bytearray(data[end + 1:end + 1 + length])
            found = None
            if n is not None:
                found = array("I")
                found.frombytes(data[end + 1 + length:])
            if len(memory) != length or kind not in WIDTHS or (found is not None and len(found) != n):
                raise ValueError
        except (ValueError, KeyError, TypeError):
            raise ScanError(f"{path} is not a scan file, or is cut short: start with `pspdb scan new`")
        return cls(start, kind, memory, found, head.get("game", ""))
