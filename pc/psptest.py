"""`pspdb test`: run a scenario on a PSP, compare screenshots, report a crash with its call stack.

A scenario is a `pspdb script` file (run, wait, press, hold, stick, sleep, any pspdb command) plus:
  timeout SECONDS               the whole test (default 180; --timeout overrides)
  elf PATH                      your unstripped ELF, to name the functions of a crash (--elf overrides)
  expect REF.png [tolerance=16] [max=0.5] [within=10] [ignore=x,y,w,h ...]
                                (--update saves the screen once it has stopped changing)
                                the screen must match REF.png: a pixel differs when a colour channel is
                                off by more than tolerance (0..255); at most max % of the pixels may
                                differ; it is re-taken until it matches or `within` seconds pass
Paths are relative to the scenario's folder.

Exit code: 0 passed, 1 failed (screen or command), 2 a program crashed, 3 timed out,
4 the test could not start (bad scenario, PSP not reachable).
"""
from __future__ import annotations

import json
import os
import struct
import sys
import threading
import time
import zlib
from pathlib import Path
from typing import Callable
from xml.sax.saxutils import escape

PASSED, FAILED, CRASHED, TIMEOUT, SETUP = range(5)
RESULT_NAME = {PASSED: "passed", FAILED: "failed", CRASHED: "crashed", TIMEOUT: "timeout", SETUP: "error"}
CRASH_DIR, CRASH_NAME = "ms0:/SEPLUGINS/pspdb", "crash.log"
GRACE = 60          # s past the timeout before a hung step is killed
END_GRACE = 200     # s for the last look at crash.log (it may wait 120 s for the PSP)
SETTLE = 2.0        # s the screen has to stay the same before --update saves it
LOG_DONE = 5.0      # s to wait for the PSP to finish writing a crash


class ScenarioError(Exception):
    pass


class StepFailed(Exception):
    pass


class TimedOut(Exception):
    pass


# ---------------------------------------------------------------- images

def read_png(data: bytes) -> tuple[bytes, int, int]:
    """8-bit RGB / RGBA, non-interlaced PNG -> (rgb, width, height)."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ScenarioError("not a PNG")
    pos, idat, head = 8, b"", None
    while pos + 8 <= len(data):
        n, tag = struct.unpack_from(">I4s", data, pos)
        body = data[pos + 8:pos + 8 + n]
        if tag == b"IHDR":
            head = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat += body
        pos += 12 + n
    if not head or head[2] != 8 or head[3] not in (2, 6) or head[6]:
        raise ScenarioError("only 8-bit RGB or RGBA PNG without interlace (as pspdb shot writes it)")
    w, h, bpp = head[0], head[1], 3 if head[3] == 2 else 4
    raw, stride = zlib.decompress(idat), w * bpp
    prev, out = bytearray(stride), bytearray()
    for y in range(h):
        kind = raw[y * (stride + 1)]
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        if kind:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                if kind == 1:
                    add = a
                elif kind == 2:
                    add = b
                elif kind == 3:
                    add = (a + b) // 2
                else:
                    p = a + b - c
                    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                    add = a if pa <= pb and pa <= pc else b if pb <= pc else c
                row[i] = (row[i] + add) & 255
        prev = row
        if bpp == 3:
            out += row
        else:
            for i in range(0, stride, 4):
                out += row[i:i + 3]
    return bytes(out), w, h


def compare(a: bytes, b: bytes, w: int, h: int, tolerance: int,
            ignore: list[tuple[int, int, int, int]]) -> tuple[float, bytes]:
    """(% of the compared pixels that differ, diff picture: a dimmed, differing pixels red)."""
    skip = bytearray(w * h)
    for x, y, rw, rh in ignore:
        for row in range(max(0, y), min(h, y + rh)):
            lo, hi = max(0, x), min(w, x + rw)
            if hi > lo:
                skip[row * w + lo:row * w + hi] = b"\1" * (hi - lo)
    diff = bytearray(v // 3 for v in a)
    bad = 0
    for i in range(w * h):
        if skip[i]:
            continue
        j = i * 3
        if a[j:j + 3] != b[j:j + 3] and max(abs(a[j] - b[j]), abs(a[j + 1] - b[j + 1]),
                                            abs(a[j + 2] - b[j + 2])) > tolerance:
            bad += 1
            diff[j:j + 3] = b"\xff\x00\x00"
    total = w * h - sum(skip)
    return (100.0 * bad / total if total else 0.0), bytes(diff)


# ---------------------------------------------------------------- scenario

def parse_expect(words: list[str]) -> dict:
    if len(words) < 2:
        raise ScenarioError("usage: expect REF.png [tolerance=N] [max=PERCENT] [within=S] [ignore=x,y,w,h]")
    o: dict = {"ref": words[1], "tolerance": 16, "max": 0.5, "within": 10.0, "ignore": []}
    for word in words[2:]:
        key, eq, value = word.partition("=")
        try:
            if key == "tolerance" and eq:
                o[key] = int(value)
            elif key in ("max", "within") and eq:
                o[key] = float(value)
            elif key == "ignore" and eq:
                rect = tuple(int(v) for v in value.split(","))
                if len(rect) != 4:
                    raise ValueError
                o[key].append(rect)
            else:
                raise ValueError
        except ValueError:
            raise ScenarioError(f"expect: bad option {word!r}") from None
    return o


def junit(result: dict, left: list[str] = ()) -> str:
    """result.json as a JUnit report, the format CI services show: a test case per step of the
    scenario (those after a failure are skipped), one more for a crash or for a test that never began."""
    def attr(s: object) -> str:
        s = "".join(c if c in "\t\n" or " " <= c < "\ufffe" and not "\ud800" <= c <= "\udfff" else "?" for c in str(s))
        return escape(s, {'"': "&quot;", "\n": "&#10;", "\t": "&#9;"})

    name = Path(result["scenario"]).stem
    cases, failures, errors = [], 0, 0
    for s in result["steps"]:
        head = f'<testcase classname="{attr(name)}" name="{attr("line %d: %s" % (s["line"], s["command"]))}"' \
               f' time="{s["seconds"]}"'
        if s["ok"]:
            cases.append(head + "/>")
        else:
            failures += 1
            cases.append(f'{head}><failure message="{attr(s["detail"] or result["result"])}"/></testcase>')
    for command in left:
        cases.append(f'<testcase classname="{attr(name)}" name="{attr(command)}"><skipped/></testcase>')
    crash = result.get("crash")
    if crash:
        errors += 1
        text = str(crash.get("log", ""))
        for c in (crash.get("stack") or {}).get("crashes", []):     # pspsym's result: the functions by name
            text += "\n" + "\n".join(f"  {f.get('function') or '?'} {f.get('file') or ''}:{f.get('line') or ''}"
                                     for f in c.get("frames", []))
        cases.append(f'<testcase classname="{attr(name)}" name="no crash"><error message="a program crashed">'
                     f'{attr(text)}</error></testcase>')
    elif result["result"] != "passed" and not failures:      # never began, or failed at the end
        errors += 1
        cases.append(f'<testcase classname="{attr(name)}" name="{attr(result["result"])}">'
                     f'<error message="{attr(result["error"] or result["result"])}"/></testcase>')
    seconds = round(sum(s["seconds"] for s in result["steps"]), 2)
    return ('<?xml version="1.0" encoding="UTF-8"?>\n'
            f'<testsuite name="{attr(name)}" tests="{len(cases)}" failures="{failures}" errors="{errors}"'
            f' skipped="{len(left)}" time="{seconds}">\n' + "".join(f"  {c}\n" for c in cases) + "</testsuite>\n")


class Test:
    """One run. `psp` needs frame(), list_dir(), get_file() and input(); `do(words)` runs a pspdb
    command; `write_png(rgb, w, h)` encodes; `symbolize(elf, text)` returns pspsym's result."""

    def __init__(self, scenario: Path, lines: list[tuple[int, list[str]]], psp, do: Callable[[list[str]], None],
                 write_png: Callable[[bytes, int, int], bytes], symbolize: Callable[[str, str], dict],
                 out: Path, update: bool = False, timeout: float | None = None, elf: str | None = None):
        self.base = scenario.parent
        self.psp, self.do, self.write_png, self.symbolize = psp, do, write_png, symbolize
        self.out, self.update, self.elf = out, update, elf
        self.timeout, self.steps, self.crash, self.seen = 180.0, [], None, None
        self.log_text, self.verdict, self.timer = "", (PASSED, None), None
        self.result = {"scenario": str(scenario), "result": "error", "exit_code": SETUP, "steps": self.steps,
                       "crash": None, "error": None}
        self.lines = []
        for no, words in lines:            # settings apply to the whole test, wherever they stand
            if words[0] in ("timeout", "elf"):
                if len(words) != 2:
                    raise ScenarioError(f"line {no}: usage: {words[0]} VALUE")
                if words[0] == "timeout":
                    try:
                        self.timeout = float(words[1])
                    except ValueError:
                        raise ScenarioError(f"line {no}: timeout: not a number") from None
                elif not elf:
                    self.elf = str(self.base / words[1])
                continue
            if words[0] == "expect":       # a typo or a missing picture must fail before the PSP is touched
                o = parse_expect(words)
                if not update:
                    if not (self.base / o["ref"]).is_file():
                        raise ScenarioError(f"line {no}: no reference picture {o['ref']} (make it with --update)")
                    try:
                        read_png((self.base / o["ref"]).read_bytes())
                    except Exception as e:
                        raise ScenarioError(f"line {no}: {o['ref']}: {e}") from None
            self.lines.append((no, words))
        if timeout:
            self.timeout = timeout
        if self.elf and not Path(self.elf).is_file():
            raise ScenarioError(f"no such ELF: {self.elf}")
        self.deadline = 0.0

    def left(self) -> float:
        left = self.deadline - time.monotonic()
        if left <= 0:
            raise TimedOut(f"timed out after {self.timeout:g} s")
        return left

    # crash.log -------------------------------------------------------

    def read_crashes(self) -> list[str]:
        self.log_text = ""
        if any(n.lower() == CRASH_NAME for _d, _s, n in self.psp.list_dir(self.psp.at(CRASH_DIR))):
            data = self.psp.get_file(f"{self.psp.at(CRASH_DIR)}/{CRASH_NAME}")
            self.log_text = data.decode("utf-8", "replace").replace("\r", "")
        return ["=== crash" + part.rstrip() for part in self.log_text.split("=== crash")[1:]]

    def check_crash(self) -> bool:
        """A crash that was not in the log when the test began."""
        new = [c for c in self.read_crashes() if c not in self.seen]
        if not new:
            return False
        end = time.monotonic() + LOG_DONE      # the plugin ends an entry with an empty line
        while not self.log_text.endswith("\n\n") and time.monotonic() < end:
            time.sleep(0.5)
            try:
                new = [c for c in self.read_crashes() if c not in self.seen] or new
            except Exception:
                break
        self.crash = {"log": new[0], "count": len(new)}
        if self.elf:
            try:                             # the first one: later ones tend to follow from it
                self.crash["stack"] = self.symbolize(self.elf, new[0])
            except Exception as e:          # a bad ELF must not hide the crash
                self.crash["symbolize_error"] = str(e)
        return True

    # steps -------------------------------------------------------------

    def expect(self, words: list[str], no: int) -> str:
        o = parse_expect(words)
        ref_path = self.base / o["ref"]
        end = time.monotonic() + min(o["within"], self.left())
        if self.update:
            rgb, w, h, settled = self.settled_frame(o, end)
            ref_path.parent.mkdir(parents=True, exist_ok=True)
            ref_path.write_bytes(self.write_png(rgb, w, h))
            return f"reference saved: {o['ref']}" + ("" if settled else f" (not seen still for {SETTLE:g} s)")
        ref, rw, rh = read_png(ref_path.read_bytes())
        while True:
            rgb, w, h = self.psp.frame()
            if (w, h) == (rw, rh):
                pct, diff = compare(rgb, ref, w, h, o["tolerance"], o["ignore"])
                if pct <= o["max"]:
                    return f"{pct:.2f} % differ"
                why = f"{pct:.2f} % of the pixels differ (max {o['max']:g} %)"
            else:
                diff, why = None, f"screen is {w}x{h}, reference {rw}x{rh}"
            if time.monotonic() >= end:
                break
            time.sleep(0.5)
        stem = f"line{no}-{Path(o['ref']).stem}"
        (self.out / f"{stem}.actual.png").write_bytes(self.write_png(rgb, w, h))
        if diff is not None:
            (self.out / f"{stem}.diff.png").write_bytes(self.write_png(diff, w, h))
        raise StepFailed(f"{o['ref']}: {why}; see {self.out / (stem + '.actual.png')}")

    def settled_frame(self, o: dict, end: float) -> tuple[bytes, int, int, bool]:
        """The screen once it has not changed for SETTLE s, or what is there at `end`."""
        rgb, w, h = self.psp.frame()
        first, since = (rgb, w, h), time.monotonic()    # compared with `first`: a slow drift adds up
        while time.monotonic() < end:
            time.sleep(0.5)
            rgb, w, h = self.psp.frame()
            if (w, h) != first[1:] or compare(rgb, first[0], w, h, o["tolerance"], o["ignore"])[0] > o["max"]:
                first, since = (rgb, w, h), time.monotonic()
            elif time.monotonic() - since >= SETTLE:
                return rgb, w, h, True
        return rgb, w, h, False

    def step(self, no: int, words: list[str]) -> str:
        if words[0] == "expect":
            return self.expect(words, no)
        if words[0] == "sleep":
            try:
                sec = max(0.0, float(words[1]))
            except (IndexError, ValueError):
                raise StepFailed("usage: sleep SECONDS") from None
            left = self.left()
            time.sleep(min(sec, left))
            self.left()
            return ""
        if words[0] == "wait":              # never past the test's own end
            try:
                limit = float(words[1]) if len(words) > 1 else 120.0
            except ValueError:
                raise StepFailed("usage: wait [SECONDS]") from None
            words = ["wait", str(min(limit, self.left()))]
        self.do(words)
        return ""

    # run -------------------------------------------------------------

    def save(self) -> None:
        self.out.mkdir(parents=True, exist_ok=True)
        (self.out / "result.json").write_text(json.dumps(self.result, indent=1), "utf-8")
        left = [" ".join(words) for _, words in self.lines[len(self.steps):]]
        (self.out / "junit.xml").write_text(junit(self.result, left), "utf-8")

    def finish(self, code: int, error: str | None) -> int:
        self.result.update(result=RESULT_NAME[code], exit_code=code, crash=self.crash, error=error)
        self.save()
        return code

    def arm(self, seconds: float) -> None:
        """A step stuck in a transfer: end the process anyway after `seconds`."""
        def kill() -> None:
            code, error = self.verdict
            if code == PASSED:
                code, error = TIMEOUT, "a step hung past the timeout"
            code = CRASHED if self.crash else code
            self.finish(code, error)
            print(f"test {RESULT_NAME[code].upper()} (a step hung)", file=sys.stderr, flush=True)
            os._exit(code)
        self.disarm()
        self.timer = threading.Timer(seconds, kill)
        self.timer.daemon = True
        self.timer.start()

    def disarm(self) -> None:
        if self.timer:
            self.timer.cancel()
            self.timer = None

    def run(self, watchdog: bool = False) -> int:
        self.out.mkdir(parents=True, exist_ok=True)
        for old in [*self.out.glob("*.actual.png"), *self.out.glob("*.diff.png")]:
            old.unlink()
        self.deadline = time.monotonic() + self.timeout
        try:
            self.seen = set(self.read_crashes())
        except Exception as e:
            return self.finish(SETUP, f"cannot reach the PSP: {e}")
        if watchdog:
            self.arm(self.timeout + GRACE)
        code, error = PASSED, None
        try:
            for no, words in self.lines:
                t = time.monotonic()
                entry = {"line": no, "command": " ".join(words), "ok": False, "seconds": 0.0, "detail": ""}
                self.steps.append(entry)
                print(f"> {entry['command']}", flush=True)
                try:
                    self.left()
                    entry["detail"] = self.step(no, words)
                    self.left()                  # a last step that overran must not pass
                    entry["ok"] = True
                except TimedOut as e:
                    code, error = TIMEOUT, f"line {no}: {e}"
                except Exception as e:
                    code = TIMEOUT if time.monotonic() >= self.deadline else FAILED
                    error = f"line {no}: {e}"
                entry["seconds"] = round(time.monotonic() - t, 2)
                if not entry["ok"]:
                    entry["detail"] = error
                elif entry["detail"]:
                    print(f"  {entry['detail']}", flush=True)
                if code != PASSED:
                    break
                if words[0] not in ("run", "reboot", "exit"):   # the PSP is away after these
                    try:
                        if self.check_crash():
                            break
                    except Exception:
                        pass                # asked again after the next step and at the end
            self.verdict = code, error
            if watchdog:
                self.arm(END_GRACE)
            code, error = self.end_check(code, error)
        finally:
            try:
                self.psp.input(0, 0)        # never leave a button held
            except Exception:
                pass
            self.disarm()
        return self.finish(code, error)

    def end_check(self, code: int, error: str | None) -> tuple[int, str | None]:
        """The crash log once more: a crash explains a failure and fails a pass."""
        if not self.crash:
            try:
                if code != PASSED:
                    time.sleep(1)           # the log may still be being written
                try:
                    self.check_crash()
                except Exception:           # just left for the XMB or another program
                    self.do(["wait", "120"])
                    self.check_crash()
            except Exception as e:
                if code == PASSED:
                    return FAILED, f"cannot read crash.log at the end: {e}"
        if self.crash:
            return CRASHED, error or "a program crashed during the test"
        return code, error
