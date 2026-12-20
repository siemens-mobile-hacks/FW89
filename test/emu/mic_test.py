#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The microphone through audiod's capture (doc/audiod.md "Capture") on the emulated EL71 or E71:
tools/emu/micfeed.py feeds a 1 kHz tone at -12 dBFS, `fw89 mic SECONDS` captures it. Passes when
every 20 ms block arrived (no time step over 30 ms, none dropped), the pitch is 1 kHz, the level
is the tone's, a play request meanwhile was refused (-EBUSY) and the stop ended the capture. A single
late read is no gap (audiod's ring times it by its successor); `fw89 mic 4 stall` then loses
blocks on purpose (a reader 300 ms behind a 4-block ring), which must show as dropped and as a
gap."""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

import uidemo
from flac_dsp_test import ROOT, run


def start_mic(name, board, flash, mic, *extra):
    """Boots with the microphone fed from mic, which a micfeed process appends to; its Popen."""
    uidemo.emu_ok('stop', name)
    feed = subprocess.Popen([sys.executable, str(ROOT / 'tools/emu/micfeed.py'), str(mic),
                             '--rate', '8000', '--freq', '1000', '--level', '-12'],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not uidemo.emu_ok('start', name, '--device', f'siemens-{board}', '--flash', flash,
                         '--serial', '--mic', mic, *extra):
        feed.kill()
        return None
    return feed


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=['el71', 'e71'])
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--name', default='mic')
    p.add_argument('--seconds', type=int, default=10)
    a = p.parse_args()
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        return 77
    work = ROOT / f'build/{a.board}-debug' / Path(a.name).name
    work.mkdir(parents=True, exist_ok=True)
    flash = work / 'flash.bin'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--debug', '--board', a.board,
         '--base', Path(base).resolve(), '--out', flash])
    log = ROOT / 'build/run' / a.name / 'serial.log'
    feed = start_mic(a.name, a.board, flash, work / 'mic.wav')
    try:
        if not feed or not uidemo.emu_ok('wait', a.name, '--serial', r'fw89_main: ui -?\d+',
                                         '--timeout', 240):
            raise ValueError('boot failed')
        if not uidemo.emu_ok('serial', a.name, '--send', f'fw89 mic {a.seconds}\r', '--expect',
                             r'mic: (PASS|FAIL)', '--timeout', 60 + 3 * a.seconds):
            raise ValueError('fw89 mic did not finish')
        if not uidemo.emu_ok('serial', a.name, '--send', 'fw89 mic 4 stall\r', '--expect',
                             r'mic: (PASS|FAIL)', '--timeout', 60):
            raise ValueError('fw89 mic stall did not finish')
        text = log.read_text(errors='replace')
    finally:
        uidemo.emu_ok('stop', a.name)
        if feed:
            feed.kill()
    lines = [l.strip() for l in text.splitlines() if l.startswith('mic: ')]
    for line in lines:
        print(line)
    runs = [re.search(r'(\d+) blocks over (\d+) ms, gaps (\d+) \(max (\d+) ms\), dropped (\d+),'
                      r' peak (\d+), rms (\d+), (\d+) Hz', l) for l in lines if 'blocks' in l]
    if len(runs) != 2 or not all(runs) or lines.count('mic: PASS') != 2:
        raise ValueError('capture failed')
    m, stalled = runs
    _, _, gaps, max_gap, dropped = map(int, stalled.groups()[:5])
    if not dropped or not gaps or max_gap < 40:
        raise ValueError(f'stall: {dropped} dropped, {gaps} gaps (max {max_gap} ms): loss unseen')
    blocks, span, gaps, _, dropped, _, rms, hz = map(int, m.groups())
    if blocks != a.seconds * 50 or gaps or dropped:
        raise ValueError(f'{blocks} blocks, {gaps} gaps, {dropped} dropped: not continuous')
    if abs(span - (blocks - 1) * 20) > 40:
        raise ValueError(f'{blocks} blocks over {span} ms')
    if abs(hz - 1000) > 20:
        raise ValueError(f'pitch {hz} Hz, fed 1000 Hz')
    if rms < 1000:
        raise ValueError(f'rms {rms}: the tone is missing')
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError) as e:
        sys.exit(f'FAIL {e}')
