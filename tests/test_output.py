"""Tests for `pspdb output` (output_cmd): the drop/restart/first-sync logic.

output_cmd's pull() loop decides when a "bytes were dropped (buffer full)" warning
is real (we fell behind mid-follow) versus when the ring simply holds only the tail
of output that predates the first read. These tests drive it with a scripted fake
whose .output(cursor) returns queued (status, total, dropped, data) tuples.
"""
import io
import unittest
from contextlib import redirect_stdout, redirect_stderr
from unittest import mock

from fakepsp import pspdb


class FakeOut:
    """Stands in for Psp: each .output() call returns the next queued item, or
    raises a queued exception (used to end follow mode with KeyboardInterrupt)."""

    def __init__(self, script):
        self.script = list(script)
        self.calls = 0

    def output(self, cursor):
        self.calls += 1
        item = self.script.pop(0)
        if isinstance(item, BaseException):
            raise item
        return item


def run(script, follow):
    out, err = io.StringIO(), io.StringIO()
    fake = FakeOut(script)
    with mock.patch.object(pspdb.time, "sleep", lambda s: None):
        with redirect_stdout(out), redirect_stderr(err):
            pspdb.output_cmd(fake, follow)
    return out.getvalue(), err.getvalue()


class OutputCmd(unittest.TestCase):
    def test_first_read_tail_is_informational_not_a_drop_warning(self):
        # ring kept the last 8000 of 10000 bytes; a one-shot read of the tail is
        # expected, not a buffer-full loss.
        out, err = run([(0, 10000, 2000, b"X" * 8000)], follow=False)
        self.assertEqual(out, "X" * 8000)
        self.assertNotIn("buffer full", err)
        self.assertIn("earlier output not shown", err)

    def test_clean_first_read_is_silent(self):
        out, err = run([(0, 6, 0, b"hello\n")], follow=False)
        self.assertEqual(out, "hello\n")
        self.assertEqual(err, "")

    def test_mid_follow_drop_warns_once(self):
        script = [
            (0, 100, 0, b"a" * 100),          # pre-loop: baseline, no drop
            (0, 9000, 1000, b"b" * 8000),     # in loop: we fell behind -> real drop
            KeyboardInterrupt(),              # end follow
        ]
        out, err = run(script, follow=True)
        self.assertEqual(out, "a" * 100 + "b" * 8000 + "\n")   # trailing \n from the Ctrl-C handler
        self.assertEqual(err.count("buffer full"), 1)
        self.assertIn("900 bytes were dropped", err)   # dropped(1000) - cursor(100)

    def test_restart_resets_the_drop_warning(self):
        # a real drop, then a restart, then another real drop: both must warn
        # (the restart must clear warned_dropped -- otherwise the second is silent).
        script = [
            (0, 200, 0, b"a" * 200),          # baseline
            (0, 9000, 1000, b"b" * 8000),     # drop #1
            (0, 30, 5, b"ignored"),           # total < cursor -> restart detected
            (0, 30, 0, b"c" * 30),            # fresh baseline of the new program
            (0, 9000, 1000, b"d" * 8000),     # drop #2 in the new program
            KeyboardInterrupt(),
        ]
        out, err = run(script, follow=True)
        self.assertIn("program restarted", err)
        self.assertEqual(err.count("buffer full"), 2)

    def test_capture_off_and_old_plugin_raise(self):
        with self.assertRaises(pspdb.PspError) as cm:
            run([(pspdb.OUTPUT_OFF, 0, 0, b"")], follow=False)
        self.assertIn("not being captured", str(cm.exception))
        with self.assertRaises(pspdb.PspError) as cm:
            run([(-1, 0, 0, b"")], follow=False)
        self.assertIn("older than 2.17", str(cm.exception))


if __name__ == "__main__":
    unittest.main()
