#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare MP3 synthesis on the phone DSP with the integer model under qemu-arm.

The ARM pvmp3 DCT uses assembly and rounds differently from the host C++ DCT.
Run the model with that DCT and require identical PCM plus actual DSP completions.
Boot without a cell to keep layer 1 from taking over the decoder workspace.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

from flac_dsp_test import EMU, ROOT, Phone, audio, emu, run, sine_purity

MODEL = ROOT / 'build/mp3-model'
FW = [sys.executable, ROOT / 'tools/fw89.py']
INFO = re.compile(r'dsp-info: mp3 granules=(\d+) fallback=(\d+) errors=(\d+) slices=(\d+)')


def prepare():
    run(['cmake', '-S', 'test/arm/audio', '-B', MODEL, '-G', 'Ninja',
         f'-DCMAKE_TOOLCHAIN_FILE={ROOT}/test/arm/audio/arm926.cmake', '-DFW89_MP3_MODEL=ON',
         *[f'-DFW89_DEC_{c}=OFF' for c in ('WAV', 'AAC', 'AMR', 'VORBIS', 'FLAC')]])
    run(['cmake', '--build', MODEL, '--target', 'pcmdec'])


def fixture(data, rate, channels):
    mp3 = data / f'sine{rate}.mp3'
    run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
         f'sine=frequency=997:sample_rate={rate}:duration=1', '-ac', channels,
         '-c:a', 'libmp3lame', '-b:a', '128k' if channels == 2 else '48k', mp3])
    pcm = data.parent / 'model.pcm'
    result = run(['qemu-arm', '-cpu', 'arm926', MODEL / 'pcmdec.elf', '-M', '0',
                  '-b', 'mp3-dsp', '-o', pcm, mp3], stdout=subprocess.PIPE)
    ref = json.loads(result.stdout)
    return '/data/' + mp3.name, (ref['decoded'], hashlib.sha256(pcm.read_bytes()).hexdigest()), \
        ref['mp3_windows']


def check(a, base):
    work = ROOT / 'build' / (a.board + '-debug') / 'mp3-dsp-test'
    data = work / 'data'
    data.mkdir(parents=True, exist_ok=True)
    streams = [fixture(data, 44100, 2), fixture(data, 16000, 1)]
    # Check the default ARM choices on the same boot, without a forced DSP override.
    automatic = [('sine44100.mp3', 'helix-mp3', 44100, 2),
                 ('sine16000.mp3', 'helix-mp3', 16000, 1),
                 ('mpeg25.mp3', 'pvmp3', 8000, 1),
                 ('mono.aac', 'helix-aac', 16000, 1),
                 ('stereo.m4a', 'helix-m4a', 44100, 2)]
    for name, _, rate, channels in automatic[2:]:
        run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
             f'sine=frequency=997:sample_rate={rate}:duration=1', '-ac', channels,
             '-b:a', '32k' if channels == 1 else '128k', data / name])
    flash = work / 'test.bin'
    run(FW + ['flash', '--board', a.board, '--debug', '--base', Path(base).resolve(),
              '--data-dir', data, '--no-samples', '--out', flash])
    ph = Phone(a.name)
    try:
        run(EMU + ['start', a.name, '--device', 'siemens-' + a.board, '--flash', flash,
                   '--serial', '--gsm', 'off', '--wav'])
        if not emu('wait', a.name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180):
            return 'boot'
        for name, backend, rate, channels in automatic:
            pcm, auto = ph.decode('/data/' + name)
            if not pcm or auto['backend'] != backend or auto['dsp_frames']:
                return f'{name} automatic selection {auto}'
            frames, digest = pcm
            if not rate <= frames <= rate + 2048 or digest == hashlib.sha256(
                    bytes(2 * channels * frames)).hexdigest():
                return f'{name} short, long or silent decode {pcm}'
        for path, expected, windows in streams:
            pcm, result = ph.decode(path, 'mp3-dsp')
            stats = ph.cmd('fw89 dsp-info', r'dsp-info: mp3 ')
            print(f'mp3 {path} PCM {pcm} {result} {stats}', flush=True)
            m = INFO.search(stats or '')
            slices = 15 * windows  # six DCT commands and nine two-slot windows
            if not m or tuple(map(int, m.groups())) != (windows, 0, 0, slices) or not windows:
                return f'{path} expected {windows} channel granules and {slices} clean commands'
            if not isinstance(result, dict) or result['slices'] != slices:
                return f'{path} command counters disagree'
            if pcm != expected or result['backend'] != 'mp3-dsp':
                return f'{path} expected mp3-dsp PCM {expected}'
        for backend in ('pvmp3', 'mp3-dsp'):
            _, result = ph.decode(streams[0][0], backend, timing=True)
            print(f'mp3 time {result}', flush=True)
            if not isinstance(result, dict) or result['backend'] != backend:
                return f'timing {backend}'
            if backend == 'mp3-dsp' and (result['dsp_frames'] != streams[0][2] or
                                         result['dsp_refused']):
                return 'MP3 DSP refused during timing'
        err, _ = ph.play(streams[0][0], 'mp3-dsp')
        if err:
            return err
        stats = ph.cmd('fw89 dsp-info', r'dsp-info: mp3 ')
        print(f'mp3 after play {stats}', flush=True)
        m = INFO.search(stats or '')
        # While playing, low PCM reserve can send some chunks directly to the ARM.
        if not m or not streams[0][2] < int(m[1]) <= 2 * streams[0][2] or int(m[2]) or int(m[3]):
            return 'DSP granules during playback'
    finally:
        emu('stop', a.name)
    rate, x = audio.read_wav(ROOT / 'build/run' / a.name / 'audio.wav')
    spans = [s for s in audio.tone_spans(x, rate, 997) if s.end - s.start > 0.9]
    if len(spans) != 1:
        return 'missing one-second tone'
    span = spans[0]
    segment = x[int(span.start * rate):int(span.end * rate)]
    freq = audio.dominant_frequency(segment, rate)
    purity = sine_purity(segment[:, 0] if segment.ndim > 1 else segment, rate, freq)
    gap_ms = max((gap[1] for gap in span.gaps), default=0)
    print(f'mp3 playback {freq:.1f} Hz, purity {purity:.4f}, longest gap {gap_ms:.1f} ms')
    if abs(freq - 997) > 10 or purity < 0.98 or gap_ms > 5:
        return 'tone distorted, repeated or dropped samples'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=('el71', 'e71', 's75', 's68'), default='el71')
    parser.add_argument('--name', default='mp3-dsp')
    parser.add_argument('--base')
    parser.add_argument('--prepare', action='store_true')
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    if a.prepare:
        prepare()
        return 0
    base = a.base or os.getenv('FW89_FULLFLASH_' + a.board.upper())
    if not base:
        return 77
    if not a.no_build:
        prepare()
        run(FW + ['build', '--board', a.board, '--debug'])
    failure = check(a, base)
    print(f'FAIL {a.board} {failure}' if failure else f'PASS {a.board} mp3-dsp')
    return int(bool(failure))


if __name__ == '__main__':
    sys.exit(main())
