"""`pspdb plugins`: ARK's plugin list on the PSP, changed with a copy kept and a way back.

The list is read the way ARK reads it (core/systemctrl/src/plugin.c) and edited like the setup
program does it (tools/installer/pluginsedit.c): only the lines concerned change, everything else
stays byte for byte.

The way back is in the plugin (plugin/kernel/guard.c): before a change the old list is left as
PLUGINS.TXT.pspdb-armed; if the next boot does not reach a working XMB, the boot after it puts that
list back. order() tells whether pspdb would be running before the plugin that hangs.
"""
from __future__ import annotations

import re
import time
from pathlib import Path
from typing import Callable, NamedTuple

import pspfiles
from pspfiles import Error

FOLDER = "ms0:/SEPLUGINS"
LIST = FOLDER + "/PLUGINS.TXT"
PREV, ARMED, TRYING, FAILED = (LIST + s for s in (".pspdb-prev", ".pspdb-armed", ".pspdb-trying", ".pspdb-failed"))


def use_root(root: str) -> None:
    """PLUGINS.TXT and the plugins are on the drive the plugin runs from (ef0: on a PSP Go started from its storage)"""
    global FOLDER, LIST, PREV, ARMED, TRYING, FAILED
    FOLDER = root + "/SEPLUGINS"
    LIST = FOLDER + "/PLUGINS.TXT"
    PREV, ARMED, TRYING, FAILED = (LIST + s for s in (".pspdb-prev", ".pspdb-armed", ".pspdb-trying", ".pspdb-failed"))


# .pspdb-trying is there for minutes although the XMB works: guard.c could not put the old list back
HELD = ("If plugins are missing although the XMB works, the PSP could not put the old list back (Memory Stick "
        "full?) and holds them: free some space, then `pspdb plugins rollback`, not `confirm`.")
HISTORY = Path(__file__).resolve().parent.parent / "plugins-history"
OURS = "pspdb/pspdb.prx"
ON = ("on", "1", "true", "enabled")
RUNLEVELS = ("vsh", "xmb", "umd", "psp", "homebrew", "app", "game", "pops", "ps1", "psx", "launcher", "all", "always")
PATH_OK = re.compile(r"[A-Za-z0-9_.+\-()!&'\[\]/ ]+")

USAGE = """usage: pspdb plugins                          the list, and whether the last change is confirmed
       pspdb plugins on|off NAME [force]      switch the lines whose path contains NAME
       pspdb plugins install FILE.prx|FOLDER|ms0:/PATH.prx WHERE[,WHERE]
                                              copy it to ms0:/SEPLUGINS/ and add its lines, switched on
                                              (WHERE: vsh umd homebrew game pops always, or a game ID)
       pspdb plugins remove NAME [files]      take its lines out (files: delete the .prx too)
       pspdb plugins history                  the lists kept on this PC
       pspdb plugins rollback [VERSION]       the list from before the last change, or one from history
       pspdb plugins confirm                  keep the last change without waiting for a boot to prove it"""


class Line(NamedTuple):
    where: str
    path: str
    state: str
    a: int      # the state word is text[a:b] of the line
    b: int

    @property
    def on(self) -> bool:
        return self.state.lower() in ON

    @property
    def ours(self) -> bool:
        return self.path.lower().endswith(OURS)


def parse(line: str) -> Line | None:
    """one line of the list; None for a comment or anything ARK skips"""
    text = line.lstrip("\ufeff").strip()
    if not text or text.startswith(("//", ";", "#")) or line.count(",") < 2:
        return None
    c1 = line.index(",")
    c2 = line.index(",", c1 + 1)
    rest = re.match(r"\s*(.*?)\s*(?=,|//|;|#|$)", line[c2 + 1:].rstrip("\r"))
    assert rest
    return Line(line[:c1].lstrip("\ufeff").strip(), line[c1 + 1:c2].strip(), rest[1],
                c2 + 1 + rest.start(1), c2 + 1 + rest.end(1))


def lines(text: str) -> list[tuple[int, Line]]:
    return [(i, x) for i, line in enumerate(text.split("\n")) if (x := parse(line))]


def switch(text: str, chosen: Callable[[Line], bool], on: bool) -> tuple[str, list[Line]]:
    """(text with the chosen lines on or off, those lines as they are now)"""
    rows, hit = text.split("\n"), []
    for i, x in lines(text):
        if chosen(x):
            if x.on != on:
                rows[i] = rows[i][:x.a] + ("on" if on else "off") + rows[i][x.b:]
            now = parse(rows[i])
            assert now
            hit.append(now)
    return "\n".join(rows), hit


def full(path: str) -> str:
    return path if ":" in path else f"{FOLDER}/{path}"


def same_file(a: str, b: str) -> bool:
    return full(a).lower() == full(b).lower()


def for_xmb(where: str) -> bool:
    w = where.lower()
    return w in ("all", "always") or "/" not in w and ("vsh" in w or "xmb" in w)


def order(text: str) -> list[str]:
    """the plugins ARK starts for the XMB, in its order (addPlugin / removePlugin)"""
    out: list[str] = []
    for _i, x in lines(text):
        if not for_xmb(x.where):
            continue
        path = full(x.path).lower()
        if x.on:
            if path.split(":", 1)[1] not in [q.split(":", 1)[1] for q in out]:
                out.append(path)
        elif path in out:
            i = out.index(path)
            last = out.pop()
            if i < len(out):
                out[i] = last
    return out


def advice(old: str, new: str, guard: bool, touched: str = "") -> str:
    """what happens if the PSP does not boot with the new list"""
    before, after = order(old), order(new)
    fresh = [q for q in after if q not in before or touched and same_file(q, touched)]
    if not fresh:
        return ("Nothing new loads in the XMB, so this cannot stop the PSP from booting. If a game hangs because of "
                "it, leave the game and run `pspdb plugins rollback`.")
    by_hand = ("If the PSP does not boot: hold R while powering on for ARK's recovery menu (or START to boot once "
               "without plugins) and switch the plugin off there.")
    if not guard:
        return "NO automatic way back: the plugin on the PSP is older than this tool. " + by_hand
    ours = next((i for i, q in enumerate(after) if q.endswith(OURS)), None)
    if ours is None:
        return "NO automatic way back: pspdb is not switched on for the XMB. " + by_hand
    early = [q for q in fresh if after.index(q) < ours]
    if early:
        return (f"NO automatic way back for {', '.join(early)}: it starts before pspdb. {by_hand} "
                "To have it covered, move its line below pspdb's vsh line.")
    return ("If the XMB does not come up with it, switch the PSP off and on again: pspdb then puts the old list back "
            "and the XMB comes up without the plugins below pspdb; restart once more to have them again. Should that not help: " + by_hand[len("If the PSP does not boot: "):])


# ------------------------------------------------------------------ the PSP

def decode(data: bytes) -> str:
    return data.decode("utf-8", "surrogateescape")      # old cp1251 comments go back unchanged


def encode(text: str) -> bytes:
    return text.encode("utf-8", "surrogateescape")


def stamps() -> list[str]:
    return sorted(f.stem for f in HISTORY.glob("*.txt")) if HISTORY.is_dir() else []


def keep(data: bytes) -> str:
    """a list into the history on this PC"""
    have = stamps()
    if have and (HISTORY / f"{have[-1]}.txt").read_bytes() == data:
        return have[-1]
    stamp = pspfiles.new_stamp(have)
    pspfiles.write_local(HISTORY / f"{stamp}.txt", data)
    return stamp


def apply(p, old: str, new: str, changed_file: str = "", upload: Callable[[], None] | None = None,
          back_again: bool = False) -> bool:
    """copies, the way back, then the new list. -> does the plugin watch the next boot?
    changed_file: the .prx that upload() writes; the list to go back to has it off, because
    the file it knew, if any, was another one
    back_again: a rollback; cut short, it must find its list again, so PREV is written last"""
    guard = pspfiles.supported(p)
    names = pspfiles.listing(p, FOLDER)
    has = lambda path: pspfiles.find(names, path.rsplit("/", 1)[1]) is not None
    for attempt in range(20):               # `pspdb wait` returns before the 20 s are over
        if not has(TRYING):
            break
        if attempt == 0:
            print("waiting for the PSP to finish checking the change before this one")
        time.sleep(2)
        names = pspfiles.listing(p, FOLDER)
    else:
        raise Error("the PSP is still checking the change before this one (it needs the XMB running for about "
                    "20 s after the reboot). If the XMB hangs: `pspdb plugins rollback`; if it works with all its "
                    f"plugins and this message stays: `pspdb plugins confirm`. {HELD}")
    kept = ""
    if old:                                 # else there is no list: nothing to keep or go back to
        kept = f"the old list: {HISTORY / (keep(encode(old)) + '.txt')}"
        before = switch(old, lambda x: same_file(x.path, changed_file), False)[0] if changed_file else old
        if not back_again:
            pspfiles.put_whole(p, encode(before), PREV)
    if guard and old:
        # an unproven change already: the list to go back to is still the one from before it
        base = decode(p.get_file(ARMED)) if has(ARMED) else old
        unproven = [changed_file] if changed_file else []
        if has(ARMED):
            # what was off or gone for a while since then may be another build by now
            both = set(order(old)) & set(order(new))
            unproven += [q for q in order(base) if q not in both and not q.endswith(OURS)]
        back = switch(base, lambda x: any(same_file(x.path, q) for q in unproven), False)[0]
        if not has(ARMED) or back != base:
            pspfiles.put_whole(p, encode(back), ARMED)
        if has(FAILED):
            p.delete(FAILED)
    if upload:
        upload()
    if new != old:
        try:
            pspfiles.put_whole(p, encode(new), LIST)
        except Exception as e:
            raise Error(f"{e}\nPLUGINS.TXT may not have been written: check `pspdb plugins`, or put the old one "
                        f"back with `pspdb plugins rollback`. {kept}")
        if kept and back_again:
            pspfiles.put_whole(p, encode(old), PREV)
        if kept:
            print(f"{kept} (on the PSP: {PREV.rsplit('/', 1)[1]})")
    return guard


def report(old: str, new: str, guard: bool, touched: str = "") -> None:
    print("takes effect after `pspdb reboot`")
    print(advice(old, new, guard, touched))


def show(p, text: str) -> None:
    for _i, x in lines(text):
        print(f"{x.state:>4}  {x.where:<9} {x.path}")
    names = pspfiles.listing(p, FOLDER)
    has = lambda path: pspfiles.find(names, path.rsplit("/", 1)[1]) is not None
    if has(FAILED):
        print(f"\nThe last change was taken back: the PSP did not reach a working XMB with it. "
              "If plugins are missing now, restart the PSP once.\n"
              f"That list: {FAILED}")
    if has(TRYING):
        print("\nThe PSP is checking the last change: it is kept once the XMB has run for about 20 s.\n"
              + HELD)
    elif has(ARMED):
        print("\nChanged since the last boot: the next start of the XMB checks the list.")


def match(text: str, name: str) -> list[Line]:
    found = [x for _i, x in lines(text) if name.lower() in x.path.lower()]
    if not name or not found:
        raise Error(f"no line contains {name!r}")
    return found


def switch_cmd(p, text: str, on: bool, name: str, force: bool) -> None:
    found = match(text, name)
    if not on and not force and any(x.ours for x in found):
        raise Error("that switches off pspdb itself: no remote access after a reboot "
                    "(add the word force if you mean it)")
    new, now = switch(text, lambda x: name.lower() in x.path.lower(), on)
    guard = apply(p, text, new) if new != text else False
    for x in now:
        print(f"{x.where}, {x.path}, {x.state}")
    if new == text:
        print("nothing to change")
    else:
        report(text, new, guard)


def check_prx(data: bytes, name: str) -> None:
    if data[:4] == b"~PSP" or data[:4] == b"\x7fELF" and data[16:18] == b"\xa0\xff":
        return
    raise Error(f"{name} is not a PSP plugin (.prx)"
                + (": a plain ELF, run psp-prxgen on it" if data[:4] == b"\x7fELF" else ""))


def save_prx(p, path: str) -> None:
    """a .prx that is about to be replaced or deleted, into the history on this PC"""
    data = p.get_file(path)
    copy = HISTORY / "files" / f"{pspfiles.digest(data)[:8]}-{path.rsplit('/', 1)[1]}"
    pspfiles.write_local(copy, data)
    print(f"the old {path} is kept: {copy}")


def install_cmd(p, text: str, src: str, where: str) -> None:
    levels = [w.strip() for w in where.split(",") if w.strip()]
    for w in levels:
        if w.lower() not in RUNLEVELS and not re.fullmatch(r"[A-Za-z]{4}\d{5}", w):
            raise Error(f"unknown place {w!r}: vsh umd homebrew game pops always, or a game ID such as ULUS10000")
    if not levels:
        raise Error(USAGE)
    files: dict[str, bytes] = {}
    if re.match(r"(ms|ef)0:/", src, re.I):
        target = src
        if not pspfiles.exists(p, target):
            raise Error(f"no {target} on the PSP")
    else:
        path = Path(src)
        if path.is_dir():
            top = [f for f in path.iterdir() if f.suffix.lower() == ".prx"]
            if len(top) != 1:
                raise Error(f"{src} has {len(top)} .prx files: give one .prx, or a folder with one")
            for f in sorted(path.rglob("*")):
                if f.is_file():
                    files[f"{FOLDER}/{path.resolve().name}/{f.relative_to(path).as_posix()}"] = f.read_bytes()
            target = f"{FOLDER}/{path.resolve().name}/{top[0].name}"
        elif path.is_file():
            target = f"{FOLDER}/{path.stem}/{path.name}"
            files[target] = path.read_bytes()
        else:
            raise Error(f"no file {src}")
        check_prx(files[target], src)
    for f in [target, *files]:
        if not PATH_OK.fullmatch(f.split(":", 1)[1]) or len(f) > 120:       # ARK: 128 with the end
            raise Error(f"ARK cannot use this path: {f} (plain letters and digits, 120 characters at most)")
    if not target.lower().endswith(".prx"):
        raise Error("install: only .prx files")
    base = target.rsplit("/", 1)[1].lower()
    for _i, x in lines(text):
        if full(x.path).rsplit("/", 1)[-1].lower() == base and not same_file(x.path, target):
            raise Error(f"{base} is in the list already, at {x.path}: two copies would load. "
                        f"First `pspdb plugins remove {x.path}`, then install it")
    if target.lower().endswith(OURS):
        raise Error("pspdb itself is installed by its setup program (README, Install)")

    # what of it is on the card already? Settings there stay; a .prx is brought up to date
    send, replaced = {}, []
    for f, data in files.items():
        if pspfiles.exists(p, f):
            if p.get_file(f) == data:
                continue
            if not f.lower().endswith(".prx"):
                print(f"kept as it is on the PSP: {f}")
                continue
            replaced.append(f)
        send[f] = data

    new, _ = switch(text, lambda x: same_file(x.path, target) and x.where.lower() in map(str.lower, levels), True)
    eol = "\r\n" if "\r\n" in text else "\n"
    for w in dict.fromkeys(levels):
        if not any(same_file(x.path, target) and x.where.lower() == w.lower() for _i, x in lines(new)):
            new += (eol if new and not new.endswith("\n") else "") + f"{w}, {target}, on{eol}"
    if new == text and not send:
        print(f"{target}: installed and switched on already, nothing to do")
        return

    def upload() -> None:
        for f in replaced:
            save_prx(p, f)
        for f, data in send.items():
            p.mkdir(f.rpartition("/")[0])
            pspfiles.put_whole(p, data, f)
            print(f"{f} ({len(data)} bytes)")

    guard = apply(p, text, new, target if send else "", upload)
    for _i, x in lines(new):
        if same_file(x.path, target):
            print(f"{x.where}, {x.path}, {x.state}")
    report(text, new, guard, target if send else "")


def remove_cmd(p, text: str, name: str, files: bool) -> None:
    found = match(text, name)
    paths = {full(x.path).lower(): full(x.path) for x in found}
    if len(paths) > 1:
        raise Error(f"{name!r} means several plugins, give more of the path:\n  " + "\n  ".join(paths.values()))
    path = next(iter(paths.values()))
    if found[0].ours:
        raise Error("that is pspdb itself. `pspdb plugins off pspdb force` switches it off")
    gone = {i for i, x in lines(text) if same_file(x.path, path)}
    new = "\n".join(row for i, row in enumerate(text.split("\n")) if i not in gone)
    guard = apply(p, text, new)
    print(f"{len(gone)} line(s) of {path} removed")
    if files:
        if not re.match(r"(ms|ef)0:/", path, re.I):
            raise Error(f"{path} is not on the Memory Stick or the PSP's storage: only the lines are removed")
        if pspfiles.exists(p, path):
            save_prx(p, path)
            p.delete(path)
            print(f"deleted {path} (other files in its folder stay)")
        else:
            print(f"{path} was not on the PSP")
    report(text, new, guard)


def gone(p, text: str) -> list[str]:
    """plugins switched on in the list and not on the card. Only for a warning: no answer is no problem"""
    out = []
    for f in dict.fromkeys(re.sub("/+", "/", full(x.path)) for _i, x in lines(text) if x.on and x.path):
        if not f.lower().startswith(("ms0:/", "ef0:/")) or re.search("[\udc80-\udcff]", f):      # names we cannot compare
            continue
        try:
            if not pspfiles.exists(p, f):
                out.append(f)
        except Exception:  # the PSP or the link; the list is back already
            break
    return out


def rollback_cmd(p, text: str, ref: str) -> None:
    names = pspfiles.listing(p, FOLDER)
    if ref:
        new = decode((HISTORY / f"{pspfiles.pick(stamps(), ref, 'lists')}.txt").read_bytes())
    elif pspfiles.find(names, PREV.rsplit("/", 1)[1]):
        new = decode(p.get_file(PREV))
    else:
        raise Error("no change by pspdb to take back (`pspdb plugins history`: the lists on this PC)")
    if not any(x.ours and x.on and for_xmb(x.where) for _i, x in lines(new)):
        raise Error("that list does not start pspdb in the XMB: no remote access after a reboot. Not used")
    if new == text:
        print("the PSP has that list already, nothing to do")
        return
    if pspfiles.find(names, TRYING.rsplit("/", 1)[1]):
        # the change on trial is judged by hand; the list that did boot stays the one to go back to
        pspfiles.rename(p, TRYING, ARMED, replace=True)
    guard = apply(p, text, new, back_again=True)
    for _i, x in lines(new):
        print(f"{x.state:>4}  {x.where:<9} {x.path}")
    for f in gone(p, new):
        print(f"warning: {f} is not on the PSP, so it will not load (deleted ones are kept in {HISTORY / 'files'})")
    report(text, new, guard)


def confirm_cmd(p) -> None:
    names = pspfiles.listing(p, FOLDER)
    left = [f for f in (TRYING, ARMED, FAILED) if pspfiles.find(names, f.rsplit("/", 1)[1])]
    for f in left:
        p.delete(f)
    print("ok, the list stays as it is" if left else "nothing to confirm")
    if TRYING in left:
        print("If plugins were missing in the XMB just now, this list may hang the PSP: "
              "run `pspdb plugins rollback` before you restart it.")


def run(p, args: list[str]) -> None:
    op, rest = (args[0], args[1:]) if args else ("list", [])
    if op == "history" and not rest:
        for i, s in enumerate(stamps(), 1):
            known = [x for _i, x in lines(decode((HISTORY / f"{s}.txt").read_bytes()))]
            print(f"{i:>3}  {s}  {len(known)} lines, {sum(x.on for x in known)} on")
        if not stamps():
            print(f"no lists on this PC yet ({HISTORY})")
        return
    if op == "confirm" and not rest:
        use_root(p.root())
        confirm_cmd(p)
        return
    force = op in ("on", "off") and rest[1:] == ["force"]
    if not (op == "list" and not rest or op in ("on", "off") and (len(rest) == 1 or force)
            or op == "install" and len(rest) == 2
            or op == "remove" and (len(rest) == 1 or rest[1:] == ["files"])
            or op == "rollback" and len(rest) <= 1):
        raise Error(USAGE)
    use_root(p.root())
    # rollback: also when the list is gone
    text = "" if op == "rollback" and not pspfiles.exists(p, LIST) else decode(p.get_file(LIST))
    if op == "list":
        show(p, text)
    elif op in ("on", "off"):
        switch_cmd(p, text, op == "on", rest[0], force)
    elif op == "install":
        install_cmd(p, text, *rest)
    elif op == "remove":
        remove_cmd(p, text, rest[0], len(rest) == 2)
    else:
        rollback_cmd(p, text, rest[0] if rest else "")
