#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The phone's end of ADB against a host that speaks the protocol itself, without the adb tool."""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

PEER = sys.argv.pop(1)
CNXN, OPEN, OKAY, WRTE, CLSE = 0x4E584E43, 0x4E45504F, 0x59414B4F, 0x45545257, 0x45534C43


class Phone:
    def __init__(self, **env):
        self.peer = subprocess.Popen([PEER], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                     env={**os.environ, **env})
        self.link = socket.create_connection(("127.0.0.1", int(self.peer.stdout.readline())))
        self.link.settimeout(20)
        self.send(CNXN, 0x01000001, 65536, b"host::")
        assert self.receive()[0] == CNXN

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.link.close()
        self.peer.kill()
        self.peer.wait()
        self.peer.stdout.close()

    def send(self, cmd, a, b, data=b""):
        self.link.sendall(struct.pack("<6I", cmd, a, b, len(data), sum(data), cmd ^ 0xFFFFFFFF) + data)

    def exact(self, n):
        data = b""
        while len(data) < n:
            part = self.link.recv(n - len(data))
            if not part:
                raise EOFError
            data += part
        return data

    def receive(self):
        cmd, a, b, n, _, _ = struct.unpack("<6I", self.exact(24))
        return cmd, a, b, self.exact(n)

    def run(self, number, service, chunks=()):
        """All that the service says while it is sent the chunks. It gets no OKAY before the last one."""
        chunks, out, owed = list(chunks), b"", False
        self.send(OPEN, number, 0, service + b"\0")
        while True:
            cmd, a, b, data = self.receive()
            if b != number:
                continue
            if cmd == CLSE:
                return out
            if cmd == WRTE:
                out += data
                owed = True
            elif chunks:
                self.send(WRTE, number, a, chunks.pop(0))
            if owed and not chunks:
                self.send(OKAY, number, a)
                owed = False


def request(name, data):
    return name + struct.pack("<I", len(data)) + data


def upload(path, data):
    """A SYNC SEND up to its last byte of data."""
    parts = [data[i:i + 65536] for i in range(0, len(data), 65536)]
    return request(b"SEND", os.fsencode(path) + b",33188") + b"".join(request(b"DATA", p) for p in parts)


DONE = b"DONE" + bytes(4)


def chunks(data, size=4096):
    return [data[i:i + size] for i in range(0, len(data), size)]


class Input(unittest.TestCase):
    """A service that ends without reading its input still gets its last words through."""

    def test_exit_code(self):
        ignored = [request(b"\0", bytes(4091))] * 64
        with Phone() as phone:
            for n in range(1, 6):
                out = phone.run(n, b"shell,v2,raw:ps", ignored)
                self.assertEqual(out, request(b"\1", b"task list\n") + request(b"\3", b"\0"))

    def test_output(self):
        with Phone() as phone:
            for n in range(1, 6):
                self.assertEqual(phone.run(n, b"exec:ps", [bytes(4096)] * 64), b"task list\n")

    def test_refused_upload(self):
        why = b"turn off Disk sharing before pushing to /card"
        with Phone(FW89_TEST_USB_CARD="1") as phone:
            for n in range(1, 6):
                out = phone.run(n, b"sync:", chunks(upload("/card/a", bytes(1 << 20)) + DONE))
                self.assertEqual(out, request(b"FAIL", why))


class Forward(unittest.TestCase):
    """A server that takes no connection holds up its own stream only."""

    def setUp(self):
        self.server = socket.create_server(("127.0.0.1", 0), backlog=1)
        self.addCleanup(self.server.close)
        self.name = b"tcp:%d\0" % self.server.getsockname()[1]

    def fill(self, phone):
        """The server's queue, and one connection more."""
        for n in (1, 2):
            phone.send(OPEN, n, 0, self.name)
            cmd, _, b, _ = phone.receive()
            self.assertEqual((cmd, b), (OKAY, n))
        phone.send(OPEN, 3, 0, self.name)

    def test_answers(self):
        with Phone() as phone:
            phone.send(OPEN, 1, 0, self.name)
            cmd, stream, _, _ = phone.receive()
            self.assertEqual(cmd, OKAY)
            client = self.server.accept()[0]
            client.sendall(b"hello")
            self.assertEqual(phone.receive(), (WRTE, stream, 1, b"hello"))
            phone.send(OKAY, 1, stream)
            phone.send(WRTE, 1, stream, b"world")
            self.assertEqual(phone.receive()[0], OKAY)
            self.assertEqual(client.recv(16), b"world")
            client.close()
            self.assertEqual(phone.receive()[0], CLSE)
            self.server.close()
            phone.send(OPEN, 2, 0, self.name)
            self.assertEqual(phone.receive(), (CLSE, 0, 2, b""))

    def test_busy(self):
        with Phone() as phone:
            self.fill(phone)
            start = time.monotonic()
            self.assertEqual(phone.run(4, b"exec:ps"), b"task list\n")
            self.assertLess(time.monotonic() - start, 5)
            self.assertEqual(phone.receive(), (CLSE, 0, 3, b""))
            self.assertEqual(phone.run(5, b"exec:ps"), b"task list\n")

    def test_late(self):
        with Phone() as phone:
            self.fill(phone)
            self.assertEqual(phone.run(4, b"exec:ps"), b"task list\n")
            self.server.accept()[0].close()
            while True:
                cmd, _, number, _ = phone.receive()
                if number == 3:
                    break
            self.assertEqual(cmd, OKAY)


class Abandoned(unittest.TestCase):
    """What an upload cut by a restart leaves behind."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        gone = subprocess.Popen(["true"])
        gone.wait()
        self.dead = f".adb-{gone.pid}"

    def sync(self):
        peer = subprocess.Popen([PEER, "--sync"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.addCleanup(peer.stdout.close)
        self.addCleanup(peer.wait)
        self.addCleanup(peer.kill)
        return peer

    def finish(self, peer, data):
        out, _ = peer.communicate(data + DONE + b"QUIT" + bytes(4), timeout=20)
        self.assertEqual(out, b"OKAY" + bytes(4))

    def names(self, folder=None):
        return {p.name for p in (folder or self.folder).iterdir()}

    def test_removed(self):
        peer = self.sync()
        kept = {f".adb-{os.getpid()}", self.dead + ".old", ".adb-", ".adb-x", ".adb-0", ".adb--5",
                ".adb-0" + self.dead[5:], self.dead + "x", "x" + self.dead, "adb-1"}
        for name in kept | {self.dead, f".adb-{peer.pid}"}:
            (self.folder / name).write_bytes(b"old")
        self.finish(peer, upload(self.folder / "new", b"data"))
        self.assertEqual(self.names(), kept | {"new"})
        self.assertEqual((self.folder / "new").read_bytes(), b"data")

    def test_each_folder(self):
        folders = [self.folder / name for name in "ab"]
        for folder in folders:
            folder.mkdir()
            (folder / self.dead).write_bytes(b"old")
        peer = self.sync()
        data = b"".join(upload(folder / "new", b"data") + DONE for folder in folders)
        out, _ = peer.communicate(data + b"QUIT" + bytes(4), timeout=20)
        self.assertEqual(out, (b"OKAY" + bytes(4)) * 2)
        for folder in folders:
            self.assertEqual(self.names(folder), {"new"})

    def test_folder_kept(self):
        (self.folder / self.dead).mkdir()
        self.finish(self.sync(), upload(self.folder / "new", b"data"))
        self.assertEqual(self.names(), {self.dead, "new"})

    def test_running(self):
        first = self.sync()
        first.stdin.write(upload(self.folder / "first", bytes(5000)))
        first.stdin.flush()
        temp = self.folder / f".adb-{first.pid}"
        deadline = time.monotonic() + 20
        while not temp.exists() and time.monotonic() < deadline:
            time.sleep(0.01)
        self.finish(self.sync(), upload(self.folder / "second", b"data"))
        self.assertTrue(temp.exists())
        self.finish(first, b"")
        self.assertEqual(self.names(), {"first", "second"})
        self.assertEqual((self.folder / "first").read_bytes(), bytes(5000))


if __name__ == "__main__":
    unittest.main()
