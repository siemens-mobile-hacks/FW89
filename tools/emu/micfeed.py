#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Feeds the emulator's microphone (emu.py --mic FILE).

  micfeed.py FILE [--rate HZ] [--freq HZ ...] [--level DBFS] [--seconds S]

Creates FILE as a mono 16-bit PCM WAV and appends a sine tone, or the sum of several, to it at a
little more than real time, for S seconds (default: until interrupted). The emulator reads only
what is appended after the phone starts capturing (the wav backend starts at the end of the file),
so the feed runs for the whole recording. The header's sizes stay zero: the emulator skips to the end anyway.
"""
import argparse
import math
import struct
import sys
import time
from pathlib import Path

CHUNK_S = 0.1


def header(rate):
    fmt = struct.pack('<HHIIHH', 1, 1, rate, rate * 2, 2, 16)
    return b'RIFF' + struct.pack('<I', 0) + b'WAVE' + b'fmt ' + struct.pack('<I', 16) + fmt + \
        b'data' + struct.pack('<I', 0)


def tone(rate, freqs, level, start, n):
    amp = 32767 * 10 ** (level / 20)
    return b''.join(struct.pack('<h', int(amp * sum(math.sin(2 * math.pi * f * (start + i) / rate)
                                                    for f in freqs)))
                    for i in range(n))


def feed(path, rate=16000, freqs=(1000.0,), level=-12.0, seconds=None):
    path = Path(path)
    path.write_bytes(header(rate))
    n = int(rate * CHUNK_S)
    t0 = time.monotonic()
    done = 0
    with open(path, 'ab', buffering=0) as f:
        while seconds is None or done < seconds * rate:
            # Keep about half a second ahead: the emulator's input rate follows the host's clock.
            ahead = done / rate - (time.monotonic() - t0)
            if ahead > 0.5:
                time.sleep(CHUNK_S)
                continue
            f.write(tone(rate, freqs, level, done, n))
            done += n


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('file')
    p.add_argument('--rate', type=int, default=16000)
    p.add_argument('--freq', type=float, nargs='+', default=[1000.0])
    p.add_argument('--level', type=float, default=-12.0, help='dBFS of each tone (default -12)')
    p.add_argument('--seconds', type=float)
    a = p.parse_args()
    try:
        feed(a.file, a.rate, a.freq, a.level, a.seconds)
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == '__main__':
    sys.exit(main())
