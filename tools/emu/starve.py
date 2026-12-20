#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Starves emulator instances, as a niced job on a saturated host: a test's limits must be in
the phone's time (doc/development.md, "Emulator tests in check.sh") to pass under it.

  tools/emu/starve.py PREFIX [--run MS] [--stop MS]

Every MS of --run (default 100) the qemu processes of instances named PREFIX* (their command line
holds build/run/PREFIX) are stopped for --stop MS (default 200: a third of their speed), until
SIGINT or SIGTERM, which continue them. Instances that start later are found on the next round.
Only this tree's instances are touched."""
import argparse
import os
import signal
import sys
import time
from pathlib import Path

RUN = Path(__file__).resolve().parents[2] / 'build/run'


def targets(prefix):
    mark = str(RUN / prefix).encode()
    out = []
    for p in Path('/proc').iterdir():
        if not p.name.isdigit():
            continue
        try:
            cmd = (p / 'cmdline').read_bytes()
        except OSError:
            continue
        if b'qemu-system-arm' in cmd and mark in cmd:
            out.append(int(p.name))
    return out


def send(pids, sig):
    for pid in pids:
        try:
            os.kill(pid, sig)
        except ProcessLookupError:
            pass


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('prefix')
    p.add_argument('--run', type=int, default=100, metavar='MS')
    p.add_argument('--stop', type=int, default=200, metavar='MS')
    a = p.parse_args()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    pids = []
    try:
        while True:
            pids = targets(a.prefix)
            send(pids, signal.SIGSTOP)
            time.sleep(a.stop / 1000)
            send(pids, signal.SIGCONT)
            time.sleep(a.run / 1000)
    except KeyboardInterrupt:
        pass
    finally:
        send(pids, signal.SIGCONT)


if __name__ == '__main__':
    main()
