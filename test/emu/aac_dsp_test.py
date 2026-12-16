#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""AAC and M4A on TeakLite. Require the ARM decoder's PCM and real DSP completions.

Use GSM off so the packet channel cannot claim the staging area during a hash
comparison. The separate playback pass allows the player's reserve safeguard.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

from flac_dsp_test import EMU, PCMDEC, ROOT, Phone, audio, emu, run, sine_purity

FW = [sys.executable, ROOT / 'tools/fw89.py']
INFO = re.compile(r'dsp-info: aac rotations=(\d+) fallback=(\d+) errors=(\d+) slices=(\d+)')


def fixture(data, name, rate, channels, duration):
    path = data / name
    source = f'sine=frequency=997:sample_rate={rate}:duration={duration}'
    if name == 'silence.aac':
        source = 'anullsrc=r=44100:cl=stereo:d=1'
    if name == 'bursts.aac':
        # Abrupt attacks and long stretches of zero coefficients between them.
        source += ",volume='lt(mod(t,0.4),0.07)':eval=frame"
    run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
         source, '-ac', channels,
         '-c:a', 'aac', '-b:a', '128k' if channels == 2 else '48k', '-aac_pns', 0, path])
    pcm = data.parent / 'reference.pcm'
    ref = run([PCMDEC, '-o', pcm, path], stdout=subprocess.PIPE)
    expected = (json.loads(ref.stdout)['decoded'], hashlib.sha256(pcm.read_bytes()).hexdigest())
    ref = run([PCMDEC, '-A', 0, path], stdout=subprocess.PIPE)
    result = json.loads(ref.stdout)
    if name == 'bursts.aac' and not result['aac_short']:
        raise AssertionError('burst fixture did not exercise short IMDCT blocks')
    return '/data/' + name, expected, result['backend'], result['aac_rotations'], result['aac_slices']


def check(a, base):
    work = ROOT / 'build' / (a.board + '-debug') / 'aac-dsp-test'
    data = work / 'data'
    data.mkdir(parents=True, exist_ok=True)
    compact = a.board in ('s75', 's68')
    duration = 5 if compact else 2
    streams = [fixture(data, 'tone.aac', 44100, 2, duration),
               fixture(data, 'mono.m4a', 16000, 1, 1),
               fixture(data, 'silence.aac', 44100, 2, 1),
               fixture(data, 'bursts.aac', 44100, 2, 2)]
    flash = work / 'test.bin'
    run(FW + ['flash', '--board', a.board, '--debug', '--base', Path(base).resolve(),
              '--data-dir', data, '--out', flash])
    ph = Phone(a.name)
    try:
        run(EMU + ['start', a.name, '--device', 'siemens-' + a.board, '--flash', flash,
                   '--serial', '--gsm', 'off', '--wav'])
        if not emu('wait', a.name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180):
            return 'boot'
        for path, expected, backend, count, slices in streams:
            pcm, result = ph.decode(path)
            stats = ph.cmd('fw89 dsp-info', r'dsp-info: aac ')
            print(f'aac {path} PCM {pcm} {result} {stats}', flush=True)
            if pcm != expected or result['backend'] != backend:
                return f'{path} expected {backend} PCM {expected}'
            m = INFO.search(stats or '')
            if path.endswith('silence.aac'):
                if count or slices:
                    return f'{path} expected no transforms'
            elif not count or not slices:
                return f'{path} expected DSP work'
            if not m or tuple(map(int, m.groups())) != (count, 0, 0, slices):
                return f'{path} expected {count} rotations and {slices} slices without refusals'
        path, expected, _, count, _ = streams[0]
        pcm, result = ph.decode(path, 'pvaac')
        if pcm != expected:
            return f'ARM PCM {pcm} {result}, expected {expected}'
        for backend in ('pvaac', 'aac-dsp'):
            _, result = ph.decode(path, backend, timing=True)
            print(f'aac time {result}', flush=True)
            if not isinstance(result, dict) or result['backend'] != backend:
                return f'timing {backend}'
            if backend == 'aac-dsp' and (result['dsp_frames'] != count or result['dsp_refused']):
                return 'rotation refused during timing'
        err, _ = ph.play(path, 'aac-dsp')
        if err:
            return err
        stats = ph.cmd('fw89 dsp-info', r'dsp-info: aac ')
        print(f'aac after play {stats}', flush=True)
        m = INFO.search(stats or '')
        if not m or not count < int(m[1]) <= 2 * count or int(m[2]) or int(m[3]):
            return 'DSP rotations during playback'
    finally:
        emu('stop', a.name)
    rate, x = audio.read_wav(ROOT / 'build/run' / a.name / 'audio.wav')
    # The compact speaker graph fades in for ~2 seconds (dsp-audio-s75.md, fact 14).
    if compact:
        x = x[int(rate * 2.5):]
    spans = [s for s in audio.tone_spans(x, rate, 997) if s.end - s.start > 1.9]
    if len(spans) != 1:
        return 'missing continuous tone'
    span = spans[0]
    segment = x[int(span.start * rate):int(span.end * rate)]
    freq = audio.dominant_frequency(segment, rate)
    purity = sine_purity(segment[:, 0] if segment.ndim > 1 else segment, rate, freq)
    gap_ms = max((gap[1] for gap in span.gaps), default=0)
    print(f'aac playback {freq:.1f} Hz, purity {purity:.4f}, longest gap {gap_ms:.1f} ms')
    if abs(freq - 997) > 10 or purity < 0.98 or gap_ms > 5:
        return 'tone distorted, repeated or dropped samples'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=('el71', 'e71', 's75', 's68'), default='el71')
    parser.add_argument('--name', default='aac-dsp')
    parser.add_argument('--base')
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    base = a.base or os.getenv('FW89_FULLFLASH_' + a.board.upper())
    if not base:
        return 77
    if not a.no_build:
        run(['cmake', '-S', 'test/host', '-B', 'build/host'])
        run(['cmake', '--build', 'build/host', '--target', 'pcmdec'])
        run(FW + ['build', '--board', a.board, '--debug'])
    failure = check(a, base)
    print(f'FAIL {a.board} {failure}' if failure else f'PASS {a.board} aac-dsp')
    return int(bool(failure))


if __name__ == '__main__':
    sys.exit(main())
