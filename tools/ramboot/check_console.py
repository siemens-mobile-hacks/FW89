#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise a hardware kit's terminal forwarding through two pseudo-terminals."""

import argparse
import os
from pathlib import Path
import pty
import select
import subprocess
import time
import tty


def receive(fd, terminator):
    data = bytearray()
    end = time.monotonic() + 5
    while terminator not in data:
        if not select.select([fd], [], [], max(0, end - time.monotonic()))[0]:
            raise RuntimeError(f"console timeout, got {data!r}")
        data.extend(os.read(fd, 4096))
    return data


def check(kit, escape):
    terminal, keyboard = pty.openpty()
    wire, serial = pty.openpty()
    tty.setraw(serial)
    proc = subprocess.Popen(
        [kit / "bsp/console.sh", os.ttyname(serial), "1625000"],
        stdin=keyboard, stdout=keyboard, stderr=keyboard,
    )
    try:
        receive(terminal, b"quits")
        os.write(terminal, b"X")
        assert receive(wire, b"X") == b"X"
        start = time.monotonic()
        os.write(terminal, b"fw89 power-info\r")
        time.sleep(0.01)
        os.write(terminal, "\nfw89 paging\nfw89 java status\r\nтест\r".encode())
        expected = "fw89 power-info\rfw89 paging\rfw89 java status\rтест\r".encode()
        assert receive(wire, expected) == expected
        assert time.monotonic() - start > 0.08, "unpaced paste"
        os.write(terminal, b"Z" * 512)
        receive(wire, b"Z")
        os.write(terminal, escape)
        assert proc.wait(timeout=1) == 0
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        for fd in terminal, keyboard, wire, serial:
            os.close(fd)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kit", type=Path, required=True)
    args = parser.parse_args()
    for key in (b"\x1d", b"\x03"):
        check(args.kit, key)
    print("Console paste, line endings, UTF-8, Ctrl-] and Ctrl-C passed")
