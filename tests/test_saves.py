"""Offline test for `pspdb saves` (no PSP): python -I -X utf8 -m unittest discover tests"""
import contextlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fakepsp import HALF, LOST, UNANSWERED, Card, FakePsp, sfo  # noqa: E402
import pspdb  # noqa: E402
import pspsaves  # noqa: E402

S = "ms0:/PSP/SAVEDATA"
NAME = "ULUS10000DATA00"
V1 = {"PARAM.SFO": sfo(TITLE="Game", SAVEDATA_TITLE="Slot 1", SAVEDATA_DETAIL="Level 1"),
      "DATA.BIN": b"\x01" * 3000, "ICON0.PNG": b"png", "SUB/MORE.BIN": b"more"}
V2 = {**V1, "PARAM.SFO": sfo(TITLE="Game", SAVEDATA_TITLE="Slot 1", SAVEDATA_DETAIL="Level 2"),
      "DATA.BIN": b"\x01" * 2999 + b"\x02", "NEW.BIN": b""}


def card(files=V1, name=NAME, **more):
    c = Card({f"{S}/{name}/{k}": v for k, v in files.items()})
    c.put(f"{S}/ARK_01234/SETTINGS.TXT", b"ark")
    for path, data in more.items():
        c.put(f"{S}/{path}", data)
    return c


class SavesTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.new_store()
        self.root = Path(tmp.name)
        self.new_store()
        for what in ("time.sleep", "os.fsync"):         # fsync: hundreds of runs, minutes on a disk
            p = mock.patch(what)
            p.start()
            self.addCleanup(p.stop)

    n = 0
    root = Path(".")

    def new_store(self):
        SavesTest.n += 1
        self.store = self.root / f"s{SavesTest.n}"
        os.environ["PSPDB_SAVES"] = str(self.store)

    def saves(self, p, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            pspdb.files_cmd(p, "pspsaves", list(args))
        return out.getvalue()

    def test_psp_go_storage(self):
        """a plugin that runs from ef0: (PSP Go): the saves are read from and put back to ef0:"""
        c = Card({f"ef0:/PSP/SAVEDATA/{NAME}/{k}": v for k, v in V1.items()})
        p = FakePsp(c)
        p.drive, p.info_more = None, "root=ef0:\n"
        self.assertIn(NAME, self.saves(p))
        self.assertIn("1 ", self.saves(p, "backup", NAME))
        c.put(f"ef0:/PSP/SAVEDATA/{NAME}/DATA.BIN", b"changed")
        self.saves(p, "restore", NAME, "1")
        self.assertEqual(c.get(f"ef0:/PSP/SAVEDATA/{NAME}/DATA.BIN"), V1["DATA.BIN"])
        self.assertFalse([k for k in c.items if k.lower().startswith("ms0:/")])

    def test_folder_read_fails_halfway(self):
        """the card stops in the middle of a folder: an error at once, the link still usable, no backup of half"""
        p = FakePsp(card())
        p.list_fails = -0x7FFEFFFB
        with self.assertRaises(pspdb.PspError) as e:
            p.list_dir(S)
        self.assertIn("0x80010005", str(e.exception))
        self.assertFalse(p.link.dead)
        with self.assertRaises((pspdb.PspError, SystemExit)):
            self.saves(p, "backup", NAME)
        self.assertEqual(self.versions(), [])
        p.list_fails = None
        self.assertEqual(len(p.list_dir(f"{S}/{NAME}")), 4)

    def versions(self, name=NAME):
        with contextlib.redirect_stdout(io.StringIO()):
            return pspsaves.versions(self.store, name)

    def content(self, v):
        return {rel: v.read(rel) for rel in v.files}

    def two_versions(self):
        """versions 1 and 2 on the PC, V2 on the PSP"""
        c = card()
        self.saves(FakePsp(c), "backup", NAME)
        for k, v in V2.items():
            c.put(f"{S}/{NAME}/{k}", v)
        self.saves(FakePsp(c), "backup", NAME)
        return c

    def test_list(self):
        c = card()
        self.assertIn("Game | Slot 1 | Level 1", self.saves(FakePsp(c)))
        self.assertIn("not on the PC", self.saves(FakePsp(c)))
        self.saves(FakePsp(c), "backup")
        self.assertIn("1 on the PC", self.saves(FakePsp(c)))
        self.assertIn("ARK custom firmware", self.saves(FakePsp(c)))

    def test_backup_copies_only_what_changed(self):
        c = self.two_versions()
        v1, v2 = self.versions()
        self.assertEqual((self.content(v1), self.content(v2)), (V1, V2))
        p = FakePsp(c)
        self.assertIn("0 new versions, 1 unchanged", self.saves(p, "backup", NAME))
        self.assertFalse([x for x in p.log if x[0] == pspdb.CMD_GETFILE])
        c.put(f"{S}/{NAME}/DATA.BIN", b"\x03" * 3000)           # the same size
        p = FakePsp(c)
        self.saves(p, "backup", "ulus*")
        self.assertEqual([x[1] for x in p.log if x[0] == pspdb.CMD_GETFILE], [f"{S}/{NAME}/DATA.BIN"])
        self.assertEqual(self.versions()[-1].read("DATA.BIN"), b"\x03" * 3000)

    def test_backup_cut_anywhere(self):
        p = FakePsp(card())
        self.saves(p, "backup", NAME)
        for n in range(p.count):
            for how in (LOST, UNANSWERED):
                for good in (True, False):
                    self.new_store()
                    p2 = FakePsp(card())
                    p2.cut = (n, how, good)
                    with contextlib.suppress(pspdb.PspError):
                        self.saves(p2, "backup", NAME)
                    for v in self.versions():
                        self.assertEqual(self.content(v), V1)
                    p2.down = False
                    self.saves(p2, "backup", NAME)
                    self.assertEqual([self.content(v) for v in self.versions()], [V1])
                    self.assertEqual([d.name for d in (self.store / NAME).glob(".part*")], [])

    def test_save_changing_while_copied(self):
        c = card()
        p = FakePsp(c)

        def write(cmd, path):
            if cmd == pspdb.CMD_GETFILE and path.endswith("PARAM.SFO"):
                c.put(f"{S}/{NAME}/DATA.BIN", b"x")
        p.before = write
        with self.assertRaisesRegex(pspdb.PspError, NAME):
            self.saves(p, "backup")
        self.assertEqual(self.versions(), [])
        self.assertEqual(len(self.versions("ARK_01234")), 1)        # the others are copied

    def test_half_a_version_on_the_pc_is_not_one(self):
        self.two_versions()
        v1, v2 = self.versions()
        (v2.folder / pspsaves.MANIFEST).unlink()
        self.assertEqual([v.stamp for v in self.versions()], [v1.stamp])

    def test_versions_stay_in_order_when_the_clock_goes_back(self):
        c = card()
        for i, when in enumerate(("2026-10-25_025000", "2026-10-25_021000", "2026-10-25_021000", "2026-10-25_030000")):
            c.put(f"{S}/{NAME}/DATA.BIN", bytes([i]))
            with mock.patch("time.strftime", return_value=when):
                self.saves(FakePsp(c), "backup", NAME)
        self.assertEqual([v.read("DATA.BIN")[0] for v in self.versions()], [0, 1, 2, 3])
        used = ["2026-10-25_025000"]
        for _ in range(12):
            with mock.patch("time.strftime", return_value=used[0]):
                used.append(pspsaves.pspfiles.new_stamp(used))
        self.assertEqual(used, sorted(set(used)))

    def test_restore(self):
        c = self.two_versions()
        c.put(f"{S}/{NAME}/DATA.BIN", b"played on")
        now = c.under(f"{S}/{NAME}")
        out = self.saves(FakePsp(c), "restore", NAME, "1")
        self.assertIn("read back and compared", out)
        self.assertEqual(c.under(f"{S}/{NAME}"), V1)
        self.assertEqual(self.content(self.versions()[2]), now)
        self.assertEqual(sorted(c.names(S)), ["ARK_01234", NAME])
        self.assertIn("nothing to do", self.saves(FakePsp(c), "restore", NAME.lower(), "1"))

    def test_restore_of_a_deleted_save(self):
        c = self.two_versions()
        for k in [k for k in c.items if NAME in k]:
            del c.items[k]
        self.saves(FakePsp(c), "restore", NAME, "last")
        self.assertEqual(c.under(f"{S}/{NAME}"), V2)

    def test_restore_cut_anywhere(self):
        """whatever happens: the save on the PSP is one of the two, whole, once repaired, and the
        old one is on the PC"""
        c = self.two_versions()
        p = FakePsp(c)
        self.saves(p, "restore", NAME, "1")
        total = p.count
        ends = set()
        for n in range(total):
            for how in (LOST, HALF, UNANSWERED):
                for good in (True, False):
                    with self.subTest(n=n, how=how, good=good):
                        self.new_store()
                        c = self.two_versions()
                        c.put(f"{S}/{NAME}/DATA.BIN", b"played on")
                        now = c.under(f"{S}/{NAME}")
                        p = FakePsp(c)
                        p.cut = (n, how, good)
                        ok = True
                        try:
                            self.saves(p, "restore", NAME, "1")
                        except pspdb.PspError:
                            ok = False
                        whole = [c.under(f"{S}/{x}{NAME}") for x in ("", pspsaves.OLD)]
                        self.assertTrue(whole[0] in (now, V1) or not whole[0] and whole[1] == now)
                        if ok:
                            self.assertEqual(whole[0], V1)
                        p.down, p.cut = False, None
                        self.saves(p, "repair")
                        end = c.under(f"{S}/{NAME}")
                        self.assertIn(end, (now, V1))
                        ends.add(end == V1)
                        self.assertEqual(sorted(c.names(S)), ["ARK_01234", NAME])
                        for v in self.versions():           # never half a save as a version
                            self.assertIn(self.content(v), (V1, V2, now))
                        if end == V1:
                            self.assertIn(now, [self.content(v) for v in self.versions()])
        self.assertEqual(ends, {True, False})

    def test_repair_after_a_power_loss_between_the_renames(self):
        c = self.two_versions()
        old, new = (f"{S}/{x}{NAME}" for x in (pspsaves.OLD, pspsaves.NEW))
        c.rename(f"{S}/{NAME}", old, False)
        c.put(f"{new}/PARAM.SFO", V1["PARAM.SFO"])
        again = Card(dict(c.under("ms0:")))
        again.items = dict(c.items)
        self.assertIn("is back", self.saves(FakePsp(c), "repair"))
        self.assertEqual((c.under(f"{S}/{NAME}"), sorted(c.names(S))), (V2, ["ARK_01234", NAME]))
        # and the game was started in between, and made a new save
        again.put(f"{S}/{NAME}/DATA.BIN", b"fresh")
        out = self.saves(FakePsp(again), "repair")
        self.assertIn(f"version {self.versions()[-1].stamp}", out)
        self.assertIn("made after that", out)
        self.assertEqual(self.content(self.versions()[-1]), V2)
        self.assertEqual(again.under(f"{S}/{NAME}"), {"DATA.BIN": b"fresh"})

    def test_a_cut_restore_names_the_version(self):
        for n in range(200):
            c = self.two_versions()
            stamp = self.versions()[0].stamp
            p = FakePsp(c)
            p.cut = (n, LOST, True)
            try:
                self.saves(p, "restore", NAME, "1")
            except pspdb.PspError as e:
                if "restore " in str(e):
                    self.assertIn(f"restore {NAME} {stamp}`", str(e))
                    return
        self.fail("never cut in the middle")

    def test_restore_refuses(self):
        c = self.two_versions()
        before = dict(c.items)
        with self.assertRaisesRegex(pspdb.PspError, "XMB only"):
            self.saves(FakePsp(c, mode="game"), "restore", NAME, "1")
        with self.assertRaisesRegex(pspdb.PspError, "too old"):
            self.saves(FakePsp(c, old=True), "restore", NAME, "1")
        with self.assertRaisesRegex(pspdb.PspError, "no number 9"):
            self.saves(FakePsp(c), "restore", NAME, "9")
        with self.assertRaisesRegex(pspdb.PspError, "not a save's name"):
            self.saves(FakePsp(c), "restore", "../x", "1")
        v1 = self.versions()[0]
        v1.path("DATA.BIN").write_bytes(b"\x01" * 2999)
        with self.assertRaisesRegex(pspdb.PspError, "damaged"):
            self.saves(FakePsp(c), "restore", NAME, "1")
        self.assertEqual(c.items, before)

    def test_ark_folder_needs_the_word(self):
        c = card()
        self.saves(FakePsp(c), "backup", "ARK_01234")
        c.put(f"{S}/ARK_01234/SETTINGS.TXT", b"other")
        for name in ("ARK_01234", "ark_01234"):
            with self.assertRaisesRegex(pspdb.PspError, "custom firmware"):
                self.saves(FakePsp(c), "restore", name, "1")
        self.assertEqual(c.get(f"{S}/ARK_01234/SETTINGS.TXT"), b"other")
        self.saves(FakePsp(c), "restore", "ARK_01234", "1", "ark")
        self.assertEqual(c.get(f"{S}/ARK_01234/SETTINGS.TXT"), b"ark")

    def test_diff_and_history(self):
        c = self.two_versions()
        out = self.saves(FakePsp(c), "diff", NAME, "1", "2")
        self.assertIn("changed  DATA.BIN (3000 bytes, 1 differ)", out)
        self.assertIn("new      NEW.BIN", out)
        self.assertIn("Level 2", out)
        self.assertIn("5 files the same", self.saves(FakePsp(c), "diff", NAME))
        c.delete(f"{S}/{NAME}/ICON0.PNG")
        self.assertIn("gone     ICON0.PNG", self.saves(FakePsp(c), "diff", NAME))
        self.assertIn("2 versions", self.saves(FakePsp(c), "history"))
        self.assertIn("Level 1", self.saves(FakePsp(c), "history", NAME))


if __name__ == "__main__":
    unittest.main()
