"""Offline test for `pspdb scan` (no PSP): python -I -X utf8 -m unittest discover tests"""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspscan  # noqa: E402

BASE = pspscan.RAM_BASE


class Memory:
    def __init__(self, size=2 * 1024 * 1024):
        self.data = bytearray(size)
        self.requests = []

    def read(self, addr, n):
        self.requests.append((addr, n))
        return bytes(self.data[addr - BASE:addr - BASE + n])

    def set(self, off, value, width=4):
        self.data[off:off + width] = value.to_bytes(width, "little")


def new(m, width=4, value=None):
    return pspscan.Scan.new(m.read, BASE, len(m.data), width, value, progress=False)


class ScanTest(unittest.TestCase):
    def test_known_value_narrows_to_one(self):
        m = Memory()
        for off in (0x100, 0x2000, 0x150000):
            m.set(off, 100)
        s = new(m, value=100)
        self.assertEqual(s.count, 3)
        m.set(0x2000, 93)
        s.refine(m.read, "down", 7, progress=False)
        self.assertEqual(s.first(10), [(BASE + 0x2000, 93)])

    def test_unknown_value_steps(self):
        m = Memory()
        m.set(0x40, 5, 2)
        m.set(0x80, 5, 2)
        s = new(m, width=2)
        self.assertEqual(s.count, len(m.data) // 2)
        m.set(0x40, 9, 2)
        m.set(0x80, 2, 2)
        s.refine(m.read, "changed", progress=False)
        self.assertEqual(s.count, 2)
        s.refine(m.read, "same", progress=False)
        m.set(0x40, 10, 2)
        s.refine(m.read, "up", progress=False)
        self.assertEqual(s.first(10), [(BASE + 0x40, 10)])

    def test_few_left_reads_only_their_pages(self):
        m = Memory()
        m.set(0x10, 7)
        m.set(0x1F0000, 7)
        s = new(m, value=7)
        m.requests.clear()
        m.set(0x10, 8)
        s.refine(m.read, "eq", 7, progress=False)
        self.assertEqual(s.first(10), [(BASE + 0x1F0000, 7)])
        self.assertEqual(sum(n for _, n in m.requests), 2 * pspscan.PAGE)

    def test_wraps_and_signs(self):
        self.assertEqual(pspscan.number("-1", 1), 0xFF)
        self.assertEqual(pspscan.number("0x10", 4), 16)
        for bad in ("256", "-129", "1.5", "x"):
            with self.assertRaises(pspscan.ScanError):
                pspscan.number(bad, 1)

    def test_file_round_trip_and_damage(self):
        m = Memory(8192)
        m.set(0x20, 3)
        s = new(m, value=3)
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "scan.bin"
            s.save(path)
            again = pspscan.Scan.load(path)
            self.assertEqual((again.start, again.width, again.first(5)), (BASE, 4, [(BASE + 0x20, 3)]))
            new(m).save(path)
            self.assertEqual(pspscan.Scan.load(path).count, 2048)
            path.write_bytes(path.read_bytes()[:100])
            with self.assertRaises(pspscan.ScanError):
                pspscan.Scan.load(path)

    def test_step_arguments(self):
        m = Memory(8192)
        s = new(m)
        for op, value in (("eq", None), ("changed", 1), ("nope", None)):
            with self.assertRaises(pspscan.ScanError):
                s.refine(m.read, op, value, progress=False)

    def test_address(self):
        self.assertEqual(pspscan.address("0x08800004", 4), 0x08800004)
        for bad in ("100000000", "-4", "08800001", "hp"):
            with self.assertRaises(pspscan.ScanError):
                pspscan.address(bad, 4)

    def test_cheat_code(self):
        self.assertEqual(pspscan.cheat_lines(BASE + 0x1234, 99, 2, "hp"), ["_C0 hp", "_L 0x10001234 0x00000063"])
        self.assertEqual(pspscan.cheat_lines(BASE + 4, 1, 4, "n")[1], "_L 0x20000004 0x00000001")
        with self.assertRaises(pspscan.ScanError):
            pspscan.cheat_lines(0x04000000, 1, 4, "vram")


if __name__ == "__main__":
    unittest.main()
