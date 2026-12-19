#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rounds of AT lines to a running instance at a fixed speed; prints how long each answer took.

  reproduce.py NAME [SPEED]
NAME is an instance started with --serial (and, to reproduce reliably, --trace-io USART0
--trace-time, which slows the guest). An answer that takes 5 s came only when the next line
arrived.
"""
import os
import sys
import time
import tty
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
fd = os.open(ROOT / 'build/run' / sys.argv[1] / 'serial.pty', os.O_RDWR | os.O_NOCTTY)
tty.setraw(fd)
os.set_blocking(fd, False)


def at(line):
    os.write(fd, line.encode() + b'\r')
    t, out = time.monotonic(), b''
    while time.monotonic() - t < 5 and not out.rstrip().endswith((b'OK', b'ERROR')):
        time.sleep(0.01)
        try:
            out += os.read(fd, 4096)
        except BlockingIOError:
            pass
    print(f'{line!r}: {time.monotonic() - t:.2f} s {out[-30:]!r}', flush=True)
    time.sleep(0.3)


at('AT^SQWE=0')
time.sleep(0.25)
at(f'AT+IPR={sys.argv[2] if len(sys.argv) > 2 else 460800}')
time.sleep(0.15)
for _ in range(6):
    at('ATQ0 V1 E0')
    at('AT+IPR?')
    at('AT+CGMI;+CGMM;+CGMR;+IPR=?')
