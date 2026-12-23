"""Offline test for the database backup of `pspdb cheat --db` (no PSP)"""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspdb  # noqa: E402


class Card:
    def __init__(self, bak=None, copied=None):
        self.bak, self.copied, self.calls = bak, copied, []

    def list_dir(self, path):
        return [] if self.bak is None else [(False, self.bak, "CHEAT.DB.bak")]

    def request(self, cmd, a, b, extra=b""):
        self.calls.append("copy")
        return self.copied, b""

    def delete(self, path):
        self.calls.append("delete " + path)


class BackupTest(unittest.TestCase):
    DB = "ms0:/x/CHEAT.DB"

    def run_backup(self, card, size=8_000_000):
        pspdb.cheat_db_backup(card, self.DB, size)
        return card.calls

    def test_made_once(self):
        self.assertEqual(self.run_backup(Card(copied=8_000_000)), ["copy"])
        self.assertEqual(self.run_backup(Card(bak=7_999_000)), [])
        self.assertEqual(self.run_backup(Card(bak=29), 62), [])     # a tiny database doubles with one code

    def test_failed_copy_is_removed(self):
        card = Card(copied=-1)
        with self.assertRaises(pspdb.PspError):
            self.run_backup(card)
        self.assertEqual(card.calls, ["copy", "delete " + self.DB + ".bak"])

    def test_cut_short_backup_stops(self):
        with self.assertRaises(pspdb.PspError):
            self.run_backup(Card(bak=1_000_000))
        with self.assertRaises(pspdb.PspError):
            self.run_backup(Card(bak=5_000_000))


if __name__ == "__main__":
    unittest.main()
