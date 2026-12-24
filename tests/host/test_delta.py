"""Delta shots end to end without a PSP: the plugin's own screenshot code (compiled
from test_shot.c, argv[1]) sends, pspdb's Screen puts the picture together."""
import random
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "pc"))
import pspdb  # noqa: E402

pspdb.zlib.decompress = bytes     # test_shot.c does not compress


class Plugin:
    def __init__(self, exe: str):
        self.proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.screen = [0] * (480 * 272)
        self.strips = 0
        self.tiles = 0          # tiles of the last reply

    def request(self, cmd: int, half: int, have: int, nxt: int) -> tuple[int, bytes]:
        assert cmd == pspdb.CMD_DELTA
        flags = 2 | (1 if half else 0)
        self.proc.stdin.write(struct.pack("<4I", flags, have, nxt, self.strips)
                              + struct.pack(f"<{480 * 272}H", *self.screen))
        self.proc.stdin.flush()
        ret, n = struct.unpack("<iI", self.proc.stdout.read(8))
        body = self.proc.stdout.read(n)
        tile = 128 if half else 512
        self.tiles = (n - 17 * 4) // tile
        assert n == 17 * 4 + self.tiles * tile, n
        w, h = (240, 136) if half else (480, 272)
        return ret, struct.pack("<4H", w, h, ret & 0xFF, 0) + body

    retrying = request

    def shot(self, half: int) -> bytes:
        """a plain screenshot: the raw rows"""
        self.proc.stdin.write(struct.pack("<4I", half, 0, 0, self.strips)
                              + struct.pack(f"<{480 * 272}H", *self.screen))
        self.proc.stdin.flush()
        ret, n = struct.unpack("<iI", self.proc.stdout.read(8))
        assert ret == 0, ret
        return self.proc.stdout.read(n)

    def expected(self, half: bool) -> bytes:
        step = 2 if half else 1
        px = [self.screen[y * 480 + x] for y in range(0, 272, step) for x in range(0, 480, step)]
        return pspdb.to_rgb(struct.pack(f"<{len(px)}H", *px), 480 // step, 272 // step, 0)

    def paint(self, x: int, y: int, value: int) -> None:
        self.screen[y * 480 + x] = value


def main(exe: str) -> None:
    rnd = random.Random(1)
    for half in (False, True):
        for strips in (0, 1):
            psp = Plugin(exe)
            psp.strips = strips
            psp.screen = [rnd.randrange(65536) for _ in range(480 * 272)]
            view = pspdb.Screen(psp, half)

            def check(tiles: int, what: str) -> None:
                got = view.grab()
                assert got == psp.expected(half), f"wrong picture: {what} half={half} strips={strips}"
                assert psp.tiles == tiles, f"{psp.tiles} tiles, expected {tiles}: {what} half={half} strips={strips}"

            raw = psp.shot(half)
            w, h = view.w, view.h
            assert len(raw) == w * h * 2 and pspdb.to_rgb(raw, w, h, 0) == psp.expected(half), \
                f"wrong screenshot: half={half} strips={strips}"
            check(510, "first shot")
            check(0, "nothing changed")
            psp.paint(0, 0, psp.screen[0] ^ 0x8000)             # top bit: the hash must still see it
            psp.paint(2, 0, psp.screen[2] ^ 0x8000)
            psp.paint(478, 270, psp.screen[270 * 480 + 478] ^ 1)
            check(2, "two corners")
            # in the tile at (16, 0): a pair of top-bit changes that an earlier hash let cancel out
            step = 2 if half else 1
            for x, bits in ((1, 0x8000), (3, 0x8001)):
                psp.paint(16 + x * step, 0, psp.screen[16 + x * step] ^ bits)
            check(1, "two top bits")
            view.have = 0
            check(510, "the PC lost its picture")
            view.have += 1000
            check(510, "another number than the last")
            other = pspdb.Screen(psp, half)
            other.grab()
            psp.paint(100, 100, psp.screen[100 * 480 + 100] ^ 4)
            check(510, "after another viewer")
            for _ in range(20):
                for _ in range(rnd.randrange(60)):
                    x, y = rnd.randrange(480), rnd.randrange(272)
                    psp.paint(x, y, rnd.randrange(65536))
                got = view.grab()
                assert got == psp.expected(half), f"wrong picture: random half={half} strips={strips}"
            psp.proc.stdin.close()
            assert psp.proc.wait() == 0
    print("delta shots: ok")


if __name__ == "__main__":
    main(sys.argv[1])
