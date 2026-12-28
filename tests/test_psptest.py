"""Offline tests for `pspdb test` with a fake PSP: python -I -X utf8 -m unittest discover tests"""
import contextlib
import io
import json
import struct
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspdb  # noqa: E402
import pspsym  # noqa: E402
import psptest  # noqa: E402

W, H = 40, 20
ELF = ROOT / "tests" / "data" / "frames.elf"
OLD = "=== crash 1, game A, pspdb 1 ===\r\nEPC       - 0x08804004  frames + 0x4\r\n\r\n"
NEW = "=== crash 2, game A, pspdb 2 ===\r\nEPC       - 0x08804004  frames + 0x4\r\n\r\n"


def screen(value=0, spot=0):
    """a flat picture; the first `spot` pixels are white"""
    return b"\xff" * (spot * 3) + bytes([value]) * ((W * H - spot) * 3)


class FakePsp:
    def __init__(self):
        self.rgb, self.log, self.commands, self.released, self.dead = screen(), OLD, [], False, False
        self.on = {}

    def frame(self):
        return self.rgb, W, H

    def at(self, path):
        return path

    def list_dir(self, _path):
        if self.dead:
            raise OSError("no answer")
        return [(False, len(self.log), "crash.log")] if self.log else []

    def get_file(self, _path):
        return self.log.encode()

    def input(self, mask, ms):
        self.released = (mask, ms) == (0, 0)

    def do(self, words):
        self.commands.append(words)
        if words[0] in self.on:
            self.on[words[0]]()


class Run(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        (self.dir / "ref.png").write_bytes(pspdb.png(screen(), W, H))
        self.psp = FakePsp()

    def run_test(self, text, **kw):
        sc = self.dir / "s.txt"
        sc.write_text(text, "utf-8")
        t = psptest.Test(sc, pspdb.script_lines(text), self.psp, self.psp.do, pspdb.png,
                         lambda elf, log: pspsym.symbolize(elf, log), self.dir / "out", **kw)
        with contextlib.redirect_stdout(io.StringIO()):
            code = t.run()
        saved = json.loads((self.dir / "out" / "result.json").read_text("utf-8"))
        self.assertEqual(saved["exit_code"], code)
        self.assertTrue(self.psp.released or code == psptest.SETUP)
        return code, saved

    def test_pass(self):
        code, r = self.run_test("run ms0:/x\nwait\npress x\nexpect ref.png within=0\n")
        self.assertEqual((code, r["result"]), (psptest.PASSED, "passed"))
        self.assertEqual([c[0] for c in self.psp.commands], ["run", "wait", "press"])

    def test_tolerance_and_ignore(self):
        self.psp.rgb = screen(10)                                  # off by 10 everywhere
        self.assertEqual(self.run_test("expect ref.png within=0\n")[0], psptest.PASSED)
        self.assertEqual(self.run_test("expect ref.png within=0 tolerance=9\n")[0], psptest.FAILED)
        self.assertTrue(list((self.dir / "out").glob("*.diff.png")))
        self.psp.rgb = screen(0, spot=40)                          # 5 % of the pixels
        self.assertEqual(self.run_test("expect ref.png within=0\n")[0], psptest.FAILED)
        self.assertEqual(self.run_test("expect ref.png within=0 max=5\n")[0], psptest.PASSED)
        self.assertEqual(self.run_test("expect ref.png within=0 ignore=0,0,40,1\n")[0], psptest.PASSED)

    def test_crash_with_stack(self):
        self.psp.on["press"] = lambda: setattr(self.psp, "log", OLD + NEW)
        code, r = self.run_test("press x\nexpect ref.png\n", elf=str(ELF))
        self.assertEqual(code, psptest.CRASHED)
        self.assertEqual(r["crash"]["count"], 1)                    # the old one does not count
        self.assertEqual(r["crash"]["stack"]["crashes"][0]["frames"][0]["function"], "leaf_crash")
        self.assertEqual(len(r["steps"]), 1)                        # stopped at once

    def test_waits_for_the_whole_crash_entry(self):
        parts = [OLD + NEW.rstrip() + "\r\n", OLD + NEW.rstrip() + "\r\nStack 0x09FFF000: 08804020\r\n\r\n"]
        self.psp.on["press"] = lambda: setattr(self.psp, "log", parts[0])
        read = self.psp.get_file

        def get_file(path):                 # the PSP finishes the entry after the first look
            data = read(path)
            if self.psp.log == parts[0]:
                self.psp.log = parts[1]
            return data
        self.psp.get_file = get_file
        code, r = self.run_test("press x\n")
        self.assertEqual(code, psptest.CRASHED)
        self.assertIn("Stack 0x09FFF000", r["crash"]["log"])

    def test_update_waits_for_a_still_screen(self):
        frames = [screen(1), screen(100), screen(200)]
        self.psp.frame = lambda: (frames.pop(0) if len(frames) > 1 else frames[0], W, H)
        self.assertEqual(self.run_test("expect a.png\n", update=True)[0], psptest.PASSED)
        self.assertEqual(psptest.read_png((self.dir / "a.png").read_bytes())[0], screen(200))

    def test_update_sees_a_slow_drift(self):
        looks = [0]

        def frame():
            looks[0] += 1
            return screen(min(100, looks[0] * 10)), W, H       # 10 more on every look, then still
        self.psp.frame = frame
        self.assertEqual(self.run_test("expect a.png\n", update=True)[0], psptest.PASSED)
        self.assertEqual(psptest.read_png((self.dir / "a.png").read_bytes())[0][0], 90 + 10)

    def test_overrun_and_bad_reference(self):
        self.psp.on["press"] = lambda: time.sleep(0.3)
        self.assertEqual(self.run_test("timeout 0.2\npress x\n")[0], psptest.TIMEOUT)
        (self.dir / "bad.png").write_bytes(b"\x89PNG\r\n\x1a\n")
        with self.assertRaises(psptest.ScenarioError):
            psptest.Test(self.dir / "s.txt", pspdb.script_lines("expect bad.png\n"), self.psp, self.psp.do,
                         pspdb.png, None, self.dir / "out")

    def test_old_result_is_removed(self):
        out = self.dir / "res"
        out.mkdir()
        (out / "result.json").write_text('{"result": "passed"}', "utf-8")
        (out / "junit.xml").write_text("<testsuite/>", "utf-8")
        o = pspdb.make_parser().parse_args(["--out", str(out), "test", str(self.dir / "missing.txt")])
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(pspdb.run_test(o), psptest.SETUP)
        self.assertFalse((out / "result.json").exists())
        self.assertFalse((out / "junit.xml").exists())

    def junit(self):
        import xml.etree.ElementTree as ET
        return ET.parse(self.dir / "out" / "junit.xml").getroot()

    def test_junit_report(self):
        self.run_test("press x\nexpect ref.png within=0\n")
        suite = self.junit()
        self.assertEqual((suite.get("name"), suite.get("tests"), suite.get("failures"), suite.get("errors")),
                         ("s", "2", "0", "0"))
        self.assertEqual([c.get("name") for c in suite], ["line 1: press x", "line 2: expect ref.png within=0"])

        def fail():
            raise RuntimeError('no "such" <file> & more\nsecond line')
        self.psp.on["run"] = fail
        self.run_test("press x\nrun ms0:/x\npress o\nsleep 0\n")
        suite = self.junit()
        self.assertEqual((suite.get("tests"), suite.get("failures"), suite.get("skipped")), ("4", "1", "2"))
        self.assertIn('no "such" <file> & more\nsecond line', suite[1].find("failure").get("message"))
        self.assertEqual([c.find("skipped") is not None for c in suite], [False, False, True, True])

        self.psp.on.clear()
        self.psp.on["press"] = lambda: setattr(self.psp, "log", OLD + NEW)
        self.run_test("press x\nexpect ref.png\n", elf=str(ELF))
        suite = self.junit()
        self.assertEqual((suite.get("errors"), suite.get("failures")), ("1", "0"))
        self.assertIn("leaf_crash", suite.find("testcase/error").text)

        self.psp.dead = True
        self.run_test("press x\n")
        suite = self.junit()
        self.assertEqual((suite.get("errors"), suite.get("skipped")), ("1", "1"))
        self.assertIn("cannot reach the PSP", suite.find("testcase/error").get("message"))

    def test_old_crash_is_not_ours(self):
        self.assertEqual(self.run_test("press x\n")[0], psptest.PASSED)

    def test_command_error_and_timeout(self):
        def fail():
            raise RuntimeError("no such file")
        self.psp.on["run"] = fail
        code, r = self.run_test("run ms0:/x\npress x\n")
        self.assertEqual(code, psptest.FAILED)
        self.assertIn("line 1: no such file", r["error"])
        self.assertEqual(self.run_test("timeout 0.2\nsleep 30\npress x\n")[0], psptest.TIMEOUT)

    def test_unreachable(self):
        self.psp.dead = True
        self.assertEqual(self.run_test("press x\n")[0], psptest.SETUP)

    def test_update_then_match(self):
        self.psp.rgb = screen(200)
        self.assertEqual(self.run_test("expect new/a.png\n", update=True)[0], psptest.PASSED)
        self.assertEqual(self.run_test("expect new/a.png within=0\n")[0], psptest.PASSED)

    def test_bad_scenario(self):
        for text in ("expect missing.png\n", "expect ref.png speed=1\n", "timeout soon\n"):
            with self.assertRaises(psptest.ScenarioError, msg=text):
                psptest.Test(self.dir / "s.txt", pspdb.script_lines(text), self.psp, self.psp.do,
                             pspdb.png, None, self.dir / "out")

    def test_png_filters(self):
        rows = [bytes([10, 20, 30, 40, 50, 60]), bytes([11, 22, 33, 44, 55, 66])]
        raw = b"\x01" + bytes([10, 20, 30, 30, 30, 30]) + b"\x02" + bytes([1, 2, 3, 4, 5, 6])   # sub, up

        def chunk(tag, body):
            return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
        data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 2, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
        self.assertEqual(psptest.read_png(data), (rows[0] + rows[1], 2, 2))


class Cli(unittest.TestCase):
    def test_bad_command_line_is_not_a_crash(self):
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(pspdb.main(["test", "s.txt", "--timeout", "5m"]), psptest.SETUP)

    def test_line_rules(self):
        for words in (["test", "x"], ["--usb", "ping"], ["symbolize", "a"]):
            with self.assertRaises(pspdb.PspError):
                pspdb.run_line(None, words, 300)


if __name__ == "__main__":
    unittest.main()
