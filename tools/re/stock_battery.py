#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Where an SGOLD stock firmware takes its battery calibration from and which I2C address it gives
the PMIC, read from a fullflash (raw, read only, facts only: doc/hw/sgold-board-facts.md, facts
15-19; doc/hw/sgold-s66-power.md).

    tools/re/stock_battery.py FULLFLASH...           one JSON object per file
    tools/re/stock_battery.py --check FULLFLASH...   also compare with tools/boardgen/r65_stock.py

calibration  the loader (S66 battery_calibration_load): `mov r0,#block; bl` (the EELITE block
             lookup), then within five instructions `mov r2,#size` and within three more a `bl`
             (the copy into RAM), then two `cmp rN,#200; mullt` (values below 200 scaled by 10)
             within 0x90 bytes of the copy. Reported: block, size and the loader's address.
eelite       that block in the dump's own EELITE (version, size), as eelite.c reads it.
pmic         the polled PMIC register write (S66 pasic_write_reg): `ldrb r2,[rN]; mov r1,rM;
             mov r0,#address; bl`.
levels       the tables of (mV, percent) halfwords for 100, 95 ... 10, 9 ... 0 % (S66
             LadeProcess_BuildCapacityTable).
--check fails when the stock's block, size or PMIC address differ from R65_BATTERY or its level table
from R65_LEVELS, or when the dump's own block lies in another EELITE or has another size than the
stock copies.
"""
import argparse
import importlib.util
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = 0xA0000000


def _load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools/re' / f'{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


stock_card = _load('stock_card')
stock_bootsvc = _load('stock_bootsvc')
import eeprom  # noqa: E402  (stock_bootsvc put tools/ on the path)


def word(data, off):
    return struct.unpack_from('<I', data, off)[0] if 0 <= off <= len(data) - 4 else 0


def mov_imm(w, rd):
    """The immediate of `mov rd,#imm` (condition AL), else None."""
    if w & 0xFFFFF000 != 0xE3A00000 | rd << 12:
        return None
    rot, v = (w >> 8 & 0xF) * 2, w & 0xFF
    return ((v >> rot) | (v << (32 - rot))) & 0xFFFFFFFF if rot else v


def is_bl(w):
    return w >> 24 == 0xEB


def scalings(data, start, end):
    """`cmp rN,#200` directly followed by a `mullt` in [start, end)."""
    n = 0
    for off in range(start, min(end, len(data) - 8), 4):
        w, nxt = word(data, off), word(data, off + 4)
        if w & 0xFFF0FFFF == 0xE35000C8 and nxt >> 28 == 0xB and nxt & 0x0FE000F0 == 0x90:
            n += 1
    return n


def calibration_loaders(data):
    found = []
    for size_at in stock_card.find(data, b'[\\x00-\\xff][\\x20-\\x2f]\\xa0\\xe3'):
        size = mov_imm(word(data, size_at), 2)
        if size is None or not any(is_bl(word(data, size_at + 4 * k)) for k in range(1, 4)):
            continue
        block = None
        for k in range(1, 6):
            if is_bl(word(data, size_at - 4 * k)):
                block = mov_imm(word(data, size_at - 4 * k - 4), 0)
                break
        if block is None or scalings(data, size_at, size_at + 0x90) < 2:
            continue
        found.append({'address': f'{BASE + size_at - 4 * k - 4:08X}', 'block': block, 'size': size})
    return found


def pmic_writes(data):
    rx = b'[\\x00-\\xff]\\x20[\\xd0-\\xdf]\\xe5[\\x00-\\x0f]\\x10\\xa0\\xe1'
    out = []
    for at in stock_card.find(data, rx + b'[\\x00-\\xff]{2}\\xa0\\xe3' + stock_card.BL):
        addr = mov_imm(word(data, at + 8), 0)
        if addr is not None and word(data, at) & 0x0000F000 == 0x2000:
            out.append({'address': f'{BASE + at:08X}', 'i2c': addr})
    return out


def eelite_block(data, bid):
    for start, size, nsg in stock_bootsvc.partitions(data):
        p = data[start:start + size]
        b = eeprom.find(p, bid, False)
        if b is None:
            continue
        return {'eelite': f'{BASE + start:08X}', 'version': b[1], 'size': len(b[0])}
    return None


PERCENTS = [*range(100, 5, -5), *range(9, -1, -1)]


def level_tables(data):
    """Tables of (mV, percent) pairs for 100, 95 ... 10, 9 ... 0 %."""
    out, at = [], 0
    last = struct.pack('<H', PERCENTS[0])
    while (at := data.find(last, at)) >= 0:
        words = struct.unpack_from(f'<{2 * len(PERCENTS)}H', data, at - 2) \
            if 2 <= at <= len(data) - 4 * len(PERCENTS) else ()
        if list(words[1::2]) == PERCENTS and words[0] > words[-2] > 2000:
            out.append({'at': f'{BASE + at - 2:08X}', 'mv': list(words[::2])})
        at += 1
    return out


def scan(path):
    data = Path(path).read_bytes()
    board, model = stock_card.identity(data)
    loaders = calibration_loaders(data)
    blocks = {l['block'] for l in loaders}
    return {'file': str(path), 'model': model, 'board': board, 'calibration': loaders,
            'eelite': {str(b): eelite_block(data, b) for b in sorted(blocks)},
            'pmic': pmic_writes(data), 'levels': level_tables(data)}


def board_battery(board):
    sys.path.insert(0, str(ROOT / 'tools/boardgen'))
    import r65_stock
    sys.path.pop(0)
    return r65_stock.R65_BATTERY.get(board), r65_stock.R65_LEVELS.get(board)


def check(result):
    if not result['board']:
        print('SKIP', result['file'], 'has no SGOLD model string', file=sys.stderr)
        return []
    want, levels = board_battery(result['board'])
    if want is None:
        return [f'{result["board"]}: not in R65_BATTERY']
    got = {(l['block'], l['size']) for l in result['calibration']}
    i2c = {p['i2c'] for p in result['pmic']}
    problems = []
    if got != {(want['block'], want['size'])}:
        problems.append(f'calibration block/size {sorted(got)}, R65_BATTERY '
                        f'{(want["block"], want["size"])}')
    if i2c != {want['pmic_i2c']}:
        problems.append(f'PMIC address {sorted(i2c)}, R65_BATTERY {want["pmic_i2c"]:#x}')
    if [t['mv'] for t in result['levels']] != [list(levels)]:
        problems.append(f'level tables {result["levels"]}, R65_LEVELS {levels}')
    for bid, b in result['eelite'].items():
        if b is not None and int(b['eelite'], 16) != want['eelite']:
            problems.append(f'EELITE block {bid} at {b["eelite"]}, '
                            f'R65_BATTERY {want["eelite"]:08X}')
        if b is not None and b['size'] != want['size']:
            problems.append(f'EELITE block {bid} holds {b["size"]} bytes, the stock copies '
                            f'{want["size"]}')
    return [f'{result["board"]}: {p}' for p in problems]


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
