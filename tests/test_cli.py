"""Offline tests of the command line's error handling (the PSP is tests/fakepsp.py)"""
import contextlib
import io
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from fakepsp import LOST, UNANSWERED, Card, FakePsp, pspdb


class CliTest(unittest.TestCase):
    def setUp(self):
        saved = mock.patch.object(pspdb, "save_state", lambda *a: None)     # not the real pspdb.json
        saved.start()
        self.addCleanup(saved.stop)

    def run_cmd(self, p, cmd, *args):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            pspdb.command(p, cmd, list(args), 300)
        return out.getvalue()

    def test_root_follows_the_plugin(self):
        for more, want in (("", "ms0:"), ("root=ef0:\n", "ef0:"), ("root=ms0:\n", "ms0:"), ("root=flash0:\n", "ms0:")):
            p = FakePsp(Card({f"{want}/SEPLUGINS/pspdb/pspdb.log": b"[k] the log\n"}))
            p.drive, p.info_more = None, more
            self.assertEqual((p.root(), p.at("ms0:/A/b"), p.at("flash0:/x")), (want, want + "/A/b", "flash0:/x"))
            self.assertIn("the log", self.run_cmd(p, "log"))
            self.assertEqual([cmd for cmd, _ in p.log].count(pspdb.CMD_INFO), 1)     # asked once

    def test_exit_that_never_reached_the_psp_fails(self):
        p = FakePsp(Card())
        p.down = True
        with self.assertRaisesRegex(pspdb.PspError, "exit not sent"):
            self.run_cmd(p, "exit")

    def test_exit_without_a_reply_is_ok(self):
        p = FakePsp(Card())
        p.cut = (0, UNANSWERED, False)
        self.assertIn("ok", self.run_cmd(p, "exit"))

    def test_exit_and_home_refused_fail(self):
        for cmd in ("exit", "home"):
            with self.assertRaises(pspdb.PspError):
                self.run_cmd(FakePsp(Card()), cmd)      # the fake answers -1

    def test_bright_levels_and_percent(self):
        p = FakePsp(Card())
        self.assertIn("brightness 24", self.run_cmd(p, "bright", "0"))     # level 0 -> 24
        self.assertIn("brightness 72", self.run_cmd(p, "bright", "2"))     # level 2 -> 72
        self.assertIn("brightness 50", self.run_cmd(p, "bright", "50%"))   # raw percent
        self.assertIn("brightness 100", self.run_cmd(p, "bright", "100%"))

    def test_bright_rejects_bad_arguments(self):
        p = FakePsp(Card())
        for bad in ([], ["4"], ["-1"], ["x"], ["101%"], ["-5%"], ["1", "2"]):
            with self.assertRaises(pspdb.PspError):
                self.run_cmd(p, "bright", *bad)

    def test_panel_on_off(self):
        p = FakePsp(Card())
        self.assertIn("ok", self.run_cmd(p, "panel", "off"))
        self.assertIn("ok", self.run_cmd(p, "panel", "on"))
        for bad in ([], ["maybe"], ["on", "off"]):
            with self.assertRaises(pspdb.PspError):
                self.run_cmd(p, "panel", *bad)

    def test_bright_and_panel_need_the_new_plugin(self):
        p = FakePsp(Card(), old=True)
        with self.assertRaisesRegex(pspdb.PspError, "2.18"):
            self.run_cmd(p, "bright", "1")
        with self.assertRaisesRegex(pspdb.PspError, "2.18"):
            self.run_cmd(p, "panel", "off")

    def test_modlog_lists_the_started_modules(self):
        p = FakePsp(Card())
        p.modlog_lines = ("H|63|3|1e240\n"
                    "S|60|3e8|12ab|sceNetInet|8804000|1000|2800|1006|1|2|0\n"
                    "X|61\n"
                    "S|62|1b58|12cd|PataponGame|8900000|20000|30000|0|1|1|1\n")
        out = self.run_cmd(p, "modlog").splitlines()
        self.assertIn("started since pspdb: 99", out[0])
        self.assertIn("97 of them are no longer kept", out[0])
        self.assertIn("123.5 s", out[0])
        self.assertRegex(out[2], r"^ +96 +1\.000  000012AB  08804000 +10240  1\.2 +sceNetInet \[u\]  \(unloaded since\)$")
        self.assertRegex(out[3], r"^ +98 +7\.000  000012CD  08900000 +196608  1\.1 +PataponGame \[u\]$")
        self.assertEqual(len(self.run_cmd(p, "modlog", "patapon").splitlines()), 3)
        with tempfile.TemporaryDirectory() as d:
            self.run_cmd(p, "modlog", "save", os.path.join(d, "m.json"))
            j = json.loads(Path(d, "m.json").read_text())
        self.assertEqual((j["total"], j["lost"], j["modules"][1]["loaded"]), (99, 1, True))

    def test_modlog_of_an_older_plugin_and_of_a_broken_line(self):
        with self.assertRaisesRegex(pspdb.PspError, "older than 2.14"):
            self.run_cmd(FakePsp(Card()), "modlog")
        p = FakePsp(Card())
        p.modlog_lines = "H|64|60|0\nX|4\nS|5|0|1|a|0|0|0|0|0|0|1\n"       # written over while it was read
        self.assertIn("pspdb: 100, 99 of them are no longer kept", self.run_cmd(p, "modlog"))
        p.modlog_lines = "H|1|1|0\nS|0|zz|1|a|0|0|0|0|0|0|1\n"
        with self.assertRaisesRegex(pspdb.PspError, "makes no sense"):
            self.run_cmd(p, "modlog")

    def test_brackets_in_an_rm_mask_are_literal(self):
        card = Card({"ms0:/d/a [EU].iso": b"1", "ms0:/d/a E.iso": b"2", "ms0:/d/a U.iso": b"3"})
        self.run_cmd(FakePsp(card), "rm", "ms0:/d/a [EU]*")
        self.assertEqual(sorted(card.under("ms0:/d")), ["a E.iso", "a U.iso"])

    def test_long_path_fails_on_the_pc(self):
        p = FakePsp(Card())
        path = "ms0:/" + "я" * 98                       # 201 bytes of UTF-8
        for call in (lambda: p.get_file(path), lambda: p.put_file(b"x", path), lambda: p.delete(path),
                     lambda: p.list_dir(path), lambda: p.mkdir(path)):
            with self.assertRaisesRegex(pspdb.PspError, "path too long"):
                call()
        self.assertEqual(p.log, [])

    def test_get_of_a_folder_name_is_refused(self):
        with self.assertRaisesRegex(pspdb.PspError, "names no file"):
            self.run_cmd(FakePsp(Card()), "get", "ms0:/PSP/")

    def test_get_keeps_the_old_file_when_the_link_is_lost(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "f"
            out.write_bytes(b"old")
            p = FakePsp(Card({"ms0:/f": b"new"}))
            self.run_cmd(p, "get", "ms0:/f", str(out))
            self.assertEqual(out.read_bytes(), b"new")
            self.assertEqual(os.listdir(tmp), ["f"])
            p.cut = (p.count, LOST, True)
            with mock.patch("time.sleep"), self.assertRaises((OSError, pspdb.PspError)):
                self.run_cmd(p, "get", "ms0:/f", str(out))
            self.assertEqual(out.read_bytes(), b"new")

    def test_bad_number_is_a_usage_error(self):
        with mock.patch.object(pspdb, "Psp", lambda *a: FakePsp(Card())), \
                contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(pspdb.main(["battery", "x"]), 2)
        self.assertIn("bad argument", err.getvalue())

    def test_view_keys_in_a_russian_layout(self):
        with mock.patch.object(pspdb.os, "name", "nt"):
            self.assertEqual(pspdb.view_key("Cyrillic_ya", ord("Z")), "z")
            self.assertEqual(pspdb.view_key("??", ord("H")), "h")
            self.assertEqual(pspdb.view_key("Up", 38), "up")


class StateTest(unittest.TestCase):
    def test_state_file_is_replaced_whole(self):
        with tempfile.TemporaryDirectory() as tmp:
            state = Path(tmp) / "pspdb.json"
            with mock.patch.object(pspdb, "STATE_FILE", state), \
                    mock.patch.object(pspdb, "OLD_STATE_FILE", Path(tmp) / "psp.json"):
                state.write_text('{"ip": "1.', encoding="utf-8")        # half written
                self.assertEqual(pspdb.load_state(), {})
                pspdb.save_state("ip", "1.2.3.4")
                self.assertEqual(json.loads(state.read_text(encoding="utf-8")), {"ip": "1.2.3.4"})
                with mock.patch("os.replace", side_effect=OSError):     # the old one stays
                    pspdb.save_state("ip", "5.6.7.8")
                self.assertEqual(pspdb.load_state(), {"ip": "1.2.3.4"})
                self.assertEqual(os.listdir(tmp), ["pspdb.json"])


if __name__ == "__main__":
    unittest.main()
