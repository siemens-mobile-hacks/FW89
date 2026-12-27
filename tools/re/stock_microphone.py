#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD stock's way from the microphone for its voice recorder, from its audio routing script
(facts only: doc/hw/sgold-board-facts.md, fact 38).

    tools/re/stock_microphone.py FULLFLASH...           one JSON object per file
    tools/re/stock_microphone.py --check FULLFLASH...   also compare with tools/boardgen/r65_stock.py

Simulates the script's "on" entry (tools/audio_scripts.py) for the recorder on the phone's own
microphone and its "off" after it. No emulator; test/emu/sgold_mic.py compares what FW89 sends.
gain     register 4A
front    words 2 and 4 of the DSP's command 2C
clock    word 10 of command 25
levels   the gain records (types 13, 15, 16) of the DSP's chain, 0 without one
gate     the header of record 11 where it doesn't have the next number, and its last two words
filter   the response of record 08 in dB
--check fails on any other value, and on a filter of FW89's more than 1 dB off from 200 Hz up.
"""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/boardgen'), str(ROOT / 'tools/re')]
import audio_scripts  # noqa: E402
import r65_stock  # noqa: E402
from stock_volume import response  # noqa: E402

FREQUENCIES = (200, 300, 400, 500, 700, 1000, 1500, 2000, 2500, 3000, 3400)
# The S66's filter, which phones without one of their own must have, in whole dB: not a copy.
S66_FILTER = (-7, -1, 1, 2, 2, 2, 2, 2, 1, -2, -9)
SLACK = 1
SUPPLY2 = 0x0D  # register 07 with the light on
ROUTE = ('UL_Source=IntMic', 'VoiceMemo=RecAmr', 'AudioMode=VM_Only', 'MicMute=MuteOff', 'ASP=ASP_OFF')


def requests(script, legacy_supply=False, earlier=0):
    """The writes of the recorder's "on" and of the "off" after it, behind so many EARLIER recordings:
    the PMIC's shadows keep what those left."""
    sim = audio_scripts.Sim(script, audio_scripts.parse_sel(list(ROUTE), script.selectors),
                            vlpreg_legacy=legacy_supply)
    sim.shadow[0x07] = SUPPLY2
    for _ in range(earlier):
        sim.run(script.entries['on'])
        sim.run(script.entries['off'])
    before = len(sim.events)
    on = sim.run(script.entries['on'])[before:]
    return on, sim.run(script.entries['off'])[before + len(on):]


def last(events, kind, reg):
    return next(e for e in reversed(events) if e[0] == kind and e[1] == reg)


def microphone(script):
    on, _ = requests(script)
    records = [e[3] for e in on if e[0] == 'dsp' and e[1] == 43]
    levels, gate, words, number = [0, 0, 0], None, None, 0
    for r in records[max(i for i, r in enumerate(records) if r[1] == 1) + 1:]:
        kind = r[1] & 0x7F
        if kind in (0x13, 0x15, 0x16):
            levels[(0x13, 0x15, 0x16).index(kind)] = r[2]
        elif kind == 0x11:
            gate = (0 if r[1] >> 8 == number else r[1], *r[4:6])
        elif kind == 0x08:
            words = r[2:]
        number += r[1] >> 8 == number
    front = last(on, 'dsp', 44)[3]
    return {'gain': last(on, 'pmic', 0x4A)[2], 'front': (front[1], front[3]),
            'clock': last(on, 'dsp', 37)[3][9], 'levels': tuple(levels), 'gate': gate}, words


def check(board, got, words):
    own = r65_stock.R65_MICROPHONE[board]
    problems = [f'{key} {got[key]}, R65_MICROPHONE {own[key]}' for key in got if got[key] != own[key]]
    stock = response(words, 8000, FREQUENCIES)
    mine = r65_stock.microphone_filter(board)
    mine = response(mine, 8000, FREQUENCIES) if mine else S66_FILTER
    problems += [f'the filter is {a - b:+.1f} dB off at {f} Hz'
                 for f, a, b in zip(FREQUENCIES, mine, stock) if abs(a - b) > SLACK]
    return [f'{board}: {p}' for p in problems]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        data = Path(path).read_bytes()
        model = data[0x210:0x218].split(b'\0')[0].decode(errors='replace').lower()
        if model not in r65_stock.R65_MICROPHONE:
            print('SKIP', path, 'has no SGOLD model string', file=sys.stderr)
            continue
        scripts = audio_scripts.find_sgold_scripts(data)
        if not scripts:
            print('SKIP', path, 'has no audio script of a known header', file=sys.stderr)
        for script in scripts:
            got, words = microphone(script)
            shown = {k: [f'{x:04X}' for x in v] if isinstance(v, tuple) else f'{v:02X}' for k, v in got.items()}
            print(json.dumps({'file': str(path), 'board': model, 'type': script.type, **shown,
                              'filter': [round(v, 1) for v in response(words, 8000, FREQUENCIES)]}), flush=True)
            if args.check:
                problems += check(model, got, words)
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
