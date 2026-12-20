#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""fw89 camera-bench on the emulated EL71 (D140): encode costs of the still sizes, video GOPs
(MPEG-4 Part 2 and H.264 at 320x240 and 176x144) and AAC-LC sound, with the emulator's memory
timing. Prints the bench's lines and the frame rates they leave room for, in the emulator and
on the handset (the owner, 2026-12-19: the real ARM is 3 to 4 times slower)."""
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
    p.add_argument('--sections', default='video176 audio',
                   help='camera-bench sections: still video320 video176 audio')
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
        if not v.uidemo.emu_ok('serial', a.name, '--send', f'fw89 camera-bench {a.sections}\r',
                               '--expect', r'camera-bench: (PASS|FAIL)', '--timeout', 1500):
            raise ValueError('camera-bench did not finish')
        text = log.read_text(errors='replace')
    finally:
        v.uidemo.emu_ok('stop', a.name)
    lines = [l.strip() for l in text.splitlines() if l.startswith('camera-bench:')]
    for line in lines:
        print(line)
    if 'camera-bench: PASS' not in lines:
        raise ValueError('camera-bench failed')
    video = [m.groups() for m in (re.search(
        r'video (\d+x\d+) (.+?) (object|pan): I (\d+) ms .*?, P (\d+) ms \(worst (\d+)\)', l)
        for l in lines) if m]
    audio = [int(m.group(1)) for m in (re.search(r'\((\d+) % CPU\)', l) for l in lines) if m]
    cpu = (100 - max(audio, default=0)) / 100
    for size, codec, scene, i_ms, p_ms, worst in video:
        gop_ms = int(i_ms) + 14 * int(p_ms)
        fps = 15000 * cpu / gop_ms
        print(f'video {size} {codec} {scene}: GOP {gop_ms} ms, {fps:.1f} frames/s with sound '
              f'(handset at 3-4x: {fps / 4:.1f}-{fps / 3:.1f})')
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError) as e:
        sys.exit(f'FAIL {e}')
