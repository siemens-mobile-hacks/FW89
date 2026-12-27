#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The microphone through audiod's capture (doc/audiod.md "Capture") on the emulated EL71 or E71:
tools/emu/micfeed.py feeds two tones, `fw89 mic SECONDS RATE FILE` captures them at 16 and 8 kHz
onto the card. Passes when every 20 ms block arrived (no time step over 30 ms, none dropped), the
DSP's own blocks came on time and none was lost, a play request meanwhile was refused (-EBUSY),
the stop ended the capture, and the files hold what was fed: at 16 kHz the 6 kHz tone as strong as
the 1 kHz one, which 8 kHz samples can't carry, and no offset. A single late read is no gap
(audiod's ring times it by its successor); `fw89 mic 4 stall` then loses blocks on purpose (a
reader 300 ms behind a 4-block ring), which must show as dropped and as a gap."""
import argparse
import math
import os
import re
import subprocess
import sys
import threading
import time
import wave
from pathlib import Path

import numpy as np

import files_test
import uidemo
from flac_dsp_test import ROOT, run


TONES = (300, 1000, 6000)


def start_mic(name, board, flash, mic, *extra, tones=(1000,), level=-12):
    """Boots with the microphone fed from mic, which a micfeed process appends to; its Popen."""
    uidemo.emu_ok('stop', name)
    feed = subprocess.Popen([sys.executable, str(ROOT / 'tools/emu/micfeed.py'), str(mic),
                             '--rate', '16000', '--freq', *map(str, tones), '--level', str(level)],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not uidemo.emu_ok('start', name, '--device', f'siemens-{board}', '--flash', flash,
                         '--serial', '--mic', mic, *extra):
        feed.kill()
        return None
    return feed


def mic(name, what, limit):
    if not uidemo.emu_ok('serial', name, '--send', f'fw89 mic {what}\r', '--expect',
                         r'mic: (PASS|FAIL)', '--timeout', limit):
        raise ValueError(f'fw89 mic {what} did not finish')


def accessory(name, what):
    uidemo.emu_ok('mon', name, 'qom-set', '/machine/peripheral/IO_CONNECTOR', 'accessory', what)


def check_headset(log, files):
    """The headset's own recording has both tones and no gap; a pull or a plug in the middle is one
    gap of less than half a second, and the tones are there after it."""
    print(''.join(l for l in log.splitlines(True) if l.startswith(('mic: ', 'audiod: capture'))))
    if log.count('audiod: capture moved 0') != 2 or log.count('mic: PASS') != 3:
        raise ValueError('a headset did not move the capture')
    runs = [tuple(map(int, m)) for m in re.findall(
        r'\d+ Hz, (\d+) blocks over (\d+) ms, gaps (\d+) \(max (\d+) ms\), dropped (\d+)', log)]
    (blocks, _, gaps, _, dropped), *moves = runs
    if (blocks, gaps, dropped) != (250, 0, 0):
        raise ValueError(f'the headset: {blocks} blocks, {gaps} gaps, {dropped} dropped')
    for blocks, _, gaps, longest, dropped in moves:
        if not 1 <= gaps <= 2 or longest > 500 or dropped:
            raise ValueError(f'a change: {gaps} gaps (max {longest} ms), {dropped} dropped')
    for name in ('headset.wav', 'pulled.wav', 'plugged.wav'):
        levels, offset = tones_in(files / name, 16000)
        print(f'mic: {name}: ' + ', '.join(f'{t} Hz {v:.1f} dBFS' for t, v in levels.items()) +
              f', offset {offset:.1f}')
        if min(levels.values()) < -40 or max(levels.values()) - min(levels.values()) > 2 or \
                abs(offset) > 20:
            raise ValueError(f'{name} does not hold the tones fed')


def tones_in(path, rate):
    """{tone: its level in dBFS}, the offset and the strongest other frequency of a recording."""
    with wave.open(str(path)) as w:
        if (w.getframerate(), w.getnchannels(), w.getsampwidth()) != (rate, 1, 2):
            raise ValueError(f'{path.name}: {w.getparams()}')
        x = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(float)[rate:]
    n = rate // 2  # 2 Hz a bin
    parts = [np.abs(np.fft.rfft(x[i:i + n] * np.hanning(n))) for i in range(0, len(x) - n, n)]
    amp = np.median(parts, 0) * 4 / n
    return {t: 20 * math.log10(max(amp[t // 2], 1e-3) / 32768) for t in TONES if t < rate / 2}, \
        x.mean()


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
    card = work / 'card.img'
    files_test.TREE = []
    files_test.make_card(card)
    feed = start_mic(a.name, a.board, flash, work / 'mic.wav', '--sdcard', card, tones=TONES,
                     level=-20)
    try:
        if not feed or not uidemo.emu_ok('wait', a.name, '--serial', r'fw89_main: ui -?\d+',
                                         '--timeout', 240):
            raise ValueError('boot failed')
        for what, limit in ((f'{a.seconds} 16000 /card/wide.wav', 60 + 3 * a.seconds),
                            ('5 8000 /card/narrow.wav', 75), ('4 stall', 60)):
            mic(a.name, what, limit)
        plain = len(log.read_text(errors='replace'))
        # Or a headset takes the console's lines (doc/hw/accessory.md fact 14).
        uidemo.emu_ok('serial', a.name, '--send', r'fw89 audio keep-uart\r', '--expect',
                      'audio: keep-uart', '--timeout', 15)
        accessory(a.name, 'headset-stereo')
        for _ in range(3):  # the console's own characters disturb the headset's lines
            uidemo.emu_ok('serial', a.name, '--send', 'fw89 audio status\r', '--expect',
                          r'output=\w+', '--timeout', 30)
            time.sleep(1)
        mic(a.name, '5 16000 /card/headset.wav', 75)
        print('mic: the headset is pulled and plugged in while it records')
        for plugged, what in (('data-cable', 'pulled'), ('headset-stereo', 'plugged')):
            threading.Timer(5, accessory, (a.name, plugged)).start()
            mic(a.name, f'12 16000 /card/{what}.wav', 120)
        text = log.read_text(errors='replace')
        moved, text = text[plain:], text[:plain]
    finally:
        uidemo.emu_ok('stop', a.name)
        if feed:
            feed.kill()
    lines = [l.strip() for l in text.splitlines() if l.startswith('mic: ')]
    for line in lines:
        print(line)
    runs = [re.search(r'(\d+) Hz, (\d+) blocks over (\d+) ms, gaps (\d+) \(max (\d+) ms\), '
                      r'dropped (\d+)', l) for l in lines if 'gaps' in l]
    dsp = [re.search(r'DSP at (\d+) Hz: (\d+) blocks, late (\d+), lost (\d+)', l)
           for l in lines if 'DSP' in l]
    if len(runs) != 3 or len(dsp) != 3 or not all(runs + dsp) or lines.count('mic: PASS') != 3:
        raise ValueError('capture failed')
    _, _, _, gaps, max_gap, dropped = map(int, runs.pop().groups())
    if not dropped or not gaps or max_gap < 40:
        raise ValueError(f'stall: {dropped} dropped, {gaps} gaps (max {max_gap} ms): loss unseen')
    files_test.card_files(ROOT / 'build/run' / a.name / 'sdcard.img', work / 'after')
    for m, d, rate, seconds, name in zip(runs, dsp, (16000, 8000), (a.seconds, 5),
                                         ('wide.wav', 'narrow.wav')):
        at, blocks, span, gaps, _, dropped = map(int, m.groups())
        if (at, blocks, gaps, dropped) != (rate, seconds * 50, 0, 0):
            raise ValueError(f'{at} Hz: {blocks} blocks, {gaps} gaps, {dropped} dropped')
        if abs(span - (blocks - 1) * 20) > 40:
            raise ValueError(f'{blocks} blocks over {span} ms')
        at, _, late, lost = map(int, d.groups())
        if (at, late, lost) != (rate, 0, 0):
            raise ValueError(f'the DSP at {at} Hz: {late} blocks late, {lost} lost')
        levels, offset = tones_in(work / 'after' / name, rate)
        print(f'mic: {name}: ' + ', '.join(f'{t} Hz {v:.1f} dBFS' for t, v in levels.items()) +
              f', offset {offset:.1f}')
        if min(levels.values()) < -40 or max(levels.values()) - min(levels.values()) > 2 or \
                abs(offset) > 20:
            raise ValueError(f'{name} does not hold the tones fed')
    check_headset(moved, work / 'after')
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError) as e:
        sys.exit(f'FAIL {e}')
