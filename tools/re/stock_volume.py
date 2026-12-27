#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How loud an SGOLD stock plays on the loudspeaker, read from its audio routing script (facts only:
doc/hw/sgold-board-facts.md, facts 34-37).

    tools/re/stock_volume.py FULLFLASH...           one JSON object per file
    tools/re/stock_volume.py --check FULLFLASH...   also compare with tools/boardgen/r65_stock.py

Simulates the script's "on" entry (tools/audio_scripts.py) for the route that melodies and the media
player take, at every volume step and at the synth's and the PCM player's rates. No emulator.
steps     register 50 (AMPLIFIER_GAIN_4_5) at each step above mute, quietest first
level     the first word of the DSP's command 28 at the loudest step
limiters  the limiter records (types 42 and 46) in the DSP's chain
filter    the chain's response in dB at some frequencies, at 16 and 32 kHz
--check fails on other steps, another level or number of limiters, and where FW89's filter lets more
through than the stock's: the S66's for a board without a filter of its own.
"""
import argparse
import cmath
import json
import math
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/boardgen')]
import audio_scripts  # noqa: E402
import eeprom  # noqa: E402
import r65_stock  # noqa: E402
import stock_bootsvc  # noqa: E402

RATES = {16000: 'P16', 32000: 'P32'}
MUTE = 0xB9
FREQUENCIES = (200, 300, 400, 500, 630, 800, 1000, 1250, 1600, 2000, 3150, 5000, 7000)
# FW89's filter may exceed the stock's by this much, and by more far below the passband.
SLACK, SLACK_LOW, LOW = 0.8, 6, -30
# The filter that FW89's image carries, the S66's, as its response: phones without one of their own
# must have it. Rounded to whole dB: a comparison, not a copy.
S66_FILTER = {16000: (-19, -12, -8, -7, -9, -14, -14, -6, -2, 0, 0, 1, 1),
              32000: (-21, -14, -10, -8, -9, -15, -8, -4, -1, 0, 1, 1, 1)}


# Their one limiter has parameters FW89 doesn't have; the S66's two come close (fact 36).
OTHER_LIMITER = ('sl65', 'sk65')


def response(words, rate, frequencies=FREQUENCIES):
    """dB of the filter record's two sections: b1/2, a1/2, b2, a2, b0 each, Q15."""
    c = [(w - 0x10000 if w & 0x8000 else w) / 32768 for w in words]
    out = []
    for f in frequencies:
        z, h = cmath.exp(-2j * math.pi * f / rate), 1
        for b1, a1, b2, a2, b0 in (c[:5], c[5:]):
            h *= (b0 + 2 * b1 * z + b2 * z * z) / (1 + 2 * a1 * z + a2 * z * z)
        out.append(20 * math.log10(max(abs(h), 1e-6)))
    return out


def play(script, step, rate='P16'):
    """The script's DSP and PMIC writes for a melody or song on the loudspeaker, None: no such step."""
    speech = script.selectors[script.sel_index('VolSpeech')][1]
    sel = audio_scripts.parse_sel(
        ['DL_Dest=Speaker', 'DL_PCM0_S=SYN_ADPCM', 'AudioMode=Ringing', f'SMPCM0={rate}',
         f'VolPlayer={step}', f'VolSpeech={min(step, len(speech) - 1)}', 'ASP=ASP_OFF'], script.selectors)
    sim = audio_scripts.Sim(script, sel)
    try:
        return sim.run(script.entries['on'])
    except audio_scripts.ScriptError:
        return None


def last(events, kind, reg):
    return next((e for e in reversed(events) if e[0] == kind and e[1] == reg), None)


def volume(script):
    steps, loudest = [], None
    for step in range(len(script.selectors[script.sel_index('VolPlayer')][1])):
        events = play(script, step)
        gain = events and last(events, 'pmic', 0x50)
        if not gain:
            break
        if gain[2] != MUTE:
            loudest = step
            steps.append(gain[2])
    if not steps:
        raise ValueError('the script has no loudspeaker steps')
    result = {'steps': steps, 'filter': {}}
    for rate, name in RATES.items():
        events = play(script, loudest, name)
        records = [e[3] for e in events if e[0] == 'dsp' and e[1] == 43 and len(e[3]) > 1]
        result['filter'][rate] = [round(v, 1) for v in response(
            next(r[2:] for r in records if r[1] & 0x7F == 0x2F), rate)]
        result['limiters'] = sum(r[1] & 0x7F in (0x42, 0x46) for r in records)
        result['level'] = last(events, 'dsp', 40)[3][0]
    # Command 29's words: the default, the minimum and the maximum of each.
    result['scale'] = script.words[script.scaling:script.scaling + 6]
    return result


def calibration(script, data):
    """Command 29's words on the phone of DATA: each of EELITE block 0x42's first two within the
    script's limits, or the script's default (audio_routing_get_volume, S66 v34 A1021F68)."""
    default, low, high = (script.words[script.scaling + i:script.scaling + i + 2] for i in (0, 2, 4))
    for start, size, _ in stock_bootsvc.partitions(data):
        block = eeprom.find(data[start:start + size], 0x42, False)
        if block:
            words = struct.unpack_from('<2H', block[0])
            return [w if a <= w <= b else d for w, a, b, d in zip(words, low, high, default)]
    return list(default)


def check(board, got):
    problems = []
    steps = list(r65_stock.R65_SPEAKER[board][1])
    if got['steps'] != steps:
        problems.append(f'steps {bytes(got["steps"]).hex(" ")}, R65_SPEAKER {bytes(steps).hex(" ")}')
    dsp = r65_stock.R65_SPEAKER_DSP.get(board, (0x4000, 2))
    if got['level'] != dsp[0] or (got['limiters'] != dsp[1] and board not in OTHER_LIMITER):
        problems.append(f'level {got["level"]:04X} and {got["limiters"]} limiters, FW89 {dsp[0]:04X} and {dsp[1]}')
    low, high, low2, high2 = r65_stock.R65_AUDIO_SCALE[board]
    if got['scale'] != [0x2000, 0x2000, low, low2, high, high2]:
        problems.append('command 29 %s, FW89 has other limits' % ' '.join(f'{w:04X}' for w in got['scale']))
    for rate, stock in got['filter'].items():
        own = r65_stock.speaker_filter(board, rate)
        if own is None:
            if any(abs(a - b) > 0.6 for a, b in zip(stock, S66_FILTER[rate])):
                problems.append(f'another filter than the S66\'s at {rate} Hz, and FW89 has none for it')
            continue
        over = [(f, a - b) for f, a, b in zip(FREQUENCIES, response(own, rate), stock)
                if a - b > (SLACK if b > LOW else SLACK_LOW)]
        problems += [f'FW89\'s filter at {rate} Hz is {d:.1f} dB above the stock\'s at {f} Hz' for f, d in over]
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
        if model not in r65_stock.R65_SPEAKER:
            print('SKIP', path, 'has no SGOLD model string', file=sys.stderr)
            continue
        # Some images hold two: for mobile type 0 and for the phone's own.
        scripts = audio_scripts.find_sgold_scripts(data)
        if not scripts:
            print('SKIP', path, 'has no audio script of a known header', file=sys.stderr)
        for script in scripts:
            got = volume(script)
            shown = {**got, 'steps': bytes(got['steps']).hex(' ').upper(), 'level': f'{got["level"]:04X}',
                     'scale': [f'{w:04X}' for w in got['scale']]}
            print(json.dumps({'file': str(path), 'board': model, 'type': script.type,
                              'script': f'{audio_scripts.FLASH_BASE + script.offset:08X}', **shown}), flush=True)
            if args.check:
                problems += check(model, got)
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
