"""Offline test of the recording file (no PSP)"""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspdb  # noqa: E402
import pspmacro  # noqa: E402


class MacroTest(unittest.TestCase):
    def test_round_trip(self):
        data = pspmacro.STEP.pack(30, 128, 128, pspdb.BUTTONS["x"] | pspdb.BUTTONS["right"]) \
            + pspmacro.STEP.pack(5, 0, 252, 0)
        text = pspmacro.to_text(data, pspdb.BUTTONS)
        self.assertIn("30 right+x\n", text)
        self.assertIn("5 - 0 252\n", text)
        self.assertEqual(pspmacro.from_text(text, pspdb.parse_buttons), data)

    def test_long_step_is_split(self):
        data = pspmacro.from_text("70000 x  # held\n", pspdb.parse_buttons)
        self.assertEqual([s[0] for s in pspmacro.STEP.iter_unpack(data)], [65535, 4465])
        self.assertAlmostEqual(pspmacro.seconds(data), 70000 * 1001 / 60000)

    def test_bad_lines(self):
        for text in ("", "x", "0 x", "3 x 1", "3 x 300 0", "a -"):
            with self.assertRaises(pspmacro.MacroError, msg=text):
                pspmacro.from_text(text, pspdb.parse_buttons)
        with self.assertRaises(pspdb.PspError):
            pspmacro.from_text("3 jump", pspdb.parse_buttons)
        with self.assertRaises(pspmacro.MacroError):
            pspmacro.from_text("1 x\n" * (pspmacro.MAX_STEPS + 1), pspdb.parse_buttons)

    def test_limits_match_the_plugin(self):
        header = (ROOT / "plugin" / "common" / "rc_protocol.h").read_text(encoding="utf-8")
        self.assertIn(f"#define RC_MACRO_MAX    {pspmacro.MAX_STEPS}", header)
        self.assertIn(f"#define RC_MACRO_CHUNK  {pspmacro.CHUNK}", header)


if __name__ == "__main__":
    unittest.main()
