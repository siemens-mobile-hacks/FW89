#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Whether an SGOLD stock firmware measures its battery and drives its vibrator as the S66's does,
read from a fullflash (raw, read only, facts only: doc/hw/sgold-board-facts.md, facts 27-29).

    tools/re/stock_measure.py FULLFLASH...           one JSON object per file
    tools/re/stock_measure.py --check FULLFLASH...   fails unless all of it is the S66's

routines  where the stock has the S66's routine (S66v34 addresses in ROUTINES): the same ARM
          instructions, branch targets and literal offsets left out. Only a hash of them is kept here.
channels  the ADC_CTRL words of its measuring channels (S66 A15A7258): normal, then inverted inputs.
vibra     the EELITE block 147 of the dump: version, size.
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
# name: words, the first one masked, SHA-256 prefix of all of them masked
ROUTINES = {
    'adc_start': (30, 0xE59F0000, '735fcb5f1348cc23'),  # A105AED4
    'adc_read': (9, 0xE59F3000, '416bb1d33807faa4'),  # A105AF78
    'adc_select': (12, 0xE59F1000, '787f0a7430c4881d'),  # A105B010
    'adc_measure': (10, 0xE3A00028, '44012beddcb6688b'),  # A0AB983C
    'code_to_mv': (23, 0xE59F1000, '526fe4ab15437134'),  # A11E7900
    'temperature': (52, 0xE59F1000, '760b4c1cfe5d639d'),  # A1602160
    'temperature_search': (51, 0xE92D4FFF, '0f424a911d3a4844'),  # A1602044
    'vibra_level': (51, 0xE92D41F0, '38062adde18a5e57'),  # A14A19F4
    'vibra_parse': (47, 0xE92D45F8, '6dfa8feed5601817'),  # A14A1CB4
    'vibra_set': (123, 0xE92D40F8, 'ae38d1a1b99fb8e7'),  # A14A1AC4
    'vibra_write': (27, 0xE51F2000, '9ce9d96df775903b'),  # A1007CAC
}
CHANNELS = [0x2, 0x4018, 0x4018, 0x4018, 0x4008, 0x42, 0x4058, 0x4058, 0x4058, 0x4048]
VIBRA = {'version': 0, 'size': 150}


def _load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools/re' / f'{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


stock_card = _load('stock_card')
stock_battery = _load('stock_battery')


def masked(w):
    """An instruction without the parts that depend on where things lie."""
    if w >> 25 & 7 == 5:  # b, bl
        return w & 0xFF000000
    if w & 0x0F7F0000 == 0x051F0000 or w & 0x0FFF0000 in (0x028F0000, 0x024F0000):  # ldr rN,[pc]; adr
        return w & 0xFFFFF000
    return w


def digest(words):
    return hashlib.sha256(struct.pack(f'<{len(words)}I', *map(masked, words))).hexdigest()[:16]


def routines(data):
    count = len(data) // 4
    starts = {}
    first = {r[1] for r in ROUTINES.values()}
    for i, (w,) in enumerate(struct.iter_unpack('<I', data[:count * 4])):
        if w in first or (w & 0xFFFFF000) in first and masked(w) in first:
            starts.setdefault(masked(w), []).append(i * 4)
    found = {}
    for name, (n, head, want) in ROUTINES.items():
        found[name] = [f'{BASE + at:08X}' for at in starts.get(head, []) if at + 4 * n <= len(data)
                       and digest(struct.unpack_from(f'<{n}I', data, at)) == want]
    return found


def channels(data, select):
    """The table adc_select indexes: its sixth word loads it from the literals behind it."""
    at = int(select, 16) - BASE + 5 * 4
    literal = at + 8 + (stock_battery.word(data, at) & 0xFFF)
    table = stock_battery.word(data, literal) - BASE
    if not 0 <= table <= len(data) - 40:
        return None
    return list(struct.unpack_from('<10I', data, table))


def scan(path):
    data = Path(path).read_bytes()
    board, model = stock_card.identity(data)
    found = routines(data) if board else {}
    vibra = stock_battery.eelite_block(data, 147) if board else None
    return {'file': str(path), 'model': model, 'board': board, 'routines': found,
            'channels': channels(data, found['adc_select'][0]) if found.get('adc_select') else None,
            'vibra': vibra and {k: vibra[k] for k in VIBRA}}


def check(result):
    if not result['board']:
        print('SKIP', result['file'], 'has no SGOLD model string', file=sys.stderr)
        return []
    problems = [f'no {name} like the S66\'s' for name, at in result['routines'].items() if not at]
    if result['channels'] != CHANNELS:
        problems.append(f'ADC channels {result["channels"]}')
    if result['vibra'] != VIBRA:
        problems.append(f'EELITE block 147 {result["vibra"]}')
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
