#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How an SGOLD stock firmware switches the loudspeaker on and clicks its keys, read from its own run
(facts only: doc/hw/sgold-board-facts.md, facts 30-33).

    tools/re/stock_speaker.py FULLFLASH...           one JSON object per file
    tools/re/stock_speaker.py --check FULLFLASH...   also compare with tools/boardgen/r65_stock.py

Boots a copy of each dump in pmb887x-emu on its own phone's device with the PMIC traced, lets the start
melody play and presses three digits on the idle screen.
route   the audio registers written from MONO_CONTROL's last 00 to its 02 (doc/hw/pmic.md), in order,
        and the amplifier gain (50) after it; None when the stock plays no melody (S66) or a muted one
        (gain B9)
click   the registers of a key press
--check fails on another route than R65_SPEAKER's, on another click than FW89's, and on another gain,
except on the phones whose FW89 gain isn't the melody's (S66, S65, CX70).
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools/emu'), str(ROOT / 'tools/boardgen')]
import emu  # noqa: E402
import r65_stock  # noqa: E402

WRITE = re.compile(r'\[\s*([\d.]+)\] \[PMIC\] WRITE\[\d+\] ([0-9A-F]{2}): ([0-9A-F]{2})')
ROUTES = {
    'mono': '5B=72 5C=72 5A=03 59=30 52=72 4F=03 42=02',
    'mixed': '5B=72 5C=72 5A=03 59=30 52=10 4F=05 55=40 56=01 42=02',
    'sirius': '4D=00 5B=7A 5C=72 5A=03 59=30 52=72 4F=03 42=02',
}
CLICK = '44=62 46=67 42=08'
OWN_GAIN = ('s66', 's65', 'cx70')
MUTE = 0x80


def audio(trace):
    return [(float(m[1]), int(m[2], 16), int(m[3], 16)) for m in WRITE.finditer(trace)
            if 0x40 <= int(m[2], 16) <= 0x5F and m[2] != '47']


def text(writes):
    return ' '.join(f'{r:02X}={v:02X}' for _, r, v in writes)


def classify(writes):
    """The melody's route and gain, and the last key click."""
    route = gain = click = None
    on = next((i for i, (_, r, v) in enumerate(writes) if r == 0x42 and v == 2), None)
    if on is not None:
        # The stock first clears every audio register, the last one (55, or 4D on the Sirius) with 00.
        first = on
        while first and not (writes[first - 1][1] == 0x55 and writes[first - 1][2] == 0):
            first -= 1
        route = text(writes[first:on + 1])
        gain = next((v for t, r, v in writes[on:] if r == 0x50 and t - writes[on][0] < 0.5), None)
        if gain is None or gain & 0x3F == 0x39 or '59=30' not in route:
            gain = None
    clicks = [i for i, (_, r, v) in enumerate(writes) if r == 0x42 and v == 8]
    if clicks:
        i = clicks[-1]
        click = text(writes[i - 2:i + 1])
    return {'route': route, 'gain': gain, 'click': click}


def run(path, phone):
    name = f'{ROOT.name}-stock-speaker-{phone}-{os.getpid()}'
    cmd = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='stock-speaker-') as d:
        flash = Path(d) / 'flash.bin'
        shutil.copyfile(path, flash)
        subprocess.run(cmd + ['start', name, '--device', f'siemens-{phone}', '--flash', str(flash),
                              '--trace-io', 'PMIC', '--trace-time'],
                       check=True, cwd=ROOT, stdout=subprocess.DEVNULL)
        try:
            emu.phone_sleep(name, 28)
            for key in '159':
                emu.monitor(name, f'sendkey {key} 300')
                emu.phone_sleep(name, 1.2)
        finally:
            subprocess.run(cmd + ['stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
        trace = ROOT / 'build/run' / name / 'trace.log'
        out = trace.read_text(errors='replace')
        shutil.rmtree(trace.parent, ignore_errors=True)
        return out


def check(phone, got):
    route, gain = r65_stock.R65_SPEAKER[phone]
    problems = []
    # 59 is the DAC's rate: 30 for the melody, 00 for the 8 kHz tone the C6V plays instead.
    if got['route'] and got['route'].replace('59=00', '59=30') != ROUTES[route]:
        problems.append(f'route {got["route"]}, R65_SPEAKER {route}: {ROUTES[route]}')
    if got['gain'] and phone not in OWN_GAIN and got['gain'] != gain:
        problems.append(f'gain {got["gain"]:02X}, R65_SPEAKER {gain:02X}')
    if got['click'] and got['click'] != CLICK:
        problems.append(f'click {got["click"]}, FW89 {CLICK}')
    if not got['route'] and not got['click']:
        problems.append('neither a melody nor a key click')
    return [f'{phone}: {p}' for p in problems]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        with open(path, 'rb') as f:
            model = f.read(0x218)[0x210:].split(b'\0')[0].decode(errors='replace').lower()
        if model not in r65_stock.R65_SPEAKER:
            print('SKIP', path, 'has no SGOLD model string', file=sys.stderr)
            continue
        got = classify(audio(run(path, model)))
        print(json.dumps({'file': str(path), 'board': model, **got}), flush=True)
        if args.check:
            problems += check(model, got)
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
