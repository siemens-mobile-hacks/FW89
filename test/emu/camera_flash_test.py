#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The Camera's flash modes (test/emu/camera-flash.walk): the steady LED is on only around the
photos that need it, and the high-current flash's trigger never rises."""
import argparse
import os
import re
from pathlib import Path

import uidemo
from torch_test import SWITCH, TRIGGER, WRITE

# Automatic in the light, automatic in the dark, on, off in the dark.
WANT = ['saved', 'flash', 'saved', 'flash', 'saved', 'saved']


def check_trace(path, board):
    switch, trigger = SWITCH[board], TRIGGER[board]
    lit, transitions = False, []
    with path.open(errors='replace') as log:
        for line in log:
            match = WRITE.search(line)
            if not match:
                continue
            module, addr, data = match.groups()
            key, value = (module, int(addr, 16)), int(data, 16)
            if key == trigger[:2] and value & trigger[2]:
                return f'flash trigger raised: {line.strip()}'
            if key == switch[:2] and bool(value & switch[2]) != lit:
                lit = not lit
                transitions.append(lit)
    return None if transitions == [True, False] * 2 else f'LED switched {transitions}'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=('el71', 's75', 'c81'))
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    args.walk = [Path(__file__).with_name('camera-flash.walk')]
    args.keys_only = True
    args.device = None
    args.camera = 'image:spot'
    base = os.environ.get('FW89_FULLFLASH_' + args.board.upper())
    if not base:
        return 77
    failures = uidemo.check(args, base, 'GPIO' if args.board == 'el71' else 'GPU,GPIO')
    if not failures:
        run = uidemo.ROOT / 'build/run' / args.name
        text = (run / 'serial.log').read_text(errors='replace')
        got = ['flash' if m[1] else 'saved' for m in
               re.finditer(r'camera: (?:(flash used, off 0)|saved )', text)]
        if got != WANT:
            failures.append(f'{got}, expected {WANT}')
        if error := check_trace(run / 'trace.log', args.board):
            failures.append(error)
    for message in failures:
        print('FAIL', message)
    if failures:
        return 1
    print('PASS', args.board)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
