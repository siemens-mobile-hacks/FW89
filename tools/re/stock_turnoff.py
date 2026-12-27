#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How an SGOLD stock decodes the PMIC's TURNOFF_REASON (register 05), from its code (facts only:
doc/hw/pmic.md fact 46).

    tools/re/stock_turnoff.py [--check] FULLFLASH...    one JSON object per file

Finds the case of its PMIC reply handler that takes the byte read (one match), follows its compares
and branches for each of the 256 values up to the call with the reason, and prints the reasons of the
single bits. --check wants pmic_turnoff_decode()'s reason for every value.
"""
import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stock_light  # noqa: E402

FLASH = 0xA0000000
START = struct.pack('<2I', 0xE5D70005, 0xE3500008)  # ldrb r0,[r7,#5]; cmp r0,#8


def fw89(raw):
    """platform/pmic/turnoff.c."""
    one = {0: 1, 0x01: 9, 0x02: 8, 0x04: 7, 0x08: 6, 0x10: 5, 0x20: 4, 0x40: 3}
    return one.get(raw, 6 if raw & 8 else 2)


def reason(data, at, value):
    """r0 at the first call after `at`, None for code of another shape."""
    r0, zero, greater = value, False, False
    for _ in range(64):
        w, = struct.unpack_from('<I', data, at)
        at += 4
        cond, op = w >> 28, w & 0x0FFFFFFF
        if not {0xE: True, 0x0: zero, 0x1: not zero, 0xC: greater}.get(cond, None):
            if cond not in (0xE, 0x0, 0x1, 0xC):
                return None
            continue
        if op & 0x0FFFFF00 == 0x03500000:  # cmp r0,#n
            zero, greater = r0 == op & 0xFF, r0 > op & 0xFF
        elif op & 0x0FFFFF00 == 0x03100000:  # tst r0,#n
            zero = not r0 & op & 0xFF
        elif op & 0x0FFFFF00 == 0x03A00000:  # mov r0,#n
            r0 = op & 0xFF
        elif op & 0x0FFFFFF0 == 0x012FFF30:  # blx rN
            return r0
        elif op >> 24 == 0xA:  # b
            offset = op & 0xFFFFFF
            at += 4 + 4 * (offset - ((offset >> 23) << 24))
        else:
            return None
    return None


def decode(data):
    found, at = [], data.find(START)
    while at >= 0:
        if at % 4 == 0:
            table = [reason(data, at + 4, v) for v in range(256)]
            if None not in table:
                found.append((at, table))
        at = data.find(START, at + 1)
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        found = decode(Path(path).read_bytes())
        result = {'file': path, 'phone': stock_light.phone_of(path), 'found': len(found)}
        if len(found) == 1:
            at, table = found[0]
            result |= {'at': f'{FLASH + at:08X}', 'zero': table[0],
                       'bits': [table[1 << bit] for bit in range(8)]}
            differ = [f'{v:02X}' for v in range(256) if table[v] != fw89(v)]
            if differ:
                problems.append(f'{path}: other reasons than FW89 for {" ".join(differ)}')
        else:
            problems.append(f'{path}: {len(found)} places decode the register')
        print(json.dumps(result), flush=True)
    if args.check:
        for p in problems:
            print('MISMATCH', p, file=sys.stderr)
        return 1 if problems else 0
    return 0


if __name__ == '__main__':
    sys.exit(main())
