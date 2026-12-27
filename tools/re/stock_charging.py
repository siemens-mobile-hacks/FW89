#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The charging data of an SGOLD stock firmware, read from a fullflash (raw, read only, facts only:
doc/hw/sgold-s66-charging.md). Numbers, addresses and hashes only; no stock bytes are kept.

    tools/re/stock_charging.py FULLFLASH...           one JSON object per file
    tools/re/stock_charging.py --check FULLFLASH...   also compare with tools/boardgen/r65_stock.py

rows       the battery rows of 0x60 bytes (24 words): found by shape, the temperature window
           (2730..3180-like) at +0x2C/+0x30, restart, guard and full voltages at +0x08/+0x0C/+0x18;
           consecutive rows 0x60 apart form the table; `literal` is a word in the flash that
           points to its first row.
supply     the four supply class records of 24 bytes (class, ?, ceiling, step, pulse allowed,
           stepped), classes 0..3 in order, followed by the AMC converter pointers.
profile    the measurement profile 1000, 1000, 1000, 3330, 2, 5, 0 (exact match, else None).
adc        the AMC channel set-up table: five normal ADC_CTRL words (0x2 first), then the five
           inverted ones (INV, 0x40, added); ch3 is the board temperature's.
ntc        the NTC tables the converters search (`ldr r1,=table; mov r2,#220; mov r3,#2; b`):
           address and SHA-256 of each; el71_ntc: whether the EL71 family's table is one of them.
regulator  's66' or 's65' when the pulsed path (`ldr r12,[r3,#0x24]`, `sub r12,r12,#0xc8`,
           `addcs r1,r1,#1`) and the on/off path's 2980 offset (`subs ip,r1,#0x800;
           subscs ip,ip,#0x3a4`) are both present, else None. They differ in the 95 % cap (fact 14):
           the S66's tests L twice and clears its flag with `strhi`, the S65's tests H once, with
           `strhs`. charge_compare.py runs the code itself.
set_current 'single' when PASIC_SetChargeCurrent writes CHARGE_CONTROL once from its shadow
           (`orr r1,r1,#0x80..0x83`, then `mov r3,#0x21; str r3,[sp]; mov r3,#1; mov r1,#0x10`),
           else None.
--check fails when a dump's values differ from R65_CHARGE.
"""
import argparse
import hashlib
import importlib.util
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = 0xA0000000
ROW = 0x60
EL71_NTC = '35f5e64a3c8952a882040a7abca08eddd4715461f82bfae17d07b7954aaaa154'
PROFILE = (1000, 1000, 1000, 3330, 2, 5, 0)


def _load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools/re' / f'{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


stock_card = _load('stock_card')


def words(data, off, n):
    return list(struct.unpack_from(f'<{n}I', data, off))


def u32(v):
    return struct.pack('<I', v)


def find_all(data, needle, align=4):
    out, i = [], data.find(needle)
    while i >= 0:
        if i % align == 0:
            out.append(i)
        i = data.find(needle, i + 1)
    return out


def is_row(w):
    return (2600 <= w[11] <= 2800 and 3100 <= w[12] <= 3300 and 3800 <= w[2] <= 4200 and
            4150 <= w[3] <= 4400 and 4000 <= w[6] <= 4300 and w[18] <= 100)


def literal(data, target):
    hits = find_all(data, u32(BASE + target))
    return f'{BASE + hits[0]:08X}' if hits else None


def rows(data):
    tables, seen = [], set()
    for at in find_all(data, u32(2730) + u32(3180)):
        start = at - 0x2C
        if start < 0 or start in seen or not is_row(words(data, start, 24)):
            continue
        while start - ROW >= 0 and is_row(words(data, start - ROW, 24)):
            start -= ROW
        table, p = [], start
        while p + ROW <= len(data) and is_row(words(data, p, 24)):
            seen.add(p)
            table.append(words(data, p, 24))
            p += ROW
        tables.append({'address': f'{BASE + start:08X}', 'rows': len(table), 'stride': ROW,
                       'literal': literal(data, start), 'words': table})
    return tables


def supply(data):
    out = []
    for at in find_all(data, u32(2)):
        start = at - 48
        if start < 0 or start + 100 > len(data):
            continue
        w = words(data, start, 25)
        if [w[0], w[6], w[12], w[18]] != [0, 1, 2, 3] or any(w[1:6]):
            continue
        recs = [w[6 * k:6 * k + 6] for k in range(4)]
        if not all(500 <= r[1] <= 20000 and 0 < r[2] <= 2000 and r[4] <= 1 and r[5] <= 1
                   for r in recs[1:]):
            continue
        out.append({'address': f'{BASE + start:08X}', 'records': recs,
                    'next': f'{w[24]:08X}'})
    return out


def profile(data):
    needle = b''.join(u32(v) for v in PROFILE)
    return [f'{BASE + at:08X}' for at in find_all(data, needle)]


def adc(data):
    out = []
    for at in find_all(data, u32(0x2)):
        w = words(data, at, 10) if at + 40 <= len(data) else None
        if not w or w[5] != 0x42:
            continue
        if all(w[5 + k] == w[k] | 0x40 for k in range(5)) and all(
                v & 0xFFFF8F80 == 0 and v & 0x3F for v in w[1:5]):
            out.append({'address': f'{BASE + at:08X}', 'normal': [hex(v) for v in w[:5]],
                        'inverted': [hex(v) for v in w[5:]], 'ch3': hex(w[3])})
    return out


def ldr_pc(data, at, rd):
    """The literal's offset of `ldr rd,[pc,#+-imm]` at at, else None."""
    w = words(data, at, 1)[0]
    if w & 0xFF7FF000 != 0xE51F0000 | rd << 12:
        return None
    imm = w & 0xFFF
    lit = at + 8 + (imm if w & 0x00800000 else -imm)
    return lit if 0 <= lit <= len(data) - 4 else None


def ntc(data):
    tables = {}
    for at in find_all(data, u32(0xE3A020DC) + u32(0xE3A03002)):
        lit = ldr_pc(data, at - 4, 1)
        if lit is None:
            continue
        t = words(data, lit, 1)[0] - BASE
        if not 0 <= t <= len(data) - 220:
            continue
        v = struct.unpack_from('<110h', data, t)
        if not all(v[i] >= v[i + 1] for i in range(109)) or v[-1] <= 0 or v[0] <= v[-1]:
            continue
        tables.setdefault(t, []).append(f'{BASE + at - 4:08X}')
    return [{'address': f'{BASE + t:08X}', 'sha256': hashlib.sha256(data[t:t + 220]).hexdigest(),
             'code': code} for t, code in sorted(tables.items())]


def same_reg(w):
    return (w >> 16 & 0xF) == (w >> 12 & 0xF)


def pulsed_path(data):
    """`sub rX,rX,#0xc8` with `ldr rX,[rN,#0x24]` up to 0x40 bytes before and `addcs rY,rY,#1`
    up to 0x20 after: the pulsed path's 4200 - 200 test and its +1 step, any registers."""
    for at in stock_card.find(data, b'\\xc8[\\x00-\\xff][\\x40-\\x4f]\\xe2'):
        w = struct.unpack_from('<I', data, at)[0]
        if w & 0xFFF00FFF != 0xE24000C8 or not same_reg(w):
            continue
        rx = w >> 12 & 0xF
        before = words(data, max(0, at - 0x40), min(16, at // 4))
        after = words(data, at + 4, 8)
        if any(v & 0x0FF0FFFF == 0x05900024 | rx << 12 and v >> 28 in (0xE, 0x9) for v in before) \
                and any(v & 0xFFF00FFF == 0x22800001 and same_reg(v) for v in after):
            return at
    return None


def regulator(data):
    pulsed = pulsed_path(data)
    onoff = find_all(data, u32(0xE251CE80) + u32(0x225CCFE9))
    if pulsed is None or not onoff:
        return None, {}
    cap = {w >> 28 for w in words(data, pulsed, 40) if w & 0x0FF00F00 == 0x05800000}
    form = {(True, False): 's66', (False, True): 's65'}.get((0x8 in cap, 0x2 in cap))
    return form, {'pulsed': f'{BASE + pulsed:08X}', 'onoff': f'{BASE + onoff[0]:08X}'}


# The battery process's message handler: push {r4-r8,sl,fp,lr}; sub sp,#0x18; mov r7,r0, and
# within its first words cmp r0,#4; addls pc,pc,r0,lsl #2.
HANDLER = struct.pack('<3I', 0xE92D4DF0, 0xE24DD018, 0xE1A07000)
SWITCH = struct.pack('<2I', 0xE3500004, 0x908FF100)


def battery_handlers(data):
    return [at for at in find_all(data, HANDLER) if SWITCH in data[at + 0x10:at + 0x40]]


def limit(data):
    """The checks a charge may take: the state step's mov r0,#limit in front of the handler."""
    hits = battery_handlers(data)
    if len(hits) != 1:
        return None
    w = words(data, hits[0] - 0x128, 1)[0]
    if w >> 12 != 0xE3A00:
        return None
    imm, right = w & 0xFF, 2 * (w >> 8 & 0xF)
    return (imm >> right | imm << (32 - right)) & 0xFFFFFFFF


def set_current(data):
    write = u32(0xE3A03021) + u32(0xE58D3000) + u32(0xE3A03001) + u32(0xE3A01010)
    for at in find_all(data, u32(0xE3811083)):
        window = data[max(0, at - 0x40):at + 0x100]
        if all(u32(0xE3811080 | k) in window for k in range(3)) and write in window:
            return 'single', f'{BASE + at:08X}'
    return None, None


def scan(path):
    data = Path(path).read_bytes()
    board, model = stock_card.identity(data)
    tables = ntc(data)
    variant, where = regulator(data)
    form, at = set_current(data)
    return {'file': str(path), 'model': model, 'board': board, 'rows': rows(data),
            'supply': supply(data), 'profile': profile(data), 'adc': adc(data), 'ntc': tables,
            'el71_ntc': any(t['sha256'] == EL71_NTC for t in tables),
            'regulator': variant, 'regulator_at': where, 'set_current': form,
            'set_current_at': at, 'limit': limit(data)}


def summary(result):
    """The values R65_CHARGE holds, from a scan."""
    first = result['rows'][0] if len(result['rows']) == 1 else None
    rowset = {tuple(r) for r in first['words']} if first else set()
    sup = result['supply'][0]['records'][1] if len(result['supply']) == 1 else None
    adc_ = result['adc'][0]['ch3'] if len(result['adc']) == 1 else None
    return {'row': list(rowset.pop()) if len(rowset) == 1 else None,
            'rows': first['rows'] if first else None,
            'class1': sup, 'profile': bool(result['profile']),
            'adc_ch3': int(adc_, 16) if adc_ else None,
            'ntc': sorted({t['sha256'] for t in result['ntc']}),
            'regulator': result['regulator'], 'set_current': result['set_current'],
            'limit': result['limit']}


def board_charge(board):
    sys.path.insert(0, str(ROOT / 'tools/boardgen'))
    import r65_stock
    sys.path.pop(0)
    return r65_stock.R65_CHARGE.get(board)


def check(result):
    if not result['board']:
        print('SKIP', result['file'], 'has no SGOLD model string', file=sys.stderr)
        return []
    want = board_charge(result['board'])
    if want is None:
        return [f'{result["board"]}: not in R65_CHARGE']
    got = summary(result)
    return [f'{result["board"]}: {k} {got.get(k)!r}, R65_CHARGE {v!r}'
            for k, v in want.items() if got.get(k) != v]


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
