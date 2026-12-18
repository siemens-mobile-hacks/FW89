#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The display types an SGOLD stock firmware carries, read from a fullflash (raw, read only, facts
only: doc/hw/sgold-small-panels.md).

    tools/re/stock_display.py FULLFLASH...           one JSON object per file
    tools/re/stock_display.py --check FULLFLASH...   also check the phone's board against them

The stock picks a display type by the mobile type and display straps, and drives it through a table of
56-byte records (sgold-small-panels.md facts 3-5): the type index, the driver's code, nine driver
functions and three data structures, the third of which holds the visible width (+0x14) and height
(+0x18). The main display's table comes first, the second (sub) display's table right after it. The
table is found by that shape, not by address. --check fails when the phone's board in
tools/boardgen/r65_display.py drives a panel whose code (CODE_PANEL) the stock's main table doesn't
carry with the board's width and height, or a size no type of the table has. The S1D13732 (Sirius)
stocks have no such table and are not checked.
"""
import argparse
import importlib.util
import json
import re
import struct
import sys
from pathlib import Path

BASE = 0xA0000000
ROOT = Path(__file__).resolve().parents[2]
RECORD = 56
START = re.compile(rb'\x00\x00\x00\x00[\x01-\xff]\x00\x00\x00...[\xa0-\xa3]', re.DOTALL)
# The controllers behind the codes that the traces and the drivers establish (sgold-small-panels.md).
CODE_PANEL = {0x28: 'lh15kah2', 0x2A: 'l2f50250', 0x39: 's6b33b2'}


def _record(data, off):
    """(type, code, width, height) of a descriptor record at off, or None."""
    if off < 0 or off + RECORD > len(data):
        return None
    w = struct.unpack_from('<14I', data, off)
    if w[0] > 0x3F or w[1] > 0xFF or w[1] == 0:
        return None
    if not all(BASE <= p < BASE + len(data) for p in w[2:14]):
        return None
    geometry = w[13] - BASE
    if geometry + 0x1C > len(data):
        return None
    width, height = struct.unpack_from('<2I', data, geometry + 0x14)
    if not (0 < width <= 320 and 0 < height <= 320):
        return None
    return w[0], w[1], width, height


def tables(data):
    """Every run of at least two descriptor records numbered 0, 1, 2, ..."""
    found = []
    done = 0
    # Type 0, a one-byte code, then a pointer into the flash (0xA0000000-0xA3FFFFFF).
    for m in START.finditer(data):
        off = m.start()
        if off % 4 or off < done:
            continue
        records, p = [], off
        while (r := _record(data, p)) is not None and r[0] == len(records):
            records.append({'type': r[0], 'code': r[1], 'width': r[2], 'height': r[3],
                            'panel': CODE_PANEL.get(r[1])})
            p += RECORD
        if len(records) >= 2:
            found.append({'address': f'{BASE + off:08X}', 'types': records})
            done = p
    return found


def identity(data):
    if data[0x870:0x874] != b'BC65':
        return None
    raw = data[0x210:0x218].split(b'\0')[0]
    return raw.decode() if raw and raw.isascii() and raw.isalnum() else None


def scan(path):
    data = Path(path).read_bytes()
    found = tables(data)
    return {'file': str(path), 'model': identity(data),
            'main': found[0] if found else None, 'sub': found[1] if len(found) > 1 else None}


def board_display(model):
    """The board's (bridge, wide, panel, width, height), None if FW89 has no such SGOLD board."""
    spec = importlib.util.spec_from_file_location('r65_display', ROOT / 'tools/boardgen/r65_display.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.R65_DISPLAY.get(model.lower())


def check(result):
    """Problems of the phone's board against its stock's display table, [] if none."""
    if not result['model']:
        return []
    board = board_display(result['model'])
    if board is None:
        return []
    bridge, _, panel, width, height = board
    if not result['main']:
        # The S1D13732 (Sirius) stocks drive their panels without this table (fact 6).
        return [] if bridge == 's1d13732' else [f'{result["file"]}: no display table']
    types = result['main']['types']
    name = result['model']
    if not any((t['width'], t['height']) == (width, height) for t in types):
        return [f'{name}: no display type of its stock is {width}x{height}']
    codes = [c for c, p in CODE_PANEL.items() if p == panel]
    if codes and not any(t['code'] in codes and (t['width'], t['height']) == (width, height)
                         for t in types):
        return [f'{name}: its stock has no {panel} type ({", ".join(f"{c:#04x}" for c in codes)}) '
                f'of {width}x{height}']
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
