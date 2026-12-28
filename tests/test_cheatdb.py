"""Offline test for the database backup of `pspdb cheat --db` (no PSP)"""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspdb  # noqa: E402


class Card:
    def __init__(self, bak=None, copied=None, renames=True):
        self.bak, self.copied, self.calls = bak, copied, []
        self.file_commands = renames        # what pspfiles.supported() remembers

    def list_dir(self, path):
        return [] if self.bak is None else [(False, self.bak, "CHEAT.DB.bak")]

    def request(self, cmd, a, b, c=0, extra=b""):
        dst = extra[a:a + b].decode().rsplit("/", 1)[1]
        self.calls.append(("copy " if cmd == pspdb.CMD_COPY else "rename to ") + dst)
        return self.copied if cmd == pspdb.CMD_COPY else 0, b""

    def delete(self, path):
        self.calls.append("delete " + path)


class BackupTest(unittest.TestCase):
    DB = "ms0:/x/CHEAT.DB"

    def run_backup(self, card, size=8_000_000):
        pspdb.cheat_db_backup(card, self.DB, size)
        return card.calls

    def test_made_once(self):
        self.assertEqual(self.run_backup(Card(copied=8_000_000)),
                         ["copy CHEAT.DB.bak.tmp", "rename to CHEAT.DB.bak"])
        self.assertEqual(self.run_backup(Card(copied=8_000_000, renames=False)), ["copy CHEAT.DB.bak"])
        self.assertEqual(self.run_backup(Card(bak=7_999_000)), [])
        self.assertEqual(self.run_backup(Card(bak=29), 62), [])     # a tiny database doubles with one code

    def test_failed_copy_is_removed(self):
        card = Card(copied=-1)
        with self.assertRaises(pspdb.PspError):
            self.run_backup(card)
        self.assertEqual(card.calls, ["copy CHEAT.DB.bak.tmp", "delete " + self.DB + ".bak.tmp"])

    def test_cut_short_backup_stops(self):
        with self.assertRaises(pspdb.PspError):
            self.run_backup(Card(bak=1_000_000))
        with self.assertRaises(pspdb.PspError):
            self.run_backup(Card(bak=5_000_000))
        with self.assertRaises(pspdb.PspError):         # a small database too
            self.run_backup(Card(bak=10_000), 40_000)


if __name__ == "__main__":
    unittest.main()
