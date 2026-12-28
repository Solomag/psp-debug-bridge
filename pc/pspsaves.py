"""`pspdb saves`: savedata folders copied to the PC with their history, compared and put back.

A version on the PC is STORE/SAVE/2026-12-23_194501/ with
  SAVE/              the files as they are on the PSP (still encrypted, if the game encrypts them)
  pspdb-save.json    sizes and SHA-1 of all of them
It is put together under a name starting with ".part" and renamed once complete and checked,
so an interrupted copy is never taken for a version.
"""
from __future__ import annotations

import fnmatch
import json
import os
import re
import shutil
import time
from pathlib import Path

import pspfiles
from pspfiles import Error

SAVEDATA = "ms0:/PSP/SAVEDATA"
MANIFEST = "pspdb-save.json"
STAMP = re.compile(r"\d{4}-\d\d-\d\d_\d{6}(-\d+)?")
# folders of a restore under way, next to the save (a rename cannot leave its folder); the names do
# not begin with a game ID, so no game takes them for a save of its own.
# OLD is always whole and may be the only copy on the card; NEW may be half there and can always go
NEW, OLD = "_pspdb_new_", "_pspdb_old_"

USAGE = """usage: pspdb saves                             the saves on the PSP
       pspdb saves backup [NAME ...]           copy them to the PC (all, or these; * allowed)
       pspdb saves history [NAME]              the versions on the PC
       pspdb saves diff NAME [A [B]]           compare version A (default: last) with B (default: the PSP)
       pspdb saves restore NAME VERSION [ark]  put a version back (the save as it is now is copied first)
       pspdb saves repair                      after an interrupted restore: bring the old save back
VERSION: a number from history, `last`, or its date"""


def savedata(p) -> str:
    """the saves are on the drive the plugin runs from: ef0: on a PSP Go started from its storage"""
    return p.at(SAVEDATA)


def store_folder() -> Path:
    return Path(os.environ.get("PSPDB_SAVES") or Path(__file__).resolve().parent.parent / "saves")


class Version:
    def __init__(self, folder: Path):
        self.folder, self.stamp = folder, folder.name
        m = json.loads((folder / MANIFEST).read_text(encoding="utf-8"))
        self.save: str = m["save"]
        self.files: dict[str, list] = {str(k): [int(v[0]), str(v[1])] for k, v in m["files"].items()}
        self.dirs: list[str] = [str(d) for d in m["dirs"]]
        self.title, self.why = str(m.get("title", "")), str(m.get("why", ""))
        for rel in [self.save, *self.files, *self.dirs]:
            if not all(pspfiles.safe_name(x) for x in rel.split("/")):
                raise ValueError(f"bad file name {rel!r}")

    def path(self, rel: str) -> Path:
        return self.folder / self.save / rel

    def read(self, rel: str) -> bytes:
        try:
            data = self.path(rel).read_bytes()
        except OSError as e:
            raise Error(f"the copy {self.stamp} of {self.save} is damaged: {e}")
        if [len(data), pspfiles.digest(data)] != self.files[rel]:
            raise Error(f"the copy {self.stamp} of {self.save} is damaged: {rel} is not what was copied")
        return data

    def whole(self) -> bool:
        try:
            for rel in self.files:
                self.read(rel)
            return True
        except Error:
            return False


def home_of(store: Path, save: str) -> Path:
    """the save's folder on the PC. The PSP takes a name in any case; so must a file
    system that tells the cases apart"""
    home = store / save
    if not home.is_dir():
        try:
            same = [d for d in store.iterdir() if d.name.lower() == save.lower() and d.is_dir()]
        except OSError:
            same = []
        if same:
            return sorted(same)[0]
    return home


def versions(store: Path, save: str) -> list[Version]:
    """oldest first"""
    out = []
    try:
        folders = sorted(d for d in home_of(store, save).iterdir() if STAMP.fullmatch(d.name))
    except OSError:
        return []
    for d in folders:
        try:
            out.append(Version(d))
        except (OSError, ValueError, KeyError, TypeError, IndexError, AttributeError) as e:
            print(f"note: {d} is not a readable version, left out ({e})")
    return out


def pick(vs: list[Version], ref: str) -> Version:
    stamp = pspfiles.pick([v.stamp for v in vs], ref, "versions")
    return next(v for v in vs if v.stamp == stamp)


def tree(p, folder: str, rel: str = "") -> tuple[list[str], list[str]]:
    """(files, folders) below folder"""
    files, dirs = [], []
    for name, (is_dir, _size) in sorted(pspfiles.listing(p, f"{folder}/{rel}".rstrip("/")).items()):
        if not pspfiles.safe_name(name):
            raise Error(f"{folder}/{rel}: cannot keep a file named {name!r} on the PC")
        if is_dir:
            dirs.append(rel + name)
            f, d = tree(p, folder, rel + name + "/")
            files += f
            dirs += d
        else:
            files.append(rel + name)
    return files, dirs


def snapshot(p, folder: str) -> tuple[dict[str, list], list[str]]:
    """({file: [size, SHA-1]}, folders) of a save as it is on the PSP now"""
    files, dirs = tree(p, folder)
    return {rel: list(pspfiles.sha1(p, f"{folder}/{rel}")) for rel in files}, dirs


def finish(part: Path, final: Path) -> None:
    for attempt in range(5):
        try:
            os.rename(part, final)
            return
        except PermissionError:         # Windows: a virus scanner still has a file open
            if attempt == 4:
                raise
            time.sleep(0.5)


def backup(p, store: Path, save: str, why: str = "", folder: str = "") -> tuple[Version, bool, int]:
    """(the version that holds the save as it is now, made just now?, bytes copied from the PSP)
    folder: where it is, when not under its own name"""
    remote = f"{savedata(p)}/{folder or save}"
    files, dirs = snapshot(p, remote)
    have = versions(store, save)
    if have and have[-1].files == files and have[-1].dirs == dirs and have[-1].whole():
        return have[-1], False, 0
    home = home_of(store, save)
    home.mkdir(parents=True, exist_ok=True)
    for old in home.glob(".part*"):
        shutil.rmtree(old, ignore_errors=True)
    stamp = pspfiles.new_stamp([d.name for d in home.iterdir() if STAMP.fullmatch(d.name)])
    part = home / f".part-{stamp}"
    known = {v.files[rel][1]: (v, rel) for v in have for rel in v.files}
    copied, sfo = 0, b""
    try:
        (part / save).mkdir(parents=True)
        for d in dirs:
            (part / save / d).mkdir()
        for rel, (size, sha) in files.items():
            data = None
            if sha in known:
                try:
                    data = known[sha][0].read(known[sha][1])
                except Error:
                    pass                # damaged on the PC: take it from the PSP
            if data is None:
                data = p.get_file(f"{remote}/{rel}")
                copied += len(data)
            if [len(data), pspfiles.digest(data)] != [size, sha]:
                raise Error(f"{save}: {rel} changed while it was being copied (is the game saving?); try again")
            pspfiles.write_local(part / save / rel, data)
            if rel.upper() == "PARAM.SFO":
                sfo = data
        if snapshot(p, remote) != (files, dirs):
            raise Error(f"{save} changed while it was being copied (is the game saving?); try again")
        manifest = {"format": 1, "save": save, "title": title(sfo), "why": why, "files": files, "dirs": dirs}
        pspfiles.write_local(part / MANIFEST, json.dumps(manifest, ensure_ascii=False, indent=1).encode("utf-8"))
        finish(part, home / stamp)
    except BaseException:
        shutil.rmtree(part, ignore_errors=True)
        raise
    return Version(home / stamp), True, copied


def title(sfo: bytes) -> str:
    """game: name of the save, details"""
    s = pspfiles.parse_sfo(sfo)
    parts = [s.get("TITLE", ""), s.get("SAVEDATA_TITLE", ""), s.get("SAVEDATA_DETAIL", "")]
    return " | ".join(" ".join(x.split()) for x in parts if x.strip())


def is_ark(save: str) -> bool:
    return save.upper().startswith("ARK_")


def delete_ours(p, folder: str) -> None:
    """a folder of a restore, with everything in it"""
    assert folder.startswith((NEW, OLD))
    remote = f"{savedata(p)}/{folder}"
    files, dirs = tree(p, remote)
    for rel in [*files, *reversed(dirs)]:
        p.delete(f"{remote}/{rel}")
    p.delete(remote)


def drop_old(p, save: str) -> None:
    """the save from before a restore: first it gets the name of what can go, so that a deletion cut
    short does not leave half a save under the name of a whole one"""
    if pspfiles.find(pspfiles.listing(p, savedata(p)), NEW + save):
        delete_ours(p, NEW + save)
    pspfiles.rename(p, f"{savedata(p)}/{OLD}{save}", f"{savedata(p)}/{NEW}{save}")
    delete_ours(p, NEW + save)


def in_xmb(p) -> None:
    pspfiles.need_support(p)
    if p.info().get("mode") != "xmb":
        raise Error("this works in the XMB only: a running game may hold the save or write over it "
                    "(`pspdb exit`, then `pspdb wait`)")


def repair(p, store: Path) -> int:
    """leftovers of interrupted restores: the old save gets its name back, or goes if the new one has it"""
    names = pspfiles.listing(p, savedata(p))
    done = 0
    for name in names:
        save = name[len(OLD):]
        if name.startswith(OLD) and pspfiles.safe_name(save):
            if pspfiles.find(names, save):
                v = backup(p, store, save, "left by an interrupted restore", folder=name)[0]    # normally has it
                other = pspfiles.find(names, NEW + save)        # then the restored one never got its name
                drop_old(p, save)
                print(f"{save}: an earlier restore was cut short; cleaned up. The save from before it is version "
                      f"{v.stamp} on this PC" + (", and the one on the PSP was made after that" if other else ""))
            else:
                pspfiles.rename(p, f"{savedata(p)}/{name}", f"{savedata(p)}/{save}")
                print(f"{save}: an earlier restore was cut short; the save from before it is back")
            done += 1
    for name in pspfiles.listing(p, savedata(p)):
        if name.startswith(NEW):
            delete_ours(p, name)
            print(f"{name[len(NEW):]}: an unfinished restore removed")
            done += 1
    return done


def restore(p, store: Path, save: str, ref: str, ark: bool) -> None:
    v = pick(versions(store, save), ref)
    save = v.save
    if is_ark(v.save) and not ark:
        raise Error(f"{v.save} is ARK's own folder (the custom firmware and its settings), not a game save. "
                    "Add the word ark if you mean it")
    data = {rel: v.read(rel) for rel in v.files}        # all of it, checked, before anything is touched
    in_xmb(p)
    repair(p, store)
    names = pspfiles.listing(p, savedata(p))
    now = pspfiles.find(names, save)
    kept = None
    if now:
        kept, made, _ = backup(p, store, save, f"before restoring {v.stamp}", folder=now)
        if (kept.files, sorted(kept.dirs)) == (v.files, sorted(v.dirs)):
            print(f"{save}: the PSP has exactly this version already, nothing to do")
            return
        print(f"{save}: the save as it is now is version {kept.stamp}" + (" (just copied)" if made else ""))
    target, new, old = f"{savedata(p)}/{now or save}", f"{savedata(p)}/{NEW}{save}", f"{savedata(p)}/{OLD}{save}"
    want = (v.files, sorted(v.dirs))
    # not `last`: that is the save from before by now
    again = f"`pspdb saves restore {save} {v.stamp}{' ark' if is_ark(save) else ''}`"
    try:
        p.mkdir(new)
        for d in v.dirs:
            p.mkdir(f"{new}/{d}")
        for rel, content in data.items():
            pspfiles.encoded(f"{new}/{rel}")
            p.put_file(content, f"{new}/{rel}", verify=False)
        got, dirs = snapshot(p, new)
        if (got, sorted(dirs)) != want:
            raise Error(f"{save}: what arrived on the PSP is not the version sent; the save was not touched")
        if kept and snapshot(p, target) != (kept.files, kept.dirs):
            raise Error(f"{save} changed meanwhile; not touched")
    except Exception as e:
        try:
            delete_ours(p, NEW + save)
        except Exception:
            print("note: an unfinished copy is left on the PSP; `pspdb saves repair` removes it")
        raise Error(f"{e}\nthe save on the PSP is as it was; to try again: {again}")
    try:
        if now:
            pspfiles.swap(p, new, target, old)
        else:
            pspfiles.rename(p, new, target)
        got, dirs = snapshot(p, target)
        if (got, sorted(dirs)) != want:
            raise Error(f"{save}: reads back differently after the restore")
    except Exception as e:
        raise Error(f"{e}\nthe restore of {save} was cut short: run `pspdb saves repair`, then {again}."
                    + (f" The save from before it is version {kept.stamp} on this PC" if kept else ""))
    if now:
        try:
            drop_old(p, save)
        except Exception:
            print("note: the previous save is left on the PSP under another name; `pspdb saves repair` removes it")
    print(f"{save}: version {v.stamp} is on the PSP, read back and compared")


def show_list(p, store: Path) -> None:
    names = pspfiles.listing(p, savedata(p))
    rows = []
    for name in sorted((n for n, (is_dir, _) in names.items() if is_dir), key=str.lower):
        if name.startswith((NEW, OLD)):
            continue
        inside = pspfiles.listing(p, f"{savedata(p)}/{name}")
        sfo = pspfiles.find(inside, "PARAM.SFO")
        text = title(p.get_file(f"{savedata(p)}/{name}/{sfo}")) if sfo else ""
        if is_ark(name):
            text = text or "ARK custom firmware: its files and settings"
        size = sum(s for _d, s in inside.values())
        vs = versions(store, name) if pspfiles.safe_name(name) else []
        rows.append((name, size, f"{len(vs)} on the PC, last {pspfiles.stamp_text(vs[-1].stamp)}" if vs
                     else "not on the PC", text))
    for name, size, copies, text in rows:
        print(f"{name:<24} {size / 1024:>7.0f} KB  {copies}\n    {text or '(no title)'}")
    print(f"{len(rows)} saves, {sum(r[1] for r in rows) / 1048576:.1f} MB")
    if any(n.startswith((NEW, OLD)) for n in names):
        print("an earlier restore was cut short: run `pspdb saves repair`")


def backup_cmd(p, store: Path, wanted: list[str]) -> None:
    pspfiles.need_support(p)
    names = [n for n, (is_dir, _) in pspfiles.listing(p, savedata(p)).items() if is_dir]
    if any(n.startswith(OLD) for n in names):
        print("note: an earlier restore was cut short, a save may be missing: run `pspdb saves repair`")
    names = sorted(n for n in names if not n.startswith((NEW, OLD)))
    if wanted:
        for w in wanted:
            if not any(fnmatch.fnmatch(n.lower(), w.lower()) for n in names):
                raise Error(f"no save {w} on the PSP")
        names = [n for n in names if any(fnmatch.fnmatch(n.lower(), w.lower()) for w in wanted)]
    made = total = 0
    failed = []
    t = time.monotonic()
    for name in names:
        try:
            if not pspfiles.safe_name(name):
                raise Error(f"cannot keep a folder named {name!r} on the PC")
            v, fresh, copied = backup(p, store, name)
        except Exception as e:          # this save only (an unreadable file, a save being written)
            if not isinstance(e, Error):
                p.ping()                # a lost link ends the run
            failed.append(name)
            print(f"{name}: NOT copied: {e}")
            continue
        made += fresh
        total += copied
        if fresh:
            print(f"{name}: version {v.stamp} ({copied / 1024:.0f} KB copied)")
    print(f"{len(names)} saves: {made} new versions, {len(names) - made - len(failed)} unchanged"
          + f", {total / 1048576:.1f} MB copied in {time.monotonic() - t:.0f} s -> {store}")
    if failed:
        raise Error(f"not copied: {', '.join(failed)}")


def history_cmd(store: Path, args: list[str]) -> None:
    if args:
        vs = versions(store, args[0])
        if not vs:
            raise Error(f"no versions of {args[0]} on this PC ({store})")
        for i, v in enumerate(vs, 1):
            size = sum(s for s, _ in v.files.values())
            print(f"{i:>3}  {v.stamp}  {size / 1024:>7.0f} KB  {v.title}" + (f"  [{v.why}]" if v.why else ""))
        return
    saves = sorted(d.name for d in store.iterdir() if d.is_dir()) if store.is_dir() else []
    for save in saves:
        vs = versions(store, save)
        if vs:
            print(f"{save:<24} {len(vs):>3} versions, last {pspfiles.stamp_text(vs[-1].stamp)}  {vs[-1].title}")
    if not saves:
        print(f"no versions on this PC yet ({store})")


def diff_cmd(p, store: Path, save: str, refs: list[str]) -> None:
    vs = versions(store, save)
    a = pick(vs, refs[0] if refs else "last")
    if len(refs) > 1:
        b = pick(vs, refs[1])
        b_files, b_read, b_name = b.files, b.read, b.stamp
    else:
        pspfiles.need_support(p)
        now = pspfiles.find(pspfiles.listing(p, savedata(p)), save)
        if not now:
            raise Error(f"no save {save} on the PSP")
        b_files, b_name = snapshot(p, f"{savedata(p)}/{now}")[0], "the PSP now"
        b_read = lambda rel: p.get_file(f"{savedata(p)}/{now}/{rel}")
    print(f"{save}: {a.stamp} -> {b_name}")
    same = 0
    for rel in sorted({*a.files, *b_files}):
        if rel not in b_files:
            print(f"  gone     {rel} ({a.files[rel][0]} bytes)")
        elif rel not in a.files:
            print(f"  new      {rel} ({b_files[rel][0]} bytes)")
        elif a.files[rel] == b_files[rel]:
            same += 1
        else:
            x, y = a.read(rel), b_read(rel)
            size = f"{len(x)} bytes" if len(x) == len(y) else f"{len(x)} -> {len(y)} bytes"
            differ = sum(i != j for i, j in zip(x, y)) + abs(len(x) - len(y))
            print(f"  changed  {rel} ({size}, {differ} differ)")
            if rel.upper() == "PARAM.SFO" and title(x) != title(y):
                print(f"             {title(x)}\n          -> {title(y)}")
    print(f"  {same} files the same")


def run(p, args: list[str]) -> None:
    store = store_folder()
    op, rest = (args[0], args[1:]) if args else ("list", [])
    if op in ("history", "diff", "restore") and rest and not pspfiles.safe_name(rest[0]):
        raise Error(f"not a save's name: {rest[0]!r}")
    if op == "list" and not rest:
        show_list(p, store)
    elif op == "backup":
        backup_cmd(p, store, rest)
    elif op == "history" and len(rest) <= 1:
        history_cmd(store, rest)
    elif op == "diff" and 1 <= len(rest) <= 3:
        diff_cmd(p, store, rest[0], rest[1:])
    elif op == "restore" and (len(rest) == 2 or len(rest) == 3 and rest[2] == "ark"):
        restore(p, store, rest[0], rest[1], len(rest) == 3)
    elif op == "repair" and not rest:
        in_xmb(p)
        if not repair(p, store):
            print("nothing to repair")
    else:
        raise Error(USAGE)
