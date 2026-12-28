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
