"""`pspdb profile`: where a program on the PSP spends its time (sampling profiler).

The plugin samples the CPU with a hardware timer into kernel memory (plugin/kernel/prof.c) and the PC reads
the samples afterwards. Addresses become functions and lines through your unstripped ELF (pspsym.py), or
"module + offset" without one.

Callers are shown only where they are certain:
  - in the kernel for a system call: the kernel keeps the address the call returns to;
  - in a function of the ELF that calls nothing: $ra still is its return address.
Everything else is the function alone, never a guessed stack.
"""
from __future__ import annotations

import json
import math
import struct
import sys
import time
from collections import Counter
from pathlib import Path

import pspsym

CMD_PROF = 40
STATUS, START, STOP, READ, FREE, THREADS = range(6)
RATE_MIN, RATE_MAX, SAMPLES_MAX = 10, 10000, 65536
ERRORS = {-1: "the plugin is older than this tool: update both", -2: "bad rate or time",
          -3: "no free kernel memory for the samples",
          -4: "this firmware's timer functions were not found (6.60 / 6.61 needed)",
          -5: "all hardware timers are in use by the program"}
SAMPLE = struct.Struct("<4I")       # rc_prof_sample: pc, ra, thread, caller
THREAD = struct.Struct("<Ii32s")    # rc_prof_thread
RANGE = 0x100                       # without symbols: addresses are grouped by this many bytes
OUT = "pspdb-profile.speedscope.json"
USAGE = ("usage: pspdb profile [SECONDS] [--elf app.elf] [--rate HZ] [--thread NAME] [--module NAME] "
         "[--out FILE.json] [--json]")
INTERRUPT = "(interrupt)"
IDLE = "(idle)"
JR_RA, HALT = 0x03E00008, 0x70000000


class ProfError(Exception):
    pass


# ---------------------------------------------------------------- measuring

def _ask(p, op: int, a: int = 0, b: int = 0) -> tuple[int, bytes]:
    st, data = p.request(CMD_PROF, op, a, b)
    if st < 0:
        raise ProfError(f"profile: {ERRORS.get(st, f'failed on the PSP: {st & 0xFFFFFFFF:#x}')}")
    return st, data


def _threads(p) -> dict[int, str]:
    data = _ask(p, THREADS)[1]
    out = {}
    for ctx, _uid, name in THREAD.iter_unpack(data[:len(data) // THREAD.size * THREAD.size]):
        if ctx:
            out[ctx] = name.split(b"\0", 1)[0].decode("latin-1")
    if not out:
        raise ProfError("profile: the PSP could not list its threads")
    return out


def _find_idle(p, samples: list[tuple], threads: dict[int, str]) -> None:
    """Name the kernel's idle thread, which its thread list leaves out: it waits at a `halt`."""
    unlisted: dict[int, Counter] = {}
    for pc, _ra, ctx, _caller in samples:
        if ctx and ctx not in threads:
            unlisted.setdefault(ctx, Counter())[pc] += 1
    for ctx, pcs in unlisted.items():
        pc = pcs.most_common(1)[0][0]
        if not pc & 0x80000000:
            continue
        try:                    # the interrupt that ends the halt is taken a few instructions later
            code = p.peek(pc - 32, 36)
        except Exception:
            continue
        if (HALT,) in struct.iter_unpack("<I", code):
            threads[ctx] = IDLE


def _modules(p) -> list[dict]:
    out = []
    for _uid, name, text, text_size, data, bss, _attr in p.ps()[0]:
        start, size = int(text, 16), int(text_size, 16) + int(data, 16) + int(bss, 16)
        if start and size:
            out.append({"name": name, "start": start & 0x1FFFFFFF, "size": size,
                        "kernel": bool(start & 0x80000000)})
    return out


def collect(p, seconds: float, rate: int, sleep=time.sleep) -> dict:
    """Measure: {samples, seconds, rate (measured), set_rate (by the plugin), threads, modules}"""
    threads, modules = _threads(p), _modules(p)
    want = math.ceil(seconds * rate)
    try:
        _ask(p, START, rate, want)
        sleep(seconds + 0.05)
        _ask(p, STOP)
        st = _ask(p, STATUS)[1]
        if len(st) < 20:
            raise ProfError("profile: bad status from the PSP")
        _running, count, capacity, set_rate, us = struct.unpack("<5I", st[:20])
        if not capacity:
            raise ProfError("profile: the PSP switched programs during the measurement")
        data = _ask(p, READ)[1]
        if len(data) != count * SAMPLE.size:
            raise ProfError(f"profile: got {len(data) // SAMPLE.size} of {count} samples")
        # what started meanwhile is in the second list, what ended only in the first
        threads.update(_threads(p))
        after = _modules(p)
    finally:
        try:
            _ask(p, FREE)
        except Exception:       # the link is gone: the next start frees it
            pass
    after += [m for m in modules if not any(m["start"] < a["start"] + a["size"] and a["start"] < m["start"] + m["size"]
                                            for a in after)]
    if not count or not us:
        raise ProfError("profile: no samples (did the timer start? see pspdb log)")
    samples = list(SAMPLE.iter_unpack(data))
    _find_idle(p, samples, threads)
    return {"samples": samples, "seconds": us / 1e6, "rate": count / (us / 1e6),
            "set_rate": set_rate, "threads": threads, "modules": after}


# ---------------------------------------------------------------- addresses

def _links(ins: int) -> bool:
    """does the instruction write $ra (a call, or loading the saved one)?"""
    op, rs, rt, rd = ins >> 26, ins >> 21 & 31, ins >> 16 & 31, ins >> 11 & 31
    if op == 0:
        return rd == 31 and ins & 63 != 8       # jalr, move $ra; jr has no destination
    if op == 1:
        return rt & 0x1C == 0x10                # bltzal bgezal and the likely forms
    if op == 3:
        return True                             # jal
    return rt == 31 and (8 <= op <= 15 or 0x20 <= op <= 0x26 or op == 0x1F or (op in (0x10, 0x11, 0x12) and rs < 4))


class Names:
    """address -> frame. A frame is (function, module, file or None, line or None)."""

    def __init__(self, modules: list[dict], elf: pspsym.Elf | None = None, module: str = ""):
        self.modules, self.elf, self.base, self.mod = modules, elf, 0, None
        self.leaf: dict[int, bool] = {}
        self.twins: set[str] = set()        # names that several functions have (static ones)
        if not elf:
            return
        self.twins = {n for n, k in Counter(n for _v, n in {(v, n) for v, _s, n in elf.syms}).items() if k > 1}
        want = (module or elf.module).lower()
        self.mod = next((m for m in modules if m["name"].lower() == want), None)
        if not self.mod:
            loaded = ", ".join(sorted({m["name"] for m in modules if not m["kernel"]})) or "none"
            raise ProfError(f"the ELF's module {module or elf.module or '?'!r} is not loaded on the PSP "
                            f"(user modules: {loaded}); --module NAME names another")
        self.base = 0 if elf.fixed else self.mod["start"]

    def module(self, addr: int) -> dict | None:
        a = addr & 0x1FFFFFFF
        return next((m for m in self.modules if m["start"] <= a < m["start"] + m["size"]), None)

    def in_elf(self, addr: int) -> int | None:
        """the address in the ELF, if it is the ELF's module"""
        return (addr & 0x1FFFFFFF) - self.base if self.elf and self.module(addr) is self.mod else None

    def frame(self, addr: int, call: bool = False) -> tuple[str, str, str | None, int | None]:
        """call: a return address; the line is the call's"""
        a, m = self.in_elf(addr), self.module(addr)
        if a is not None:
            a -= 8 if call else 0
            hit = self.elf.function(a)
            if hit:
                fn = f"{hit[0]} @0x{a - hit[1]:X}" if hit[0] in self.twins else hit[0]
                return (fn, m["name"], *(self.elf.line(a) or (None, None)))
        if not m:
            return f"? 0x{addr & ~(RANGE - 1):08X}", "?", None, None
        if m["kernel"]:
            return f"[kernel] {m['name']}", m["name"], None, None
        off = ((addr & 0x1FFFFFFF) - m["start"]) & ~(RANGE - 1)
        return f"{m['name']} + 0x{off:X}..0x{off + RANGE - 1:X}", m["name"], None, None

    def _is_leaf(self, a: int) -> bool:
        """$ra is never written in the function holding a (its size must be known)"""
        name, off = self.elf.function(a)
        start = a - off
        if start not in self.leaf:
            size = next((s for v, s, n in self.elf.syms if v == start and n == name), 0)
            words = [self.elf.word(start + i) for i in range(0, size & ~3, 4)]
            self.leaf[start] = bool(words) and all(w is not None and not _links(w) for w in words)
        return self.leaf[start]

    def stack(self, pc: int, ra: int, caller: int) -> list[tuple]:
        """frames, outermost first; more than one only where the caller is certain"""
        leaf = self.frame(pc)
        if pc & 0x80000000:
            if not caller or caller & 0x80000000 or not self.module(caller):
                return [leaf]
            a = self.in_elf(caller)
            if a is None:
                return [self.frame(caller), leaf]
            if not self.elf.after_call(a):
                return [leaf]
            out = [self.frame(caller, True)]
            ins = self.elf.word(a - 8)
            if ins is not None and ins >> 26 == 3:          # jal to the import stub: its name is the call's
                stub = (ins & 0x03FFFFFF) << 2 | (a & 0xF0000000)
                hit = self.elf.function(stub)
                # else a function of the program that jumped to the stub
                if hit and not hit[1] and self.elf.word(stub) == JR_RA:
                    out.append((hit[0] + "()", self.mod["name"], None, None))
            return out + [leaf]
        a, r = self.in_elf(pc), self.in_elf(ra)
        if a is not None and r is not None and self.elf.function(a) and self.elf.after_call(r) and self._is_leaf(a):
            return [self.frame(ra, True), leaf]
        return [leaf]


def check_build(p, names: Names, pcs: Counter) -> str | None:
    """Is the ELF the program that runs? Compares opcodes (a loaded PRX has its addresses filled in)."""
    bad = seen = 0
    for pc in [pc for pc, _ in pcs.most_common(200) if names.in_elf(pc) is not None][:8]:
        a = names.in_elf(pc) & ~63
        words = [names.elf.word(a + i) for i in range(0, 64, 4)]
        try:
            data = p.peek((a + names.base) & 0x1FFFFFFF, 64)
        except Exception:
            continue
        for w, (r,) in zip(words, struct.iter_unpack("<I", data)):
            if w is not None:
                seen += 1
                bad += w >> 26 != r >> 26
    if seen and bad * 10 > seen:
        return "the ELF differs from the program on the PSP (another build?): the names below are not reliable"
    return None


# ---------------------------------------------------------------- report

def analyze(run: dict, names: Names, thread: str = "") -> dict:
    """The machine format; `stacks` (one per counted sample) is for speedscope and not printed."""
    total, idle = len(run["samples"]), 0
    by_thread, functions, calls = Counter(), Counter(), Counter()
    places: dict[str, Counter] = {}
    stacks: list[tuple[str, list[tuple]]] = []
    cache: dict[tuple, list[tuple]] = {}
    for pc, ra, ctx, caller in run["samples"]:
        name = run["threads"].get(ctx, f"(ended thread {ctx:08X})") if ctx else INTERRUPT
        by_thread[name] += 1
        idle += name == IDLE
        if thread and thread.lower() not in name.lower():
            continue
        if not thread and name == IDLE:
            continue
        key = (pc, ra, caller)
        if key not in cache:
            cache[key] = names.stack(*key)
        stack = cache[key]
        stacks.append((name, stack))
        fn, module, file, line = stack[-1]
        functions[fn, module] += 1
        places.setdefault(fn, Counter())[(file, line, pc)] += 1
        if len(stack) == 3:
            calls[stack[1][0], stack[0][0]] += 1
        elif len(stack) == 2 and pc & 0x80000000:
            calls[None, stack[0][0]] += 1
    if thread and not stacks:
        raise ProfError(f"profile: no samples in a thread named {thread!r}; seen: {', '.join(sorted(by_thread))}")
    pct = lambda n: round(100 * n / total, 2)
    rows = []
    for (fn, module), n in functions.most_common():
        lines = Counter()
        for (file, line, _pc), k in places[fn].items():
            if line:
                lines[file, line] += k
        file, line = lines.most_common(1)[0][0] if lines else (None, None)
        pcs = Counter()
        for (_f, _l, pc), k in places[fn].items():
            pcs[pc] += k
        hot = pcs.most_common(1)[0][0]
        m = names.module(hot)
        rows.append({"function": fn, "module": module, "samples": n, "percent": pct(n), "file": file, "line": line,
                     "address": f"0x{hot:08X}", "offset": f"0x{(hot & 0x1FFFFFFF) - m['start']:X}" if m else None})
    return {"format": 1, "samples": total, "seconds": round(run["seconds"], 3), "rate": round(run["rate"], 1),
            "idle_percent": pct(idle), "thread": thread or None, "functions": rows,
            "threads": [{"name": t, "samples": n, "percent": pct(n)} for t, n in by_thread.most_common()],
            "system_calls": [{"call": c, "caller": f, "samples": n, "percent": pct(n)}
                             for (c, f), n in calls.most_common()],
            "stacks": stacks}


def render(r: dict, top: int = 20) -> list[str]:
    out = [f"{r['samples']} samples in {r['seconds']:.2f} s ({r['rate']:.0f} per second); "
           f"CPU idle {r['idle_percent']:.1f} %; % = share of the measured time"]
    out.append("threads: " + ", ".join(f"{t['name']} {t['percent']:.1f} %" for t in r["threads"][:8]))
    out += ["", "    self  samples  function"]
    for f in r["functions"][:top]:
        where = f"  {f['file']}:{f['line']}" if f["line"] else ""
        at = f"{f['module']} + {f['offset']}" if f["offset"] else f["address"]
        out.append(f"{f['percent']:6.1f} % {f['samples']:8}  {f['function']}{where}  [hottest: {at}]")
    if len(r["functions"]) > top:
        rest = r["functions"][top:]
        out.append(f"{sum(f['percent'] for f in rest):6.1f} % {sum(f['samples'] for f in rest):8}  "
                   f"{len(rest)} more (all in the speedscope file)")
    if r["system_calls"]:
        out += ["", "in the kernel for a system call (counted above under [kernel]):"]
        for c in r["system_calls"][:10]:
            out.append(f"{c['percent']:6.1f} % {c['samples']:8}  {c['call'] or 'system call'} from {c['caller']}")
    return out


def speedscope(r: dict, name: str) -> dict:
    """https://www.speedscope.app file format: a sampled profile per thread, in time order"""
    frames: list[dict] = []
    index: dict[tuple, int] = {}
    where = {f["function"]: f for f in r["functions"]}
    profiles: dict[str, dict] = {}
    weight = r["seconds"] / r["samples"]
    for thread, stack in r["stacks"]:
        ids = []
        for fn, module, file, _line in stack:
            key = (fn, module)
            if key not in index:
                index[key] = len(frames)
                entry = {"name": fn}
                hot = where.get(fn)
                if hot and hot["line"]:
                    entry.update(file=hot["file"], line=hot["line"])
                else:
                    entry["file"] = file or module
                frames.append(entry)
            ids.append(index[key])
        prof = profiles.setdefault(thread, {"type": "sampled", "name": thread, "unit": "seconds", "startValue": 0,
                                            "endValue": 0, "samples": [], "weights": []})
        prof["samples"].append(ids)
        prof["weights"].append(weight)
    for prof in profiles.values():
        prof["endValue"] = sum(prof["weights"])
    return {"$schema": "https://www.speedscope.app/file-format-schema.json", "name": name, "exporter": "pspdb",
            "shared": {"frames": frames},
            "profiles": sorted(profiles.values(), key=lambda x: -len(x["samples"]))}


def load_elf(path: str) -> pspsym.Elf:
    try:
        elf = pspsym.Elf(Path(path).read_bytes())
    except (OSError, struct.error, IndexError, ValueError, ZeroDivisionError) as e:
        raise ProfError(f"{path}: cannot read the ELF ({e})") from None
    if not elf.syms:
        raise ProfError(f"{path} has no symbols (stripped?)")
    return elf


def command(p, args: list[str], o) -> None:
    """pspdb profile; o: pspdb's options (elf, module, out, json, rate, thread)"""
    try:
        seconds = float(args[0]) if args else 5.0
    except ValueError:
        raise ProfError(USAGE) from None
    if len(args) > 1:
        raise ProfError(USAGE)
    if not RATE_MIN <= o.rate <= RATE_MAX:
        raise ProfError(f"profile: --rate from {RATE_MIN} to {RATE_MAX}")
    if not 0.1 <= seconds <= 600 or seconds * o.rate > SAMPLES_MAX:
        raise ProfError(f"profile: from 0.1 to 600 seconds, and at most {SAMPLES_MAX} samples "
                        f"({SAMPLES_MAX / o.rate:.0f} s at {o.rate} per second; lower --rate for longer)")
    elf = load_elf(o.elf) if o.elf else None        # a bad ELF must fail before the measurement
    print(f"measuring for {seconds:g} s...", file=sys.stderr)
    run = collect(p, seconds, o.rate)
    names = Names(run["modules"], elf, o.module)
    notes = []
    if run["rate"] < 0.9 * o.rate:
        why = "little free kernel memory" if run["set_rate"] < o.rate else "interrupts were off for part of the time"
        notes.append(f"{run['rate']:.0f} samples per second instead of {o.rate} ({why})")
    if elf and (why := check_build(p, names, Counter(s[0] for s in run["samples"]))):
        notes.append(why)
    result = analyze(run, names, o.thread)
    out = Path(o.out or OUT)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(speedscope(result, Path(o.elf).name if o.elf else "pspdb profile")), "utf-8")
    if o.json:
        print(json.dumps({**{k: v for k, v in result.items() if k != "stacks"}, "notes": notes,
                          "speedscope": str(out)}, indent=1))
        return
    for note in notes:
        print(f"note: {note}")
    print("\n".join(render(result)))
    print(f"\n{out}: open it at https://www.speedscope.app (the file stays in your browser)")
