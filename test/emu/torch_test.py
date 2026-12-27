#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the END-menu flashlight and check the physical switches in the emulator trace."""
import argparse
import os
import re
from pathlib import Path

import uidemo


WRITE = re.compile(r'\[(PMIC|GPIO|GPU)\]\s+WRITE\[\d\] ([0-9A-F]+): ([0-9A-F]+)')


# (module, address, bits): the steady LED's switch, and the high-current flash's trigger.
SWITCH = {'el71': ('GPIO', 0xf430011c, 0x200), 's75': ('GPU', 0x41c, 8)}
TRIGGER = {'el71': ('GPIO', 0xf43001e0, 0x200), 's75': ('GPU', 0x420, 6)}


def check_trace(path, board):
    """PWM1 and PWM2 both go dark, then wake, while VBOOST stays up."""
    switch, trigger = SWITCH[board], TRIGGER[board]
    pmic = {}
    lit = dark = woke = False
    transitions = []
    with path.open(errors='replace') as log:
        for line in log:
            match = WRITE.search(line)
            if not match:
                continue
            module, addr, data = match.groups()
            key, value = (module, int(addr, 16)), int(data, 16)
            if key == trigger[:2] and value & trigger[2]:
                return f'flash trigger raised: {line.strip()}'
            if key == switch[:2]:
                level = bool(value & switch[2])
                if level != lit:
                    transitions.append(level)
                lit = level
            if module == 'PMIC':
                pmic[key[1]] = value
            if lit:
                if not pmic.get(0x14, 0) & 4:
                    return 'VBOOST missing with steady switch high'
                if pmic.get(0x12) == pmic.get(0x13) == 0:
                    dark = True
                elif dark and pmic.get(0x12):
                    woke = True
    if transitions != [True, False] or not woke:
        return f'switch transitions {transitions}, dark {dark}, woke {woke}'
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=('el71', 's75', 'c81'))
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    args.walk = [Path(__file__).with_name('torch.walk')]
    args.keys_only = True
    args.device = args.camera = None
    base = os.environ.get('FW89_FULLFLASH_' + args.board.upper())
    if not base:
        return 77
    trace = 'PMIC,GPIO' if args.board == 'el71' else 'PMIC,GPU,GPIO'
    failures = uidemo.check(args, base, trace)
    if not failures:
        path = uidemo.ROOT / 'build/run' / args.name / 'trace.log'
        if error := check_trace(path, args.board):
            failures.append(error)
    for message in failures:
        print('FAIL', message)
    if failures:
        return 1
    print('PASS', args.board)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
