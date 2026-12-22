"""Crash log -> functions, source lines and call stack, from your unstripped ELF. No PSP, gdb or binutils.

Relocation: the log names EPC / RA as "module + 0xOFFSET", so the load address of the module is
addr - offset; a PRX ELF is linked at 0, so the offset is also the ELF address. A fixed-address
ELF has base 0. Stack words that point just after a call (jal / jalr) in that module become frames.
"""
from __future__ import annotations

import bisect
import re
import struct
from pathlib import Path


class SymError(Exception):
    pass


class _Reader:
    def __init__(self, data: bytes, pos: int = 0):
        self.d, self.p = data, pos

    def u(self, n: int) -> int:
        v = int.from_bytes(self.d[self.p:self.p + n], "little")
        self.p += n
        return v

    def uleb(self, signed: bool = False) -> int:
        v = shift = 0
        while True:
            b = self.d[self.p]
            self.p += 1
            v |= (b & 0x7F) << shift
            shift += 7
            if not b & 0x80:
                return v - (1 << shift) if signed and b & 0x40 else v

    def cstr(self) -> str:
        e = self.d.index(b"\0", self.p)
        s = self.d[self.p:e].decode("utf-8", "replace")
        self.p = e + 1
        return s


def _cstr_at(data: bytes, off: int) -> str:
    return _Reader(data, off).cstr() if off < len(data) else "?"


def line_table(debug_line: bytes, line_str: bytes = b"", debug_str: bytes = b"") -> list[tuple[int, int, str, int]]:
    """DWARF 2..5 .debug_line -> sorted (start, end, file, line) ranges."""
    out: list[tuple[int, int, str, int]] = []
    pos = 0
    while pos + 4 <= len(debug_line):
        r = _Reader(debug_line, pos)
        length = r.u(4)
        if length == 0 or length >= 0xFFFFFFF0:     # padding, or 64-bit DWARF (not on a PSP)
            break
        pos = r.p + length
        end = min(pos, len(debug_line))
        version = r.u(2)
        if not 2 <= version <= 5:
            continue
        if version >= 5:
            r.u(2)                                  # address size, segment selector size
        program = r.u(4) + r.p
        min_inst = r.u(1)
        if version >= 4:
            r.u(1)                                  # max ops per instruction
        r.u(1)                                      # default is_stmt
        line_base = r.u(1)
        line_base -= 256 if line_base > 127 else 0
        line_range, opcode_base = r.u(1), r.u(1)
        std_len = [r.u(1) for _ in range(opcode_base - 1)]

        def table_v5() -> list[tuple[str, int]]:
            fmt = [(r.uleb(), r.uleb()) for _ in range(r.u(1))]
            entries = []
            for _ in range(r.uleb()):
                path, directory = "?", 0
                for kind, form in fmt:
                    if form == 0x08:
                        val: object = r.cstr()
                    elif form in (0x1F, 0x0E):
                        val = _cstr_at(line_str if form == 0x1F else debug_str, r.u(4))
                    elif form == 0x0F:
                        val = r.uleb()
                    elif form == 0x09:
                        val = None
                        r.p += r.uleb()
                    elif form in (0x0B, 0x05, 0x06, 0x07, 0x1E):
                        val = r.u({0x0B: 1, 0x05: 2, 0x06: 4, 0x07: 8, 0x1E: 16}[form])
                    else:
                        raise SymError(f"DWARF line table: unsupported form 0x{form:X}")
                    if kind == 1:
                        path = str(val)
                    elif kind == 2:
                        directory = int(val)        # type: ignore[arg-type]
                entries.append((path, directory))
            return entries

        if version >= 5:
            dirs = [p for p, _ in table_v5()]
            files = table_v5()
        else:
            dirs, files = [""], [("?", 0)]
            while (s := r.cstr()):
                dirs.append(s)
            while (s := r.cstr()):
                files.append((s, r.uleb()))
                r.uleb()
                r.uleb()

        def name(i: int) -> str:
            if not 0 <= i < len(files):
                return "?"
            path, d = files[i]
            # directory 0 is the build folder: the file name alone reads better
            return f"{dirs[d]}/{path}" if 0 < d < len(dirs) and not path.startswith("/") else path

        r.p = program
        addr, file, line = 0, 1, 1
        prev: tuple[int, str, int] | None = None

        def row(last: bool = False) -> None:
            nonlocal prev
            if prev and addr > prev[0]:
                out.append((prev[0], addr, prev[1], prev[2]))
            prev = None if last else (addr, name(file), line)

        while r.p < end:
            op = r.u(1)
            if op >= opcode_base:
                adj = op - opcode_base
                addr += adj // line_range * min_inst
                line += line_base + adj % line_range
                row()
            elif op == 0:
                n = r.uleb()
                nxt = r.p + n
                sub = r.u(1)
                if sub == 1:                        # end of sequence
                    row(True)
                    addr, file, line = 0, 1, 1
                elif sub == 2:                      # set address
                    addr = r.u(n - 1)
                r.p = nxt
            elif op == 1:
                row()
            elif op == 2:
                addr += r.uleb() * min_inst
            elif op == 3:
                line += r.uleb(True)
            elif op == 4:
                file = r.uleb()
            elif op == 8:
                addr += (255 - opcode_base) // line_range * min_inst
            elif op == 9:
                addr += r.u(2)
            else:
                for _ in range(std_len[op - 1]):
                    r.uleb()
    out.sort()
    return out


class Elf:
    """Symbols, code and line table of a 32-bit little-endian ELF."""

    def __init__(self, data: bytes):
        if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
            raise SymError("not a 32-bit little-endian ELF (pass the unstripped .elf, not EBOOT.PBP or .prx)")
        shoff, = struct.unpack_from("<I", data, 32)
        shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 46)
        secs = [struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)]
        names = secs[shstrndx]

        def body(sh: tuple) -> bytes:
            return b"" if sh[1] == 8 else data[sh[4]:sh[4] + sh[5]]      # 8 = NOBITS

        by_name = {_cstr_at(data, names[4] + sh[0]): sh for sh in secs}
        self.code = [(sh[3], body(sh)) for sh in secs if sh[2] & 4 and sh[2] & 2 and sh[1] == 1]
        self.fixed = any(a >= 0x08000000 for a, _ in self.code)    # linked at its load address
        syms: list[tuple[int, int, str]] = []
        for sh in secs:
            if sh[1] != 2:              # SHT_SYMTAB
                continue
            strtab = secs[sh[6]]
            for off in range(sh[4], sh[4] + sh[5], 16):
                n, value, size, info, _o, shndx = struct.unpack_from("<IIIBBH", data, off)
                if info & 15 not in (0, 2) or not n or not 0 < shndx < len(secs):   # NOTYPE or FUNC
                    continue
                if not secs[shndx][2] & 4:      # SHF_EXECINSTR: skips _gp, data and bss symbols
                    continue
                name = _cstr_at(data, strtab[4] + n)
                if not (name.startswith("$") or name.startswith(".L")):
                    syms.append((value, size, name))
        syms.sort()
        self.syms = syms
        sec = lambda n: body(by_name[n]) if n in by_name else b""
        # a PRX names itself (u16 attributes, u16 version, char name[28]): the name crash.log uses
        self.module = sec(".rodata.sceModuleInfo")[4:32].split(b"\0")[0].decode("utf-8", "replace")
        self.lines = line_table(sec(".debug_line"), sec(".debug_line_str"), sec(".debug_str"))

    def function(self, addr: int) -> tuple[str, int] | None:
        """(name, offset) of the symbol holding addr; a sized symbol must cover it."""
        i = bisect.bisect_right(self.syms, (addr, 0x7FFFFFFF, "")) - 1
        while i >= 0:
            value, size, name = self.syms[i]
            off = addr - value
            if off > 0x10000:
                return None
            # a symbol without size (asm label, _ftext) only counts when near
            if off < size or (not size and off <= 0x400):
                return name, off
            i -= 1
        return None

    def line(self, addr: int) -> tuple[str, int] | None:
        i = bisect.bisect_right(self.lines, (addr, 0x7FFFFFFF, "", 0)) - 1
        if i >= 0 and self.lines[i][0] <= addr < self.lines[i][1]:
            return self.lines[i][2], self.lines[i][3]
        return None

    def word(self, addr: int) -> int | None:
        for base, blob in self.code:
            if base <= addr <= base + len(blob) - 4:
                return struct.unpack_from("<I", blob, addr - base)[0]
        return None

    def after_call(self, addr: int) -> bool:
        """Is addr a return address: a jal / jalr two instructions earlier (delay slot between)?"""
        ins = None if addr & 3 else self.word(addr - 8)
        return ins is not None and (ins >> 26 == 3 or (ins >> 26 == 0 and ins & 0x3F == 9))


_HEAD = re.compile(r"^=== crash (.*?) ===")
_ADDR = re.compile(r"^(EPC|RA)\s+- 0x([0-9A-Fa-f]{8})\s*(.*)$")
_MOD = re.compile(r"(.+?) \+ 0x([0-9A-Fa-f]+)\s*$")
_MODULE = re.compile(r"^Module\s+- (.+?) at 0x([0-9A-Fa-f]{8})\s*$")
_STACK = re.compile(r"^Stack\s+0x([0-9A-Fa-f]{8}):((?:\s+[0-9A-Fa-f]{8})+)\s*$")


def parse_log(text: str) -> list[dict]:
    """crash.log -> one dict per crash (a fragment without the === line counts as one)."""
    crashes: list[dict] = []
    for line in text.splitlines():
        line = line.strip()
        head = _HEAD.match(line)
        if head or (not crashes and _ADDR.match(line)):
            crashes.append({"header": head.group(1) if head else "", "addrs": {}, "stack": [], "modules": {}})
        if not crashes or head:
            continue
        c = crashes[-1]
        if m := _ADDR.match(line):
            mod = _MOD.match(m.group(3).strip())
            c["addrs"][m.group(1)] = (int(m.group(2), 16),
                                      mod.group(1) if mod else "", int(mod.group(2), 16) if mod else None)
        elif m := _MODULE.match(line):
            c["modules"][m.group(1).lower()] = int(m.group(2), 16)
        elif m := _STACK.match(line):
            at = int(m.group(1), 16)
            for i, w in enumerate(m.group(2).split()):
                c["stack"].append((at + 4 * i, int(w, 16)))
        elif line.startswith(("Exception", "Thread", "BadVAddr", "Cause")):
            key, _, value = line.partition("-")
            c[key.strip().lower()] = value.strip()
    return crashes


def _frame(elf: Elf, kind: str, addr: int, offset: int | None, module: str, ours: bool) -> dict:
    """`offset` is the one in `module`; `ours`: that module is the ELF."""
    f: dict = {"type": kind, "addr": f"0x{addr:08X}", "module": module or None,
               "offset": None if offset is None else f"0x{offset:X}",
               "function": None, "function_offset": None, "file": None, "line": None}
    # where the address is in the ELF: itself (fixed-address ELF), else the offset in our own
    # module (PRX linked at 0); never another module's offset or a wild low address
    a = addr & 0x1FFFFFFF if elf.fixed else offset if ours else None
    if a is not None and (hit := elf.function(a)):
        f["function"], f["function_offset"] = hit
        # a return address points past the call: its line is the call's (a - 8)
        if loc := elf.line(a if kind == "epc" else a - 8):
            f["file"], f["line"] = loc
    return f


def analyze(elf: Elf, crash: dict, module: str = "") -> dict:
    """One crash -> {header, exception, thread, module, base, frames: [epc, ra, stack...]}."""
    addrs = crash["addrs"]
    mod, base = module or elf.module, 0 if elf.fixed else None
    for key in ("EPC", "RA"):               # the first of them that lies in our ELF names the module
        if base is not None or key not in addrs:
            continue
        addr, name, off = addrs[key]
        if off is not None and (not mod or name.lower() == mod.lower()) and elf.function(off):
            mod, base = name, addr - off
    if base is None:                        # both elsewhere: the log lists where the stack points
        base = crash["modules"].get(mod.lower())
    frames = []
    for key in ("EPC", "RA"):
        if key in addrs:
            addr, name, off = addrs[key]
            ours = base is not None and name.lower() == mod.lower()
            frames.append(_frame(elf, key.lower(), addr, off, name, ours))
    if base is not None:
        last = frames[-1]["addr"] if frames else None
        for at, w in crash["stack"]:
            off = (w - base) & 0xFFFFFFFF
            if not elf.after_call(off):
                continue
            f = _frame(elf, "stack", w, None if elf.fixed else off, mod, True)
            if f["function"] and f["addr"] != last:
                f["sp"] = f"0x{at:08X}"
                frames.append(f)
                last = f["addr"]
    return {"header": crash["header"], "exception": crash.get("exception"), "thread": crash.get("thread"),
            "module": mod or None, "base": None if base is None else f"0x{base:08X}", "frames": frames}


def symbolize(elf_path: str, text: str, module: str = "", every: bool = False) -> dict:
    """The machine format: {"format": 1, "elf": path, "has_lines": bool, "crashes": [...]}."""
    data = Path(elf_path).read_bytes()
    try:
        elf = Elf(data)
    except (struct.error, IndexError, ValueError, ZeroDivisionError) as e:
        raise SymError(f"{elf_path}: damaged or unsupported ELF ({e})") from None
    if not elf.syms:
        raise SymError(f"{elf_path} has no symbols (stripped?)")
    crashes = parse_log(text)
    if not crashes:
        raise SymError("no crash in this log")
    return {"format": 1, "elf": str(elf_path), "has_lines": bool(elf.lines),
            "crashes": [analyze(elf, c, module) for c in (crashes if every else crashes[-1:])]}


def render(result: dict) -> list[str]:
    out = []
    for c in result["crashes"]:
        if c["header"]:
            out.append(f"=== crash {c['header']} ===")
        for key in ("exception", "thread"):
            if c[key]:
                out.append(f"{key.title():9} - {c[key]}")
        for i, f in enumerate(c["frames"]):
            where = f"{f['module']} + {f['offset']}" if f["module"] and f["offset"] else f["module"] or "?"
            if f["function"]:
                fn = f["function"] + (f" + 0x{f['function_offset']:X}" if f["function_offset"] else "")
            else:
                fn = "no symbol"
            src = f"  at {f['file']}:{f['line']}" if f["line"] else ""
            out.append(f"#{i:<2} {f['type']:5} {f['addr']}  {fn}{src}  [{where}]")
        if not any(f["function"] for f in c["frames"]):
            out.append("no frame is in this ELF (stripped, another module, or a different build?)")
    if not result["has_lines"]:
        out.append("note: no line table in the ELF (build with -g for file:line)")
    return out
