#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""fw89 camera-bench on the emulated EL71 (D140): encode costs of the still sizes, a 320x240
MPEG-4 GOP and AAC-LC sound, with the emulator's memory timing. Prints the bench's lines and
the frame rate they leave room for."""
import argparse
import os
import re
import sys
from pathlib import Path

import video_test as v
from flac_dsp_test import ROOT, run


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--name', default='camera-bench')
    a = p.parse_args()
    os.environ['PMB887X_MEMORY_TIMING'] = '1'
    base = os.getenv('FW89_FULLFLASH_EL71')
    if not base:
        return 77
    work = ROOT / 'build/el71-debug' / Path(a.name).name
    flash, card = work / 'flash.bin', work / 'card.img'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', 'el71', '--debug'])
    (work / 'empty').mkdir(parents=True, exist_ok=True)
    v.make_card(card, work / 'empty')
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--debug', '--board', 'el71',
         '--base', Path(base).resolve(), '--out', flash])
    log = ROOT / 'build/run' / a.name / 'serial.log'
    try:
        if not v.start(a.name, 'el71', flash, card):
            raise ValueError('boot or card mount failed')
        if not v.uidemo.emu_ok('serial', a.name, '--send', r'fw89 camera-bench\r', '--expect',
                               r'camera-bench: (PASS|FAIL)', '--timeout', 600):
            raise ValueError('camera-bench did not finish')
        text = log.read_text(errors='replace')
    finally:
        v.uidemo.emu_ok('stop', a.name)
    lines = [l.strip() for l in text.splitlines() if l.startswith('camera-bench:')]
    for line in lines:
        print(line)
    if 'camera-bench: PASS' not in lines:
        raise ValueError('camera-bench failed')
    video = [tuple(map(int, m.groups())) for m in
             (re.search(r'I-VOP (\d+) ms .* P-VOP (\d+) ms', l) for l in lines) if m]
    audio = [int(m.group(1)) for m in
             (re.search(r'\((\d+) % CPU\)', l) for l in lines) if m]
    if not video or not audio:
        raise ValueError('no video or audio line')
    i_ms, p_ms = max(i for i, _ in video), max(p for _, p in video)
    gop_ms = i_ms + 14 * p_ms
    cpu = (100 - max(audio)) / 100
    print(f'video: a 15-frame GOP costs {gop_ms} ms; with sound '
          f'{15000 * cpu / gop_ms:.1f} frames/s fit on the encoder alone')
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError) as e:
        sys.exit(f'FAIL {e}')
