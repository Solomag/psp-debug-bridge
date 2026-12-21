"""Offline test for `pspdb symbolize` (no PSP): python -I -X utf8 -m unittest discover tests"""
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspdb  # noqa: E402

ELF = ROOT / "tools" / "testprx" / "rctest.elf"     # PRX-linked at 0: test_thread 0x0, module_start 0x104
LOG = """=== crash 2026-12-21 10:00:00, game NPXX00001, pspdb 1 ===
Exception - Address error on load (code 4)
Thread    - 0x04000001 user_main
EPC       - 0x08804110  rctest + 0x110
RA        - 0x08804070  rctest + 0x70
BadVAddr  - 0x00000000
=== crash 2026-12-21 10:05:00, game NPXX00001, pspdb 2 ===
EPC       - 0x08804010  rctest + 0x10
RA        - 0x0880dead  other + 0x9000
"""


class Symbolize(unittest.TestCase):
    def setUp(self):
        self.syms = pspdb.elf_symbols(ELF.read_bytes())

    def test_lookup(self):
        self.assertEqual(pspdb.sym_lookup(self.syms, 0x110), "module_start + 0xC")
        self.assertEqual(pspdb.sym_lookup(self.syms, 0x104), "module_start")
        self.assertIsNone(pspdb.sym_lookup(self.syms, 0x9000000))

    def test_latest_crash_only(self):
        out = "\n".join(pspdb.symbolize_text(LOG.split("=== crash")[-1], self.syms))
        self.assertIn("->  test_thread + 0x10", out)
        self.assertIn("no symbol", out)             # RA in another module, far outside the ELF

    def test_both_crashes(self):
        out = "\n".join(pspdb.symbolize_text(LOG, self.syms))
        self.assertIn("->  module_start + 0xC", out)
        self.assertIn("->  log_line + 0x4", out)

    def test_cli_offline(self):
        log = Path(__file__).with_name("_crash.tmp")
        log.write_text(LOG, "utf-8")
        try:
            r = subprocess.run([sys.executable, "-I", "-X", "utf8", str(ROOT / "pc" / "pspdb.py"),
                                "symbolize", str(ELF), str(log)], capture_output=True, text=True)
        finally:
            log.unlink()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("test_thread + 0x10", r.stdout)       # latest crash is the default
        self.assertNotIn("module_start + 0xC", r.stdout)

    def test_not_elf(self):
        with self.assertRaises(pspdb.PspError):
            pspdb.elf_symbols(b"PBP\0" + b"\0" * 64)


if __name__ == "__main__":
    unittest.main()
