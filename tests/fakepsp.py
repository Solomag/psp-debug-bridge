"""A PSP for the tests: a Memory Stick in memory behind pspdb's real Psp class, over a link that can
be lost at any request, before it arrives, in the middle of a write, or with the reply under way."""
import hashlib
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "pc"))
import pspdb  # noqa: E402

NOT_FOUND, EXISTS, NOT_EMPTY = (x - (1 << 32) for x in (0x80010002, 0x80010011, 0x8001005A))
LOST, HALF, UNANSWERED = "lost", "half", "unanswered"


class Card:
    """names keep their case and are found without it (FAT); a value of None is a folder"""

    def __init__(self, files=None):
        self.items: dict[str, bytes | None] = {"ms0:": None}
        for path, data in (files or {}).items():
            self.put(path, data)

    def key(self, path):
        path = path.rstrip("/")
        return next((k for k in self.items if k.lower() == path.lower()), None)

    def put(self, path, data):
        parts = path.split("/")
        for i in range(1, len(parts)):
            if self.key("/".join(parts[:i])) is None:
                self.items["/".join(parts[:i])] = None
        self.items[self.key(path) or path] = data

    def get(self, path):
        k = self.key(path)
        return self.items[k] if k else None

    def under(self, folder):
        """{relative path: data} of the files below folder"""
        f = folder.lower() + "/"
        return {k[len(f):]: v for k, v in self.items.items() if k.lower().startswith(f) and v is not None}

    def names(self, folder):
        f = folder.rstrip("/").lower() + "/"
        return [k[len(f):] for k in self.items if k.lower().startswith(f) and "/" not in k[len(f):]]

    def delete(self, path):
        k = self.key(path)
        if k is None:
            return NOT_FOUND
        if self.items[k] is None and self.names(k):
            return NOT_EMPTY
        del self.items[k]
        return 0

    def rename(self, src, dst, replace):
        k = self.key(src)
        if k is None:
            return NOT_FOUND
        assert src.rsplit("/", 1)[0].lower() == dst.rsplit("/", 1)[0].lower()
        if replace and src.lower() != dst.lower():
            self.delete(dst)
        if self.key(dst) not in (None, k):
            return EXISTS
        for old in [x for x in self.items if x == k or x.startswith(k + "/")]:
            self.items[dst + old[len(k):]] = self.items.pop(old)
        return 0


class Link:
    idle_limit = None

    def __init__(self, psp):
        self.psp, self.out, self.dead = psp, b"", False

    def send(self, data):
        if self.dead:
            raise OSError("link lost")
        self.out = self.psp.answer(self, data)

    def recv(self, n):
        if len(self.out) < n:
            raise OSError("link lost")
        got, self.out = self.out[:n], self.out[n:]
        return got

    def close(self):
        self.dead = True


class FakePsp(pspdb.Psp):
    """cut = (request number from 0, LOST | HALF | UNANSWERED, for good?)"""

    def __init__(self, card, old=False, mode="xmb"):
        super().__init__("test")
        self.card, self.old, self.mode = card, old, mode
        self.count, self.cut, self.down = 0, None, False
        self.log = []
        self.busy = None                # called with (cmd, path): True = refuse it as busy
        self.list_fails = None          # an error code: the card stops answering in the middle of a folder
        self.drive = "ms0:"             # what root() says without a request; None: ask INFO (self.info_more)
        self.info_more = ""             # more lines of the INFO answer
        self.modlog_lines = None            # the MODLOG lines; None: a plugin without the command
        self.before = None              # called with (cmd, path) ahead of each request

    def root(self):
        return self.drive or super().root()

    def connect(self):
        if self.down:
            raise pspdb.PspError("no PSP")
        self.link = Link(self)

    def answer(self, link, data):
        magic, cmd, a, b, c = struct.unpack_from("<5I", data)
        assert magic == pspdb.REQ_MAGIC
        rest = data[20:]
        how = None
        if self.cut and self.count == self.cut[0]:
            how, self.down = self.cut[1], self.cut[2]
            link.dead = True
        self.count += 1
        path = rest[:a].decode()
        self.log.append((cmd, path))
        if self.before:
            self.before(cmd, path)
        if how == LOST:
            raise OSError("link lost")
        if how == HALF and cmd == pspdb.CMD_PUTFILE:
            self.card.put(path, rest[a:a + b // 2])
            raise OSError("link lost")
        if self.busy and self.busy(cmd, path):
            return struct.pack("<IiI", pspdb.RESP_MAGIC, pspdb.ERR_BUSY, 0)
        st, out, chunked = self.run_cmd(cmd, a, b, c, rest, path)
        if how:
            return b""
        if chunked and cmd == pspdb.CMD_LIST and self.list_fails:
            assert b == pspdb.LIST_ERRORS
            return (struct.pack("<IiI", pspdb.RESP_MAGIC, st, pspdb.CHUNKED) + struct.pack("<I", len(out) // 2)
                    + out[:len(out) // 2] + struct.pack("<Ii", pspdb.CHUNK_ERROR, self.list_fails))
        if chunked:
            body = (struct.pack("<I", len(out)) + out if out else b"") + struct.pack("<I", 0)
            return struct.pack("<IiI", pspdb.RESP_MAGIC, st, pspdb.CHUNKED) + body
        return struct.pack("<IiI", pspdb.RESP_MAGIC, st, len(out)) + out

    def run_cmd(self, cmd, a, b, c, rest, path):
        card = self.card
        assert "flash" not in path
        if cmd == pspdb.CMD_PING:
            return 0, f"PSP Debug Bridge {pspdb.PC_VERSION}".encode(), False
        if cmd == pspdb.CMD_MODLOG and self.modlog_lines is not None:
            return 0, self.modlog_lines.encode(), True
        if cmd == pspdb.CMD_INFO:
            return 0, f"mode={self.mode}\n{self.info_more}".encode(), False
        if cmd == pspdb.CMD_LIST:
            k = card.key(path)
            if k is None or card.items[k] is not None:
                return NOT_FOUND, b"", False
            rows = [(card.items[f"{k}/{n}"], n) for n in card.names(k)]
            return 0, "".join(f"{'D' if d is None else 'F'} {len(d or b'')} {n}\n" for d, n in rows).encode(), True
        if cmd == pspdb.CMD_GETFILE:
            d = card.get(path)
            return (NOT_FOUND, b"", False) if d is None else (len(d), d, True)
        if cmd == pspdb.CMD_PUTFILE:
            if card.key(path.rsplit("/", 1)[0]) is None:
                return NOT_FOUND, b"", False
            card.put(path, rest[a:a + b])
            return b, b"", False
        if cmd == pspdb.CMD_DELETE:
            return card.delete(path), b"", False
        if cmd == pspdb.CMD_MKDIR:
            if card.key(path) is None:
                assert card.key(path.rsplit("/", 1)[0]) is not None
                card.items[path] = None
            return 0, b"", False
        if cmd == 20 and self.old != "very":
            d = card.get(path)
            if d is None:
                return NOT_FOUND, b"", False
            card.put(rest[a:a + b].decode(), d)
            return len(d), b"", False
        if cmd == 45 and not self.old:
            if not a and not b:
                return -2, b"", False
            return card.rename(path, rest[a:a + b].decode(), c == 1), b"", False
        if cmd == 47 and not self.old:
            new, name, old = path.split("\n")
            if card.key(new) is None:
                return NOT_FOUND, b"", False
            return card.rename(name, old, False) or card.rename(new, name, False), b"", False
        if cmd == 46 and not self.old:
            d = card.get(path)
            return (NOT_FOUND, b"", False) if d is None else (len(d), hashlib.sha1(d).digest(), False)
        if cmd == pspdb.CMD_BRIGHT and not self.old:
            if b == pspdb.BRIGHT_RAW:
                return max(0, min(100, a)), b"", False          # raw 0..100
            return ([24, 40, 72, 100][a] if 0 <= a <= 3 else -1), b"", False   # level -> value
        if cmd == pspdb.CMD_PANEL and not self.old:
            return (1 if a else 0), b"", False
        return -1, b"", False


def sfo(**values):
    keys = data = index = b""
    for k, v in sorted(values.items()):
        raw = v.encode() + b"\0"
        index += struct.pack("<HHIII", len(keys), 0x0204, len(raw), len(raw), len(data))
        keys += k.encode() + b"\0"
        data += raw
    start = 20 + len(index)
    return struct.pack("<4s4I", b"\0PSF", 0x101, start, start + len(keys), len(values)) + index + keys + data
