"""Offline test for `pspdb symbolize` (no PSP): python -I -X utf8 -m unittest discover tests

data/frames.elf (build: data/build-frames.sh): module_start -> outer -> middle -> leaf_crash,
return addresses 0x88, 0x4C, 0x20 (psp-addr2line: lines 29, 21, 15), the store at 0x4."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspsym  # noqa: E402

ELF = ROOT / "tests" / "data" / "frames.elf"
B = 0x08804000          # where the module was loaded

LOG = f"""=== crash 2026-12-21 10:00:00, game NPXX00001, pspdb 1 ===
Exception - Old crash (code 4)
EPC       - 0x{B + 0x10:08X}  frames + 0x10
=== crash 2026-12-21 10:05:00, game NPXX00001, pspdb 2 ===
Exception - Address error on store (code 5)
Thread    - 0x04000001 user_main
EPC       - 0x{B + 4:08X}  frames + 0x4
RA        - 0x{B + 0x20:08X}  frames + 0x20
BadVAddr  - 0x00000001
Stack 0x09FFF000: {B + 0x20:08X} DEADBEEF {B + 0x10:08X} {B + 0x4C:08X}
Stack 0x09FFF010: 00000000 {B + 0x88:08X} 0880FFFC 00000001
"""


def functions(crash: dict) -> list:
    return [(f["type"], f["function"], f["function_offset"], f["line"]) for f in crash["frames"]]


class Symbolize(unittest.TestCase):
    def test_call_stack_with_lines(self):
        r = pspsym.symbolize(str(ELF), LOG)
        self.assertEqual(len(r["crashes"]), 1)              # the latest one
        c = r["crashes"][0]
        self.assertEqual((c["module"], c["base"]), ("frames", f"0x{B:08X}"))
        self.assertEqual(functions(c), [
            ("epc", "leaf_crash", 4, c["frames"][0]["line"]),
            ("ra", "middle", 0x10, 15),             # line of the call, not of the next one
            ("stack", "outer", 0x10, 21),           # the RA copy, junk and 0x10 (no call) skipped
            ("stack", "module_start", 0x20, 29),
        ])
        self.assertTrue(c["frames"][0]["file"].endswith("frames.c"))

    def test_every_crash_and_text(self):
        r = pspsym.symbolize(str(ELF), LOG, every=True)
        self.assertEqual([c["frames"][0]["function"] for c in r["crashes"]], ["middle", "leaf_crash"])
        text = "\n".join(pspsym.render(r))
        self.assertIn("leaf_crash + 0x4  at frames.c:", text)
        self.assertIn("frames + 0x88", text)

    def test_other_module(self):
        log = f"EPC       - 0x88000123  sceKernel + 0x123\nRA        - 0x{B + 0x20:08X}  frames + 0x20\n"
        c = pspsym.symbolize(str(ELF), log)["crashes"][0]
        self.assertEqual([f["function"] for f in c["frames"]], [None, "middle"])
        self.assertEqual(c["base"], f"0x{B:08X}")           # taken from RA

    def test_both_in_other_modules(self):
        log = ("EPC       - 0x88000123  sceKernel + 0x123\nRA        - 0x88000200  sceKernel + 0x200\n"
               f"Stack 0x09FFF000: {B + 0x20:08X} {B + 0x4C:08X}\n"
               f"Module    - frames at 0x{B:08X}\n")
        c = pspsym.symbolize(str(ELF), log)["crashes"][0]
        self.assertEqual([f["function"] for f in c["frames"]], [None, None, "middle", "outer"])

    def test_wild_low_address(self):
        for epc in (0, 0x44):               # a null or wild call is not a function of ours
            log = f"EPC       - 0x{epc:08X}  ?\nRA        - 0x{B + 0x20:08X}  frames + 0x20\n"
            c = pspsym.symbolize(str(ELF), log)["crashes"][0]
            self.assertEqual([f["function"] for f in c["frames"]], [None, "middle"])

    def test_fixed_address_offset(self):
        class Fixed:
            fixed = True

            def function(self, a):
                return ("f", 4) if a == 0x08804008 else None

            def line(self, _a):
                return None
        f = pspsym._frame(Fixed(), "epc", 0x08804008, 8, "app", True)
        self.assertEqual((f["function"], f["offset"]), ("f", "0x8"))

    def test_damaged_elf(self):
        with tempfile.TemporaryDirectory() as d:
            cut = Path(d) / "cut.elf"
            cut.write_bytes(ELF.read_bytes()[:3000])
            with self.assertRaises(pspsym.SymError):
                pspsym.symbolize(str(cut), LOG)

    def test_cli(self):
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / "crash.log"
            log.write_text(LOG, "utf-8")
            cmd = [sys.executable, "-I", "-X", "utf8", str(ROOT / "pc" / "pspdb.py"),
                   "symbolize", str(ELF), str(log), "--json"]
            r = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = json.loads(r.stdout)
        self.assertEqual((out["format"], out["has_lines"]), (1, True))
        self.assertEqual(out["crashes"][0]["frames"][3]["function"], "module_start")

    def test_bad_input(self):
        with self.assertRaises(pspsym.SymError):
            pspsym.Elf(b"PBP\0" + b"\0" * 64)
        with self.assertRaises(pspsym.SymError):
            pspsym.symbolize(str(ELF), "no crashes here\n")


if __name__ == "__main__":
    unittest.main()
