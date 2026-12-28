"""The Wi-Fi login (password= in pspdb.ini) against a small server that answers as the plugin does."""
import hashlib
import hmac
import os
import socket
import struct
import sys
import threading
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "pc"))
import pspdb


def recv(c, n):
    buf = b""
    while len(buf) < n:
        part = c.recv(n - len(buf))
        if not part:
            raise ConnectionError
        buf += part
    return buf


class Plugin(threading.Thread):
    """One TCP client at a time, as plugin/net/main.c serve_client: PING, AUTH and one command (INFO)."""

    def __init__(self, word, old=False):
        super().__init__(daemon=True)
        self.word, self.old = word, old
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        self.seen = []          # the commands that came
        self.start()

    def run(self):
        while True:
            try:
                c, _ = self.listener.accept()
            except OSError:
                return
            with c:
                try:
                    self.serve(c)
                except (ConnectionError, OSError):
                    pass

    def serve(self, c):
        authed, nonce = not self.word or self.old, None
        while True:
            magic, cmd, a, b, _c = struct.unpack("<5I", recv(c, 20))
            self.seen.append(cmd)
            reply = lambda st, data=b"": c.sendall(struct.pack("<IiI", pspdb.RESP_MAGIC, st, len(data)) + data)
            if cmd == pspdb.CMD_AUTH and self.old:
                reply(-1)
            elif cmd == pspdb.CMD_AUTH and a == pspdb.AUTH_HELLO:
                if not self.word:
                    reply(pspdb.AUTH_NONE)
                else:
                    nonce = os.urandom(16)
                    reply(0, nonce)
            elif cmd == pspdb.CMD_AUTH:
                got = recv(c, b)
                if not self.word:
                    reply(pspdb.AUTH_NONE)
                elif nonce and hmac.compare_digest(got, hmac.new(self.word.encode(), nonce, hashlib.sha1).digest()):
                    authed, nonce = True, None
                    reply(0)
                else:
                    reply(pspdb.ERR_AUTH)
                    return
            elif not authed and cmd != pspdb.CMD_PING:
                reply(pspdb.ERR_AUTH)
            else:
                reply(0, b"version=2.13.0\n")

    def close(self):
        self.listener.close()


class Login(unittest.TestCase):
    def psp(self, word, known, old=False):
        self.plugin = Plugin(word, old)
        self.addCleanup(self.plugin.close)
        for p in (mock.patch.object(pspdb, "TCP_PORT", self.plugin.port),
                  mock.patch.object(pspdb, "password", lambda: known),
                  mock.patch.object(pspdb, "save_ip", lambda ip: None)):
            p.start()
            self.addCleanup(p.stop)
        psp = pspdb.Psp("127.0.0.1", "wifi")
        self.addCleanup(psp.close)
        return psp

    def test_right_word(self):
        psp = self.psp("secret word", "secret word")
        self.assertEqual(psp.request(pspdb.CMD_INFO), (0, b"version=2.13.0\n"))
        self.assertEqual(self.plugin.seen, [pspdb.CMD_AUTH, pspdb.CMD_AUTH, pspdb.CMD_INFO])

    def test_wrong_word(self):
        psp = self.psp("secret", "guess")
        with self.assertRaisesRegex(pspdb.PspError, "wrong password"):
            psp.request(pspdb.CMD_INFO)
        self.assertNotIn(pspdb.CMD_INFO, self.plugin.seen)

    def test_a_wrong_word_is_tried_once(self):
        psp = self.psp("secret", "guess")
        for ask in (psp.ping, lambda: psp.get_file("ms0:/x"), lambda: pspdb.command(psp, "info", [], 300)):
            del self.plugin.seen[:]
            with self.assertRaisesRegex(pspdb.PspError, "wrong password"):
                ask()
            self.assertEqual(self.plugin.seen, [pspdb.CMD_AUTH, pspdb.CMD_AUTH])

    def test_no_word_on_the_pc(self):
        psp = self.psp("secret", "")
        with self.assertRaisesRegex(pspdb.PspError, "asks for a password"):
            psp.request(pspdb.CMD_INFO)

    def test_psp_without_a_password(self):
        psp = self.psp("", "left over")
        self.assertEqual(psp.request(pspdb.CMD_INFO)[0], 0)

    def test_plugin_before_2_13(self):
        psp = self.psp("", "left over", old=True)
        self.assertEqual(psp.request(pspdb.CMD_INFO)[0], 0)
        self.assertEqual(self.plugin.seen, [pspdb.CMD_AUTH, pspdb.CMD_INFO])

    def test_no_word_anywhere_sends_nothing_new(self):
        psp = self.psp("", "")
        self.assertEqual(psp.request(pspdb.CMD_INFO)[0], 0)
        self.assertEqual(self.plugin.seen, [pspdb.CMD_INFO])


if __name__ == "__main__":
    unittest.main()
