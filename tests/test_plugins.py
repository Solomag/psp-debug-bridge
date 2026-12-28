"""Offline test for `pspdb plugins` (no PSP): python -I -X utf8 -m unittest discover tests"""
import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fakepsp import HALF, LOST, UNANSWERED, Card, FakePsp  # noqa: E402
import pspdb  # noqa: E402
import pspplugins as pl  # noqa: E402

PRX = b"\x7fELF" + b"\0" * 12 + b"\xa0\xff" + b"code"
TEXT = ("# my plugins, \xcf\r\n"
        "vsh, ms0:/SEPLUGINS/pspdb/pspdb.prx, on\r\n"
        "game, ms0:/SEPLUGINS/pspdb/pspdb.prx, on\r\n"
        "game, ms0:/SEPLUGINS/cheat/cheat.prx, off // cheats\r\n"
        "vsh, clock.prx, 1\r\n").encode("latin-1")
COVERED = "pspdb then puts the old list back"


def card(text=TEXT):
    return Card({pl.LIST: text, pl.FOLDER + "/pspdb/pspdb.prx": PRX, pl.FOLDER + "/clock.prx": PRX})


class ParseTest(unittest.TestCase):
    def test_lines(self):
        for line, want in {
            "vsh, a.prx, on": ("vsh", "a.prx", "on", True),
            "\ufeffgame ,ms0:/x.prx,ENABLED\r": ("game", "ms0:/x.prx", "ENABLED", True),
            "game, a.prx, off // note, on": ("game", "a.prx", "off", False),
            "game, a.prx, 1 # x": ("game", "a.prx", "1", True),
            "game, a.prx,": ("game", "a.prx", "", False),
            "vsh, a.prx, on, extra": ("vsh", "a.prx", "on", True),
        }.items():
            x = pl.parse(line)
            self.assertEqual((x.where, x.path, x.state, x.on), want)
        for line in ("", "  ", "// vsh, a.prx, on", "; x, y, on", "# x, y, on", "vsh a.prx on", "vsh, a.prx"):
            self.assertIsNone(pl.parse(line))

    def test_switch_changes_only_the_word(self):
        text = pl.decode(TEXT)
        new, now = pl.switch(text, lambda x: "cheat" in x.path, True)
        self.assertEqual(pl.encode(new), TEXT.replace(b"off // cheats", b"on // cheats"))
        self.assertEqual([x.state for x in now], ["on"])
        self.assertEqual(pl.switch(text, lambda x: "clock" in x.path, True)[0], text)       # 1 is on
        self.assertEqual(pl.switch("vsh, a.prx,", lambda x: True, True)[0], "vsh, a.prx,on")

    def test_order_is_arks(self):
        self.assertEqual(pl.order("vsh, a.prx, on\ngame, b.prx, on\nalways, c.prx, on\nxmb, d.prx, on\n"
                                  "vsh, A.PRX, on\nms0:/PSP/vsh/, e.prx, on"),
                         [f"ms0:/seplugins/{x}.prx" for x in "acd"])
        # an off line takes the plugin out and the last one moves into its place
        self.assertEqual(pl.order("vsh, a.prx, on\nvsh, b.prx, on\nvsh, c.prx, on\nvsh, a.prx, off"),
                         [f"ms0:/seplugins/{x}.prx" for x in "cb"])


class PluginsTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.prx = self.root / "clock2.prx"
        self.prx.write_bytes(PRX)
        for p in (mock.patch("time.sleep"), mock.patch("os.fsync"), mock.patch.object(pl, "HISTORY", self.root / "h")):
            p.start()
            self.addCleanup(p.stop)

    def plugins(self, p, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            pspdb.files_cmd(p, "pspplugins", [str(a) for a in args])
        return out.getvalue()

    def refused(self, p, why, *args):
        before = dict(p.card.items)
        with self.assertRaisesRegex(pspdb.PspError, why):
            self.plugins(p, *args)
        self.assertEqual(p.card.items, before)

    def test_list(self):
        out = self.plugins(FakePsp(card()))
        self.assertIn("  on  vsh       ms0:/SEPLUGINS/pspdb/pspdb.prx", out)
        self.assertIn(" off  game      ms0:/SEPLUGINS/cheat/cheat.prx", out)
        c = card()
        c.put(pl.TRYING, b"x")
        self.assertIn("is checking the last change", self.plugins(FakePsp(c)))

    def test_psp_go_storage(self):
        """a plugin that runs from ef0: (PSP Go): the list, the way back and a new plugin are all on ef0:"""
        self.addCleanup(pl.use_root, "ms0:")
        text = TEXT.replace(b"ms0:", b"ef0:")
        c = Card({"ef0:/SEPLUGINS/PLUGINS.TXT": text, "ef0:/SEPLUGINS/pspdb/pspdb.prx": PRX,
                  "ef0:/SEPLUGINS/clock.prx": PRX})
        p = FakePsp(c)
        p.drive, p.info_more = None, "root=ef0:\n"
        self.assertIn("  on  vsh       ef0:/SEPLUGINS/pspdb/pspdb.prx", self.plugins(p))
        self.plugins(p, "on", "cheat")
        self.assertEqual(c.get("ef0:/SEPLUGINS/PLUGINS.TXT"), text.replace(b"off", b"on"))
        self.assertEqual(c.get("ef0:/SEPLUGINS/PLUGINS.TXT.pspdb-armed"), text)
        self.plugins(p, "install", self.prx, "game")
        self.assertEqual(c.get("ef0:/SEPLUGINS/clock2/clock2.prx"), PRX)
        self.assertIn(b"game, ef0:/SEPLUGINS/clock2/clock2.prx, on", c.get("ef0:/SEPLUGINS/PLUGINS.TXT"))
        self.assertFalse([k for k in c.items if k.lower().startswith("ms0:/")])

    def test_on_off(self):
        c = card()
        out = self.plugins(FakePsp(c), "on", "cheat")
        self.assertEqual(c.get(pl.LIST), TEXT.replace(b"off", b"on"))
        self.assertIn("cannot stop the PSP from booting", out)
        self.assertEqual((c.get(pl.ARMED), c.get(pl.PREV)), (TEXT, TEXT))
        self.plugins(FakePsp(c), "off", "clock")
        # not booted in between: the way back is still the list that did boot, less what is off since
        self.assertEqual((c.get(pl.ARMED), c.get(pl.PREV)),
                         (TEXT.replace(b"prx, 1", b"prx, off"), TEXT.replace(b"off", b"on")))
        self.assertIn("nothing to change", self.plugins(FakePsp(c), "off", "clock"))
        self.assertIn("  2  20", self.plugins(FakePsp(c), "history"))
        self.assertFalse([n for n in c.names(pl.FOLDER) if n.endswith(".new")])

    def test_coverage(self):
        self.assertIn(COVERED, pl.advice("vsh, pspdb/pspdb.prx, on\nvsh, a.prx, off",
                                         "vsh, pspdb/pspdb.prx, on\nvsh, a.prx, on", True))
        self.assertIn("starts before pspdb", pl.advice("vsh, a.prx, off\nvsh, pspdb/pspdb.prx, on",
                                                       "vsh, a.prx, on\nvsh, pspdb/pspdb.prx, on", True))
        self.assertIn("NO automatic", pl.advice("vsh, a.prx, off", "vsh, a.prx, on", True))
        self.assertIn("older than this tool", pl.advice("", "vsh, a.prx, on", False))

    def test_pspdb_itself(self):
        p = FakePsp(card())
        self.refused(p, "switches off pspdb itself", "off", "pspdb")
        self.refused(p, "pspdb itself", "remove", "pspdb")
        self.plugins(p, "off", "pspdb", "force")
        self.assertIn(b"pspdb.prx, off", p.card.get(pl.LIST))

    def test_install(self):
        c = card()
        out = self.plugins(FakePsp(c), "install", self.prx, "vsh,game")
        path = pl.FOLDER + "/clock2/clock2.prx"
        self.assertEqual(c.get(path), PRX)
        self.assertEqual(c.get(pl.LIST), TEXT + f"vsh, {path}, on\r\ngame, {path}, on\r\n".encode())
        self.assertEqual(c.get(pl.ARMED), TEXT)
        self.assertIn(COVERED, out)
        self.assertIn("nothing to do", self.plugins(FakePsp(c), "install", self.prx, "vsh"))

    def test_install_update(self):
        """a changed .prx: the old one is kept on the PC, and the way back has the plugin off"""
        c = card()
        self.plugins(FakePsp(c), "install", self.prx, "vsh")
        c.delete(pl.ARMED)                                      # booted fine
        listed = c.get(pl.LIST)
        self.prx.write_bytes(PRX + b"2")
        out = self.plugins(FakePsp(c), "install", self.prx, "vsh")
        self.assertIn(COVERED, out)
        self.assertEqual(c.get(pl.LIST), listed)
        self.assertEqual(c.get(pl.ARMED), listed.replace(b"clock2.prx, on", b"clock2.prx, off"))
        self.assertEqual([f.read_bytes() for f in (self.root / "h" / "files").iterdir()], [PRX])

        # the way back by hand switches it off as well
        self.plugins(FakePsp(c), "rollback")
        self.assertEqual(c.get(pl.LIST), listed.replace(b"clock2.prx, on", b"clock2.prx, off"))

    def test_install_of_a_file_the_list_still_knows(self):
        """its line is on in the list to go back to, but that was another file"""
        path = pl.FOLDER + "/clock2/clock2.prx"
        c = card(TEXT + f"vsh, {path}, on\r\n".encode())
        self.plugins(FakePsp(c), "install", self.prx, "vsh")
        self.assertIn(b"clock2.prx, off", c.get(pl.ARMED))
        c = card(TEXT + f"vsh, {path}, on\r\n".encode())
        c.put(path, b"old")
        self.plugins(FakePsp(c), "remove", "clock2", "files")
        self.plugins(FakePsp(c), "install", self.prx, "vsh")
        self.assertIn(b"clock2.prx, off", c.get(pl.ARMED))

    def test_new_build_put_between_off_and_on(self):
        c = card()
        self.plugins(FakePsp(c), "off", "clock")
        self.assertEqual(c.get(pl.ARMED), TEXT)
        self.plugins(FakePsp(c), "on", "clock")
        self.assertEqual(c.get(pl.ARMED), TEXT.replace(b"prx, 1", b"prx, off"))
        self.assertEqual(c.get(pl.LIST), TEXT.replace(b"prx, 1", b"prx, on"))

        # the same with rollback in place of on
        c = card()
        self.plugins(FakePsp(c), "off", "clock")
        self.plugins(FakePsp(c), "rollback")
        self.assertEqual((c.get(pl.LIST), c.get(pl.ARMED)), (TEXT, TEXT.replace(b"prx, 1", b"prx, off")))

    def test_new_build_of_a_plugin_that_is_off_when_another_changes(self):
        for first in ("off", "remove"):
            c = card()
            self.plugins(FakePsp(c), first, "clock")
            self.plugins(FakePsp(c), "install", self.prx, "vsh")
            self.assertEqual(c.get(pl.ARMED), TEXT.replace(b"prx, 1", b"prx, off"))

    def test_install_folder_with_only_a_helper_changed(self):
        d = self.root / "tool"
        (d / "lib").mkdir(parents=True)
        (d / "tool.prx").write_bytes(PRX)
        (d / "lib" / "core.bin").write_bytes(b"1")
        c = card()
        self.plugins(FakePsp(c), "install", d, "vsh")
        c.delete(pl.ARMED)                                      # that boot was good
        c.delete(pl.FOLDER + "/tool/lib/core.bin")
        self.plugins(FakePsp(c), "install", d, "vsh")
        self.assertIn(b"tool.prx, on", c.get(pl.LIST))
        self.assertIn(b"tool.prx, off", c.get(pl.ARMED))

    def test_install_elsewhere_than_the_list_says(self):
        old = self.root / "clock.prx"
        old.write_bytes(PRX)
        self.refused(FakePsp(card()), "two copies", "install", old, "vsh")

    def test_rollback_of_a_hung_xmb_cut_anywhere(self):
        """the good list stays the one to go back to, at every step"""
        bad = TEXT + b"vsh, bad.prx, on\r\n"

        def hung():
            c = card(bad)
            c.put(pl.TRYING, TEXT)
            c.put(pl.PREV, TEXT)
            return c
        p = FakePsp(hung())
        self.plugins(p, "rollback")
        for n in range(p.count):
            for how in (LOST, HALF, UNANSWERED):
                for good in (True, False):
                    c = hung()
                    q = FakePsp(c)
                    q.cut = (n, how, good)
                    with contextlib.suppress(pspdb.PspError):
                        self.plugins(q, "rollback")
                    self.assertIn(c.get(pl.LIST), (TEXT, bad))
                    self.assertEqual(c.get(pl.ARMED) or c.get(pl.TRYING), TEXT)
                    q.down, q.cut = False, None
                    self.plugins(q, "rollback")
                    if c.get(pl.LIST) == bad:           # it was done, and this one took it back
                        self.assertEqual(c.get(pl.PREV), TEXT)
                    self.assertEqual(c.get(pl.ARMED) or c.get(pl.TRYING), TEXT)

    def test_install_does_not_take_busy_for_absent(self):
        d = self.root / "tool"
        d.mkdir()
        (d / "tool.prx").write_bytes(PRX)
        (d / "tool.ini").write_bytes(b"default")
        c = card()
        c.put(pl.FOLDER + "/tool/tool.ini", b"mine")
        p = FakePsp(c)
        p.busy = lambda cmd, path: cmd == pspdb.CMD_LIST and path.endswith("/tool/")
        self.refused(p, "busy", "install", d, "vsh")

    def test_install_folder_keeps_settings(self):
        d = self.root / "tool"
        (d / "sub").mkdir(parents=True)
        (d / "tool.prx").write_bytes(PRX)
        (d / "tool.ini").write_bytes(b"default")
        (d / "sub" / "x.txt").write_bytes(b"x")
        c = card()
        c.put(pl.FOLDER + "/tool/tool.ini", b"mine")
        self.assertIn("kept as it is", self.plugins(FakePsp(c), "install", d, "ULUS10000"))
        self.assertEqual(c.under(pl.FOLDER + "/tool"), {"tool.prx": PRX, "tool.ini": b"mine", "sub/x.txt": b"x"})

    def test_install_refuses(self):
        p = FakePsp(card())
        bad = self.root / "bad.prx"
        bad.write_bytes(b"hello")
        self.refused(p, "not a PSP plugin", "install", bad, "vsh")
        self.refused(p, "unknown place", "install", self.prx, "everywhere")
        self.refused(p, "no file", "install", self.root / "none.prx", "vsh")
        comma = self.root / "a,b.prx"
        comma.write_bytes(PRX)
        self.refused(p, "cannot use this path", "install", comma, "vsh")
        ours = self.root / "pspdb.prx"
        ours.write_bytes(PRX)
        self.refused(p, "setup program", "install", ours, "vsh")
        self.refused(p, "no ms0:/x.prx", "install", "ms0:/x.prx", "vsh")

    def test_remove(self):
        c = card()
        self.plugins(FakePsp(c), "remove", "clock", "files")
        self.assertEqual(c.get(pl.LIST), TEXT.replace(b"vsh, clock.prx, 1\r\n", b""))
        self.assertIsNone(c.get(pl.FOLDER + "/clock.prx"))
        self.refused(FakePsp(c), "several plugins", "remove", ".prx")
        self.refused(FakePsp(c), "no line", "remove", "clock")

    def test_rollback_names_a_deleted_plugin(self):
        p = FakePsp(card(TEXT + b"vsh, ef0:/SEPLUGINS/x.prx, on\r\n"))       # ef0: is only on a PSP Go
        self.plugins(p, "remove", "clock.prx", "files")
        out = self.plugins(p, "rollback")
        self.assertIn("clock.prx is not on the PSP", out)
        self.assertNotIn("pspdb.prx is not on the PSP", out)

    def test_rollback_does_not_need_that_warning(self):
        text = TEXT + b"game, clock.prx/x.prx, on\r\n"           # looking for it is an error
        p = FakePsp(card(text))
        self.plugins(p, "on", "cheat")
        self.plugins(p, "rollback")
        self.assertEqual(p.card.get(pl.LIST), text)
        odd = b"vsh, ms0:/SEPLUGINS//clock.prx, on\nvsh, \xcf.prx, on\ngame,,on\n"
        self.assertEqual(pl.gone(p, pl.decode(odd)), [])

    def test_rollback(self):
        c = card()
        self.plugins(FakePsp(c), "off", "clock")
        c.delete(pl.ARMED)
        c.put(pl.TRYING, TEXT)
        self.refused(FakePsp(c), "still checking", "on", "cheat")
        self.plugins(FakePsp(c), "rollback")
        self.assertEqual(c.get(pl.LIST), TEXT)
        c.delete(pl.LIST)                                       # gone altogether
        c.put(pl.PREV, TEXT)
        self.plugins(FakePsp(c), "rollback")
        self.assertEqual((c.get(pl.LIST), c.get(pl.PREV)), (TEXT, TEXT))
        self.assertIsNone(c.get(pl.TRYING))
        self.assertIn("nothing to do", self.plugins(FakePsp(c), "rollback", "1"))
        c.put(pl.PREV, b"vsh, clock.prx, on\n")
        self.refused(FakePsp(c), "does not start pspdb", "rollback")

    def test_held_because_the_old_list_was_not_put_back(self):
        """the XMB works only because the plugins are held: `confirm` must not look like the way on"""
        c = card(TEXT + b"vsh, hangs.prx, on\r\n")
        c.put(pl.TRYING, TEXT)
        c.put(pl.PREV, TEXT)
        self.assertIn("`pspdb plugins rollback`, not `confirm`", self.plugins(FakePsp(c)))
        with self.assertRaises(pspdb.PspError) as e:
            self.plugins(FakePsp(c), "off", "clock")
        self.assertIn("`pspdb plugins rollback`, not `confirm`", str(e.exception))
        self.assertIn("rollback` before you restart", self.plugins(FakePsp(c), "confirm"))
        self.plugins(FakePsp(c), "rollback")
        self.assertEqual(c.get(pl.LIST), TEXT)

    def test_confirm(self):
        c = card()
        self.plugins(FakePsp(c), "off", "clock")
        self.plugins(FakePsp(c), "confirm")
        self.assertIsNone(c.get(pl.ARMED))
        self.assertIn("nothing to confirm", self.plugins(FakePsp(c), "confirm"))

    def test_old_plugin(self):
        c = card()
        out = self.plugins(FakePsp(c, old=True), "off", "clock")
        self.assertEqual(c.get(pl.LIST), TEXT.replace(b"prx, 1", b"prx, off"))
        self.assertIsNone(c.get(pl.ARMED))
        self.assertIn("cannot stop", out)
        self.assertIn("NO automatic way back", self.plugins(FakePsp(c, old=True), "on", "clock"))

        c = card()                                              # without COPY
        self.plugins(FakePsp(c, old="very"), "off", "clock")
        self.assertEqual(c.get(pl.LIST), TEXT.replace(b"prx, 1", b"prx, off"))

    def test_old_plugin_cut_anywhere(self):
        new = TEXT.replace(b"off", b"on")
        p = FakePsp(card(), old=True)
        self.plugins(p, "on", "cheat")
        for n in range(p.count):
            for how in (LOST, HALF, UNANSWERED):
                for good in (True, False):
                    c = card()
                    q = FakePsp(c, old=True)
                    q.cut = (n, how, good)
                    with contextlib.suppress(pspdb.PspError):
                        self.plugins(q, "on", "cheat")
                    self.assertIn(c.get(pl.LIST), (TEXT, new))

    def test_waits_for_the_check(self):
        c = card()
        c.put(pl.TRYING, TEXT)
        with mock.patch("time.sleep", side_effect=lambda s: c.delete(pl.TRYING)):
            self.plugins(FakePsp(c), "on", "cheat")
        self.assertEqual(c.get(pl.LIST), TEXT.replace(b"off", b"on"))

    def test_cut_anywhere(self):
        """the list is the old or the new one, whole, and never the new one without the way back"""
        c = card()
        p = FakePsp(c)
        self.plugins(p, "install", self.prx, "vsh")
        new, ends = c.get(pl.LIST), set()
        for n in range(p.count):
            for how in (LOST, HALF, UNANSWERED):
                for good in (True, False):
                    with self.subTest(n=n, how=how, good=good):
                        c = card()
                        q = FakePsp(c)
                        q.cut = (n, how, good)
                        try:
                            self.plugins(q, "install", self.prx, "vsh")
                            self.assertEqual(c.get(pl.LIST), new)
                        except pspdb.PspError:
                            pass
                        now = c.get(pl.LIST)
                        self.assertIn(now, (TEXT, new))
                        if now == new:
                            self.assertEqual(c.get(pl.ARMED), TEXT)
                            self.assertEqual(c.get(pl.FOLDER + "/clock2/clock2.prx"), PRX)
                        ends.add(now == new)
                        q.down, q.cut = False, None
                        self.plugins(q, "install", self.prx, "vsh")
                        self.assertEqual((c.get(pl.LIST), c.get(pl.ARMED)), (new, TEXT))
        self.assertEqual(ends, {True, False})


if __name__ == "__main__":
    unittest.main()
