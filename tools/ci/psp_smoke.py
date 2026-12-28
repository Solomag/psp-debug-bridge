#!/usr/bin/env python3
"""A short check of pspdb against a real PSP, for a self-hosted CI runner that has one.

    python tools/ci/psp_smoke.py --ip 192.168.0.156 [--out psp-smoke] [--expect 2.15.0]

It only reads, except for one small file it writes, reads back and deletes in the plugin's
folder. It does not restart the PSP and does not touch PLUGINS.TXT. Writes junit.xml and the
output of every command to --out. Exit code: 0 everything passed, 1 something failed, 4 the
PSP does not answer.
"""
import argparse
import hashlib
import os
import pathlib
import subprocess
import sys
import time
from xml.sax.saxutils import escape, quoteattr

HERE = pathlib.Path(__file__).resolve().parent
PSPDB = HERE.parent.parent / "pc" / "pspdb.py"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ip", help="address of the PSP (Wi-Fi); without it the tool looks for the PSP itself")
    ap.add_argument("--usb", action="store_true", help="use the USB cable instead of Wi-Fi")
    ap.add_argument("--out", default="psp-smoke")
    ap.add_argument("--expect", help="the plugin version the PSP must run, e.g. 2.15.0")
    a = ap.parse_args()
    out = pathlib.Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    link = ["--usb"] if a.usb else ["--wifi"] + (["--ip", a.ip] if a.ip else [])
    cases = []          # (name, seconds, error or None, output)

    def run(*args: str, timeout: int = 120) -> tuple[int, str]:
        cmd = [sys.executable, "-X", "utf8", str(PSPDB), *link, *args]
        try:
            r = subprocess.run(cmd, capture_output=True, timeout=timeout)
            return r.returncode, (r.stdout + r.stderr).decode("utf-8", "replace")
        except subprocess.TimeoutExpired:
            return 124, "no answer in %d s" % timeout

    def case(name: str, *args: str, want: str = "", check=None) -> str:
        t = time.time()
        rc, text = run(*args)
        error = None
        if rc:
            error = "exit code %d" % rc
        elif want and want not in text:
            error = "no %r in the answer" % want
        elif check:
            error = check(text)
        cases.append((name, time.time() - t, error, text))
        (out / (name.replace(" ", "-") + ".txt")).write_text(text, "utf-8")
        print("%-22s %s" % (name, "ok" if not error else "FAILED: " + error), flush=True)
        return text

    def finish() -> int:
        failed = sum(1 for c in cases if c[2])
        x = ['<?xml version="1.0" encoding="UTF-8"?>',
             '<testsuite name="pspdb on a PSP" tests="%d" failures="%d" time="%.1f">' % (len(cases), failed, sum(c[1] for c in cases))]
        for name, sec, error, text in cases:
            x.append('  <testcase classname="psp" name=%s time="%.1f">' % (quoteattr(name), sec))
            if error:
                x.append('    <failure message=%s>%s</failure>' % (quoteattr(error), escape(text[-4000:])))
            x.append('  </testcase>')
        x.append('</testsuite>')
        (out / "junit.xml").write_text("\n".join(x) + "\n", "utf-8")
        print("%d checks, %d failed; report in %s" % (len(cases), failed, out / "junit.xml"))
        return 1 if failed else 0

    ping = case("ping", "ping", want="PSP Debug Bridge")
    if cases[-1][2]:
        finish()
        return 4
    if a.expect:
        cases.append(("version", 0, None if ("PSP Debug Bridge %s " % a.expect) in ping else "the PSP runs another version", ping))
        print("%-22s %s" % ("version", "ok" if not cases[-1][2] else "FAILED: " + cases[-1][2]))
    info = case("info", "info", want="model=")
    root = "ms0:"
    for line in info.splitlines():
        if line.startswith("root="):
            root = line[5:].strip() or root
    case("screenshot", "shot", str(out / "screen.png"),
         check=lambda t: None if (out / "screen.png").is_file() and (out / "screen.png").stat().st_size > 1000 else "no picture")
    case("log", "log", "20")
    case("crash log", "crash")
    case("modules", "ps", "m", want="Pspdb")
    case("started modules", "modlog")
    case("plugins", "plugins", want="pspdb")
    case("saves", "saves")

    data = os.urandom(200_000)
    there = root + "/SEPLUGINS/pspdb/ci-smoke.bin"
    src, back = out / "ci-smoke.bin", out / "ci-smoke.back"
    src.write_bytes(data)
    back.unlink(missing_ok=True)
    case("file to the PSP", "put", str(src), there)
    case("file from the PSP", "get", there, str(back),
         check=lambda t: None if back.is_file() and hashlib.sha256(back.read_bytes()).digest() == hashlib.sha256(data).digest()
         else "the file came back different")
    case("delete the file", "rm", there)
    src.unlink(missing_ok=True)
    back.unlink(missing_ok=True)
    return finish()


if __name__ == "__main__":
    sys.exit(main())
