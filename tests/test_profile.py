"""Offline test for `pspdb profile` (a fake PSP): python -I -X utf8 -m unittest discover tests

data/frames.elf: module_start -> outer -> middle -> leaf_crash; leaf_crash (at 0) calls nothing,
0x20 is the return address in middle after its call, see test_symbolize.py."""
import contextlib
import io
import json
import struct
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspprof  # noqa: E402
import pspsym  # noqa: E402

ELF = ROOT / "tests" / "data" / "frames.elf"
B = 0x08804000
KERNEL = 0x88010000
MAIN, IDLE = 0x88300000, 0x88301000


class FakePsp:
    """Answers PROF, ps and peek like the plugin"""

    def __init__(self, samples, threads=None, status=None, fail=None, us=1_000_000):
        self.samples, self.us = samples, us
        self.threads = threads or {MAIN: "user_main"}
        self.fail = fail or {}
        self.status = status
        self.ops = []
        self.elf = pspsym.Elf(ELF.read_bytes())
        self.garbage = False

    def request(self, cmd, a=0, b=0, c=0):
        assert cmd == 40
        self.ops.append((a, b, c))
        if a in self.fail:
            return self.fail[a], b""
        if a == pspprof.STATUS:
            n = len(self.samples)
            return 0, struct.pack("<5I", *(self.status or (0, n, max(n, 256), 1000, self.us)))
        if a == pspprof.READ:
            return 0, b"".join(struct.pack("<4I", *s) for s in self.samples)
        if a == pspprof.THREADS:
            return 0, b"".join(struct.pack("<Ii32s", t, 1, n.encode()) for t, n in self.threads.items())
        return 0, b""

    def ps(self):
        size = f"{0x200:x}"
        return [["1", "frames", f"{B:x}", size, "0", "0", "0"],
                ["2", "sceKernelLibrary", f"{KERNEL:x}", "1000", "0", "0", "1007"]], []

    def peek(self, addr, length):
        if addr & 0x80000000:       # the kernel's idle loop: halt at KERNEL - 16
            return b"".join(struct.pack("<I", 0x70000000 if addr + i == KERNEL - 16 else 0) for i in range(0, length, 4))
        return b"".join(struct.pack("<I", 0xFFFFFFFF if self.garbage else self.elf.word(addr - B + i) or 0)
                        for i in range(0, length, 4))


def options(**kw):
    return SimpleNamespace(**{"elf": None, "module": "", "out": None, "json": False, "rate": 1000, "thread": "", **kw})


def measure(psp, elf=True, thread=""):
    run = pspprof.collect(psp, 1, 1000, sleep=lambda s: None)
    names = pspprof.Names(run["modules"], pspprof.load_elf(str(ELF)) if elf else None)
    return pspprof.analyze(run, names, thread)


def user(off, ra=0, thread=MAIN):
    return (B + off, B + ra if ra else 0, thread, 0)


class Profile(unittest.TestCase):
    def test_hot_function_is_first(self):
        r = measure(FakePsp([user(4, 0x20)] * 70 + [user(0x18)] * 20 + [user(0x40)] * 10))
        self.assertEqual([(f["function"], f["percent"]) for f in r["functions"]],
                         [("leaf_crash", 70.0), ("middle", 20.0), ("outer", 10.0)])
        self.assertEqual(r["functions"][0]["file"].split("/")[-1], "frames.c")
        self.assertGreater(r["functions"][0]["line"], 0)

    def test_caller_only_when_certain(self):
        stacks = [s for _t, s in measure(FakePsp([
            user(4, 0x20),          # calls nothing: ra is the return address
            user(4, 0x10),          # ra is not after a call
            user(0x18, 0x4C),       # middle calls: its ra may be anything
        ]))["stacks"]]
        self.assertEqual([[f[0] for f in s] for s in stacks],
                         [["middle", "leaf_crash"], ["leaf_crash"], ["middle"]])
        self.assertEqual(stacks[0][0][3], 15)       # the line of the call

    def test_no_elf_module_and_offset(self):
        r = measure(FakePsp([user(4), user(0x20), user(0x104), (0x09F00010, 0, MAIN, 0)]), elf=False)
        self.assertEqual([f["function"] for f in r["functions"]],
                         ["frames + 0x0..0xFF", "frames + 0x100..0x1FF", "? 0x09F00000"])
        self.assertEqual(r["functions"][1]["offset"], "0x104")
        self.assertTrue(all(len(s) == 1 for _t, s in r["stacks"]))

    def test_system_call_from_user_code(self):
        r = measure(FakePsp([(KERNEL + 0x20, 0, MAIN, B + 0x20)] * 3 + [(KERNEL + 0x20, 0, MAIN, KERNEL + 8)]))
        self.assertEqual(r["functions"][0]["function"], "[kernel] sceKernelLibrary")
        self.assertEqual([(c["caller"], c["samples"]) for c in r["system_calls"]], [("middle", 3)])

    def test_system_call_name_from_import_stub(self):
        elf = pspprof.load_elf(str(ELF))
        call = next(a for a in range(0, 0xA0, 4) if (elf.word(a) or 0) >> 26 == 3
                    and (elf.function((elf.word(a) & 0x3FFFFFF) << 2) or ("",))[0] == "sceKernelDelayThread")
        r = measure(FakePsp([(KERNEL, 0, MAIN, B + call + 8)]))
        self.assertEqual((r["system_calls"][0]["call"], r["system_calls"][0]["caller"]),
                         ("sceKernelDelayThread()", "module_start"))

    def test_wrapper_is_not_a_system_call(self):
        # 0x20: after the jal to leaf_crash, a function of the program
        r = measure(FakePsp([(KERNEL, 0, MAIN, B + 0x20)]))
        self.assertEqual((r["system_calls"][0]["call"], r["system_calls"][0]["caller"]), (None, "middle"))

    def test_functions_of_the_same_name_stay_apart(self):
        elf = pspprof.load_elf(str(ELF))
        elf.syms = [(v, s, "update" if n in ("middle", "outer") else n) for v, s, n in elf.syms]
        run = pspprof.collect(FakePsp([user(0x18)] * 2 + [user(0x40)]), 1, 1000, sleep=lambda s: None)
        r = pspprof.analyze(run, pspprof.Names(run["modules"], elf))
        self.assertEqual([(f["function"], f["samples"]) for f in r["functions"]],
                         [("update @0x10", 2), ("update @0x3C", 1)])

    def test_idle_interrupts_and_unknown_threads(self):
        psp = FakePsp([(KERNEL, 0, IDLE, 0)] * 6 + [user(4)] * 2 + [(KERNEL, 0, 0, 0)] + [user(4, thread=0x88309990)])
        r = measure(psp)
        self.assertEqual(r["idle_percent"], 60.0)
        self.assertEqual(sum(f["samples"] for f in r["functions"]), 4)
        self.assertEqual({t["name"]: t["samples"] for t in r["threads"]},
                         {"(idle)": 6, "user_main": 2, "(interrupt)": 1, "(ended thread 88309990)": 1})

    def test_a_programs_own_idle_thread_counts(self):
        psp = FakePsp([user(4)] * 3 + [(KERNEL, 0, MAIN, 0)], {MAIN: "idle0"})
        self.assertEqual((measure(psp)["idle_percent"], measure(psp)["functions"][0]["samples"]), (0.0, 3))

    def test_an_ended_thread_is_not_idle(self):
        r = measure(FakePsp([(KERNEL + 0x100, 0, 0x88309990, 0)] * 3))      # no halt there
        self.assertEqual((r["idle_percent"], r["threads"][0]["name"]), (0.0, "(ended thread 88309990)"))

    def test_no_thread_list(self):
        psp = FakePsp([user(4)])
        psp.threads = {}
        with self.assertRaisesRegex(pspprof.ProfError, "list its threads"):
            measure(psp)

    def test_thread_filter(self):
        psp = FakePsp([user(4)] * 2 + [user(0x40, thread=0x88302000)] * 2,
                      {MAIN: "user_main", 0x88302000: "audio"})
        self.assertEqual([f["function"] for f in measure(psp, thread="AUD")["functions"]], ["outer"])
        with self.assertRaisesRegex(pspprof.ProfError, "seen: audio, user_main"):
            measure(psp, thread="nope")

    def test_speedscope(self):
        psp = FakePsp([user(4, 0x20), user(0x18), (KERNEL, 0, 0, 0), user(4, 0x20)], us=2_000_000)
        s = pspprof.speedscope(measure(psp), "x")
        self.assertEqual(s["$schema"], "https://www.speedscope.app/file-format-schema.json")
        main = s["profiles"][0]
        self.assertEqual(main["name"], "user_main")
        names = [[s["shared"]["frames"][i]["name"] for i in ids] for ids in main["samples"]]
        self.assertEqual(names, [["middle", "leaf_crash"], ["middle"], ["middle", "leaf_crash"]])
        self.assertEqual(len(main["weights"]), len(main["samples"]))
        self.assertAlmostEqual(main["endValue"], 1.5)       # 3 of 4 samples in 2 s
        json.dumps(s)

    def test_errors_free_the_buffer(self):
        for status, why in (((0, 0, 256, 1000, 0), "no samples"), ((0, 0, 0, 0, 0), "switched programs"),
                            ((0, 9, 256, 1000, 5), "got 1 of 9")):
            psp = FakePsp([user(4)] if status[1] else [], status=status)
            with self.assertRaisesRegex(pspprof.ProfError, why):
                pspprof.collect(psp, 1, 1000, sleep=lambda s: None)
            self.assertEqual(psp.ops[-1][0], pspprof.FREE)
        for code, why in ((-1, "older than this tool"), (-3, "no free kernel memory"), (-5, "timers are in use")):
            psp = FakePsp([], fail={pspprof.START: code})
            with self.assertRaisesRegex(pspprof.ProfError, why):
                pspprof.collect(psp, 1, 1000, sleep=lambda s: None)
            self.assertEqual(psp.ops[-1][0], pspprof.FREE)

    def test_wrong_build(self):
        psp = FakePsp([user(4)])
        run = pspprof.collect(psp, 1, 1000, sleep=lambda s: None)
        names = pspprof.Names(run["modules"], pspprof.load_elf(str(ELF)))
        pcs = Counter(s[0] for s in run["samples"])
        self.assertIsNone(pspprof.check_build(psp, names, pcs))
        psp.garbage = True
        self.assertIn("another build", pspprof.check_build(psp, names, pcs))

    def test_module_not_loaded(self):
        with self.assertRaisesRegex(pspprof.ProfError, "not loaded.*user modules: other"):
            pspprof.Names([{"name": "other", "start": B, "size": 64, "kernel": False}], pspprof.load_elf(str(ELF)))

    def test_command(self):
        psp = FakePsp([user(4, 0x20)] * 5)      # 5 per second, 1000 asked: a note
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "sub" / "p.json"
            text, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(text), contextlib.redirect_stderr(err):
                pspprof.command(psp, ["0.1"], options(elf=str(ELF), out=str(out)))
            self.assertIn("instead of 1000", text.getvalue())
            self.assertIn("leaf_crash", text.getvalue())
            self.assertEqual(len(json.loads(out.read_text("utf-8"))["profiles"][0]["samples"]), 5)
            text = io.StringIO()
            with contextlib.redirect_stdout(text), contextlib.redirect_stderr(err):
                pspprof.command(psp, ["0.1"], options(elf=str(ELF), out=str(out), json=True))
            self.assertEqual(json.loads(text.getvalue())["functions"][0]["function"], "leaf_crash")
        self.assertEqual(psp.ops[1], (pspprof.START, 1000, 100))

    def test_bad_arguments_never_reach_the_psp(self):
        psp = FakePsp([])
        for args, o in ((["x"], options()), (["1", "2"], options()), (["0"], options()), (["nan"], options()),
                        (["100"], options()), (["1"], options(rate=5)), (["1"], options(rate=20000)),
                        (["1"], options(elf="no-such.elf"))):
            with self.assertRaises(pspprof.ProfError):
                pspprof.command(psp, args, o)
        self.assertEqual(psp.ops, [])


if __name__ == "__main__":
    unittest.main()
