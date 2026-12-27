#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Measure ARM busy time and speaker quality for one automatic file playback."""
import argparse
import os
import re
import sys
import time
from pathlib import Path

from flac_dsp_test import EMU, ROOT, Phone, audio, emu, run, sine_purity
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import phone_sleep  # noqa: E402


def check(a):
    os.environ['PMB887X_MEMORY_TIMING'] = '1'
    base = os.getenv('FW89_FULLFLASH_' + a.board.upper())
    if not base:
        return 77
    work = ROOT / 'build' / (a.board + '-debug') / a.name
    data = work / 'data'
    data.mkdir(parents=True, exist_ok=True)
    (data / 'fw89var').mkdir(exist_ok=True)
    cfg = data / 'fw89var' / 'fw89-test.cfg'
    cfg.write_text(f'audio.dsp_decoders = {int(not a.arm)}\n')
    filename = 'tone.' + a.codec
    codec = 'libmp3lame' if a.codec == 'mp3' else 'aac'
    channels = 1 if a.rate == 16000 else 2
    run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
         f'sine=frequency=997:sample_rate={a.rate}:duration=10', '-ac', channels,
         '-c:a', codec, '-b:a', '128k' if channels == 2 else '48k', data / filename])
    flash = work / 'test.bin'
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--debug', '--board', a.board,
         '--base', Path(base).resolve(), '--data-dir', data, '--out', flash])
    ph = Phone(a.name)
    path = '/data/' + filename
    try:
        run(EMU + ['start', a.name, '--device', 'siemens-' + a.board, '--flash', flash,
                   '--serial', '--gsm', 'off', '--wav'])
        if not emu('wait', a.name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180):
            raise RuntimeError('boot')
        _, info = ph.decode(path, timing=True)
        if not isinstance(info, dict) or info['backend'] != f'helix-{a.codec}':
            raise RuntimeError(f'automatic decoder {info}')
        phone_sleep(a.name, 1)
        if not ph.cmd('fw89 cpu-info reset', 'cpu-info: reset'):
            raise RuntimeError('clock reset')
        if ph.cmd('fw89 play ' + path, 'play: ') != 'play: 0':
            raise RuntimeError('play')
        for _ in range(120):
            time.sleep(0.5)
            if ph.state() == 'stopped':
                break
        else:
            raise RuntimeError('playback timeout')
        busy = ph.cmd('fw89 cpu-info', 'cpu-info: running ')
        fir = ph.cmd('fw89 dsp-info', 'dsp-info: fir ')
        print(busy, fir, flush=True)
        m = re.search(r'samples=(\d+) fallback=(\d+) errors=(\d+)', fir or '')
        if not busy or not m or (int(m[1]) > 0) == a.arm or int(m[2]) or int(m[3]):
            raise RuntimeError('unexpected filter activity')
        if 'underruns=0' not in (ph.cmd('fw89 dsp-info', 'dsp-info: pcm ') or ''):
            raise RuntimeError('PCM underrun')
    finally:
        emu('stop', a.name)
    rate, x = audio.read_wav(ROOT / 'build/run' / a.name / 'audio.wav')
    if a.board in ('s75', 's68', 'c81'):
        x = x[int(2.5 * rate):]
    spans = [s for s in audio.tone_spans(x, rate, 997) if s.end - s.start > 7]
    if len(spans) != 1 or any(g[1] > 5 for g in spans[0].gaps):
        raise RuntimeError('interrupted tone')
    seg = x[int(rate * spans[0].start):int(rate * spans[0].end)]
    freq = audio.dominant_frequency(seg, rate)
    purity = sine_purity(seg[:, 0] if seg.ndim > 1 else seg, rate, freq)
    print(f'capture {freq:.2f} Hz purity {purity:.5f}')
    if abs(freq - 997) > 10 or purity < 0.98:
        raise RuntimeError('distorted tone')
    print('PASS', a.name)
    return 0


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'], required=True)
    parser.add_argument('--rate', type=int, choices=[16000, 22050, 24000], required=True)
    parser.add_argument('--codec', choices=['aac', 'm4a', 'mp3'], default='aac')
    parser.add_argument('--arm', action='store_true')
    args = parser.parse_args()
    args.name = f'filefir-{args.board}-{args.codec}-{args.rate}-{"arm" if args.arm else "auto"}'
    sys.exit(check(args))
