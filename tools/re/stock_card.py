#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Whether an SGOLD stock firmware drives a memory card through its display bridge's card
controller, read from a fullflash (raw, read only, facts only: doc/hw/sgold-board-facts.md,
facts 1-6; doc/hw/sgold-s66-card.md).

    tools/re/stock_card.py FULLFLASH...           one JSON object per file
    tools/re/stock_card.py --check FULLFLASH...   also compare with tools/boardgen/r65_stock.py

Three instruction patterns, each found by its immediates (any register allocation the compiler
chose is not assumed beyond what the S66, S65, SP65, CX75 and M75 stocks share):
  start_code  the command -> start code routine (S66 mmc_start_code): cmp r0 with 11 and 26,
              then returns of 68, 70, 40 and 60 (mov r0,#n; bx lr), all within 0xA0 bytes;
  init        the controller init (S66 mmc_bridge_init): mov r1,#1; at most two other
              instructions; mov r0,#6000; bl; mov r1,#9; mov r0,#6000; bl;
  bridge_id   the bridge identity check (S66 bridge_wake): mov r2,#3F00 and, within 0x40 bytes,
              cmp r0,#1A00 (register 0000 & FC == 68).
A stock has the card driver when all three are there. --check fails when a board's stock and
R65_CARD_SLOT disagree; a dump without an SGOLD model string is skipped.
"""
import argparse
import json
import re
import struct
import sys
from pathlib import Path

BASE = 0xA0000000
ROOT = Path(__file__).resolve().parents[2]
BX_LR = struct.pack('<I', 0xE12FFF1E)


def encodings(value):
    """The 12-bit operand fields of every ARM data-processing immediate equal to VALUE."""
    out = []
    for rot in range(16):
        v = ((value << 2 * rot) | (value >> (32 - 2 * rot))) & 0xFFFFFFFF if rot else value
        if v < 256:
            out.append(rot << 8 | v)
    return out


def _alt(base, value):
    words = (re.escape(struct.pack('<I', base | e)) for e in encodings(value))
    return b'(?:' + b'|'.join(words) + b')'


def mov(rd, value):
    """Byte regex of `mov rd,#value` (condition AL)."""
    return _alt(0xE3A00000 | rd << 12, value)


def cmp(rn, value):
    """Byte regex of `cmp rn,#value` (condition AL)."""
    return _alt(0xE3500000 | rn << 16, value)


BL = b'[\\x00-\\xff]{3}[\\xeb]'


def find(data, pattern, start=0, end=None):
    """Word-aligned offsets where the byte regex matches."""
    rx = re.compile(pattern, re.S)
    return [m.start() for m in rx.finditer(data, start, len(data) if end is None else end)
            if m.start() % 4 == 0]


def identity(data):
    """(board name, model) from the SGOLD bootcore's model string at 0x210, (None, None) if none."""
    if data[0x870:0x874] != b'BC65':
        return None, None
    raw = data[0x210:0x218].split(b'\0')[0]
    if not (raw.isascii() and raw.isalnum()):
        return None, None
    return raw.decode().lower(), raw.decode()


def start_code(data):
    returns = {v: re.compile(mov(0, v) + re.escape(BX_LR), re.S) for v in (0x68, 0x70, 0x40, 0x60)}
    for at in find(data, mov(0, 0x68) + re.escape(BX_LR)):
        lo, hi = max(0, at - 0x80), at + 0x40
        window = data[lo:hi]
        if all(r.search(window) for r in returns.values()) and \
                all(re.search(cmp(0, v), window, re.S) for v in (0x11, 0x26)):
            first = min(find(data, cmp(0, 0x11), lo, hi))
            return first
    return None


def scan(path):
    data = Path(path).read_bytes()
    board, model = identity(data)
    init = find(data, mov(1, 1) + b'(?:.{4}){0,2}' + mov(0, 0x6000) + BL + mov(1, 9) +
                mov(0, 0x6000) + BL)
    bridge = [at for at in find(data, cmp(0, 0x1A00))
              if find(data, mov(2, 0x3F00), max(0, at - 0x40), at)]
    sc = start_code(data)
    found = {
        'start_code': None if sc is None else f'{BASE + sc:08X}',
        'init': [f'{BASE + a:08X}' for a in init],
        'bridge_id': [f'{BASE + a:08X}' for a in bridge],
    }
    return {'file': str(path), 'model': model, 'board': board,
            'card': bool(sc is not None and init and bridge), 'found': found}


def board_card(board):
    """True if r65_stock says the board's stock drives a card, None if it isn't an SGOLD board."""
    sys.path.insert(0, str(ROOT / 'tools/boardgen'))
    import r65_stock
    sys.path.pop(0)
    return board in r65_stock.R65_CARD_SLOT


def check(result):
    if not result['board']:
        print('SKIP', result['file'], 'has no SGOLD model string', file=sys.stderr)
        return []
    want = board_card(result['board'])
    if want != result['card']:
        return [f'{result["board"]}: R65_CARD_SLOT says {"a" if want else "no"} card, '
                f'the stock {"drives one" if result["card"] else "has no card driver"}']
    return []


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        result = scan(path)
        print(json.dumps(result), flush=True)
        if args.check:
            problems += check(result)
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
