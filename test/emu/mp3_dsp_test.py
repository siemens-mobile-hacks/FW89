#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""mp3-dsp on the phone (doc/mp3-dsp.md): Helix with the synthesis jobs on the DSP.

The same Helix build (ARM kernels) with the C model of the DSP program runs under qemu-arm; the
phone's PCM must match it exactly with every granule done by the DSP. mp3-dsp must be the
automatic choice for MPEG-1/2 and play a clean tone. Boot without a cell to keep layer 1 from
taking over the decoder workspace.

Direct output (doc/mp3-dsp.md "Direct output"): with the EQ flat, the tone plays without one PCM
block or readback through the ARM; a 22.05 kHz MP3 plays at 22.05 kHz; and a volume change moves
the level as much as it does on the ARM path (the same tone decoded to WAV), at
a level whose digital gain isn't unity, so the DSP's gain is in it.
"""
import argparse
import dataclasses
import hashlib
import math
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

from flac_dsp_test import EMU, ROOT, Phone, audio, emu, run, sine_purity
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402

MODEL = ROOT / 'build/mp3-model'
FW = [sys.executable, ROOT / 'tools/fw89.py']
INFO = re.compile(r'dsp-info: mp3 granules=(\d+) fallback=(\d+) errors=(\d+) slices=(\d+)')
PCM = re.compile(r'dsp-info: pcm blocks=(\d+) requests=\d+ underruns=(\d+) silence=\d+ step=\d+ '
                 r'direct=(\d+) direct_max_us=(\d+) direct_gain=(\d+)')
MP3 = re.compile(r'readback=(\d+) direct=(\d+)')
VOL_HZ, N22_HZ, VOL_LEVEL = 1499, 1201, 12
VOL_DB_TOL = 0.3


def prepare():
    run(['cmake', '-S', 'test/arm/audio', '-B', MODEL, '-G', 'Ninja',
         f'-DCMAKE_TOOLCHAIN_FILE={ROOT}/test/arm/audio/arm926.cmake', '-DFW89_MP3_MODEL=ON',
         *[f'-DFW89_DEC_{c}=OFF' for c in ('WAV', 'AMR', 'VORBIS', 'FLAC')]])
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
    if ref['backend'] != 'mp3-dsp' or ref['mp3_granules'] <= 0:
        raise RuntimeError(f'model decode {ref}')
    return '/data/' + mp3.name, (ref['decoded'], hashlib.sha256(pcm.read_bytes()).hexdigest()), \
        ref['mp3_granules']


def tone_file(path, rate, channels, freq, seconds, codec):
    run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
         f'sine=frequency={freq}:sample_rate={rate}:duration={seconds}', '-ac', channels,
         *codec, path])


def counters(ph):
    out = ph.cmd('fw89 dsp-info', r'dsp-info: pcm ') or ''
    mp3 = ph.cmd('fw89 dsp-info', r'dsp-info: mp3 ') or ''
    p, m = PCM.search(out), MP3.search(mp3)
    if not p or not m:
        return None
    return {'blocks': int(p[1]), 'underruns': int(p[2]), 'direct': int(p[3]),
            'max_us': int(p[4]), 'gain': int(p[5]), 'readback': int(m[1]), 'jobs': int(m[2])}


def status(ph):
    return ph.cmd('fw89 audio status', r'audio: status state=', 15) or ''


def play_volume(ph, path, eq):
    """Plays PATH with EQ at volume 20, then VOL_LEVEL from 2.5 s of it; (error, direct flag)."""
    if ph.cmd(f'fw89 audio eq {eq}', r'audio: eq -?\d+') != 'audio: eq 0' or \
            ph.cmd('fw89 audio vol 20', r'audio: vol -?\d+') != 'audio: vol 0' or \
            ph.cmd(f'fw89 audio play {path}', r'audio: play -?\d+') != 'audio: play 0':
        return f'play {path}', None
    direct = None
    deadline = PhoneDeadline(ph.name, 30)
    while not deadline.expired():
        st = status(ph)
        pos = re.search(r'pos=(\d+)', st)
        direct = re.search(r'direct=(\d)', st) or direct
        if pos and int(pos[1]) >= 2500:
            break
        time.sleep(0.2)
    if ph.cmd(f'fw89 audio vol {VOL_LEVEL}', r'audio: vol -?\d+') != 'audio: vol 0':
        return f'vol {VOL_LEVEL}', None
    deadline = PhoneDeadline(ph.name, 30)
    while ph.state() != 'stopped':
        if deadline.expired():
            return f'{path} did not end', None
        time.sleep(0.5)
    return None, direct and direct[1] == '1'


def tones(x, rate, freq, min_s):
    """The spans of x at FREQ of at least MIN_S, as (start, end) sample indices and the Span.
    They are found within 50 Hz of FREQ, so another tone or a louder play elsewhere doesn't hide
    them (the S75's first play is 40 dB quieter than later ones), then measured unfiltered."""
    m = audio.mono(x)
    spectrum = np.fft.rfft(m)
    spectrum[np.abs(np.fft.rfftfreq(len(m), 1 / rate) - freq) > 50] = 0
    out = []
    for found in audio.tone_spans(np.fft.irfft(spectrum, len(m)), rate, freq):
        a, b = int(found.start * rate), int(found.end * rate)
        for s in audio.tone_spans(x[a:b], rate, freq):
            s = dataclasses.replace(s, start=s.start + a / rate, end=s.end + a / rate)
            sa, sb = int(s.start * rate), int(s.end * rate)
            if s.end - s.start >= min_s and abs(audio.dominant_frequency(x[sa:sb], rate) - freq) < 10:
                out.append((sa, sb, s))
    return out


def volume_steps(x, rate):
    """The level change of each volume play (dB). The step splits a play's tone: a span starts a
    new play unless it starts quieter than the one before ends. Each level is measured inside
    its span, over at most 0.8 s up to 0.1 s before its end: after the gain's ramp, and after the
    rise at the start of an S75 capture."""
    plays = []
    for a, b, _ in tones(x, rate, VOL_HZ, 0.5):
        level = audio.rms_db(audio.mono(x[max(a + rate // 5, b - rate * 9 // 10):b - rate // 10]))
        if plays and level < plays[-1][-1] - 3:
            plays[-1].append(level)
        else:
            plays.append([level])
    return [p[-1] - p[0] if len(p) > 1 else 0.0 for p in plays]


def check(a, base):
    work = ROOT / 'build' / (a.board + '-debug') / 'mp3-dsp-test'
    data = work / 'data'
    (data / 'fw89var').mkdir(parents=True, exist_ok=True)
    # The DSP decodes and plays directly on the phone's own outputs only when told to.
    (data / 'fw89var/fw89-test.cfg').write_text('audio.dsp_decoders = 2\n')
    streams = [fixture(data, 44100, 2), fixture(data, 16000, 1)]
    # The automatic choices on the same boot, without a forced DSP override.
    automatic = [('sine44100.mp3', 'mp3-dsp', 44100, 2),
                 ('sine16000.mp3', 'mp3-dsp', 16000, 1),
                 ('mpeg25.mp3', 'pvmp3', 8000, 1),
                 ('mono.aac', 'aac-dsp', 16000, 1),
                 ('stereo.m4a', 'm4a-dsp', 44100, 2)]
    tone_file(data / 'vol.mp3', 44100, '2', VOL_HZ, 6, ['-c:a', 'libmp3lame', '-b:a', '128k'])
    run(['ffmpeg', '-loglevel', 'error', '-y', '-i', data / 'vol.mp3', data / 'vol.wav'])
    tone_file(data / 'n22.mp3', 22050, '1', N22_HZ, 2, ['-c:a', 'libmp3lame', '-b:a', '48k'])
    for name, _, rate, channels in automatic[2:]:
        run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
             f'sine=frequency=997:sample_rate={rate}:duration=1', '-ac', channels,
             '-b:a', '32k' if channels == 1 else '128k', data / name])
    run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i',
         'sine=frequency=500:sample_rate=44100:duration=1', '-ac', '2', data / 'switch.flac'])
    flash = work / 'test.bin'
    run(FW + ['flash', '--board', a.board, '--debug', '--base', Path(base).resolve(),
              '--data-dir', data, '--no-samples', '--out', flash])
    ph = Phone(a.name)
    try:
        run(EMU + ['start', a.name, '--device', 'siemens-' + a.board, '--flash', flash,
                   '--serial', '--gsm', 'off', '--wav'])
        if not emu('wait', a.name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180):
            return 'boot'
        # Retained shared RAM must not request PCM or run an unloaded EQ
        # when the idle hook is installed for the first readback job.
        if not ph.cmd('fw89 dsp-mem fill d560 5', r'dsp-mem: fill D560 0005 ret=0'):
            return 'seed worker request words'
        for name, backend, rate, channels in automatic:
            pcm, auto = ph.decode('/data/' + name)
            if not pcm or auto['backend'] != backend or \
                    bool(auto['dsp_frames']) != backend.endswith('-dsp') or auto['dsp_refused']:
                return f'{name} automatic selection {auto}'
            frames, digest = pcm
            if not rate <= frames <= rate + 2048 or digest == hashlib.sha256(
                    bytes(2 * channels * frames)).hexdigest():
                return f'{name} short, long or silent decode {pcm}'
        for path, expected, granules in streams:
            pcm, result = ph.decode(path, 'mp3-dsp')
            stats = ph.cmd('fw89 dsp-info', r'dsp-info: mp3 ')
            print(f'mp3 {path} PCM {pcm} {result} {stats}', flush=True)
            m = INFO.search(stats or '')
            if not m or tuple(map(int, m.groups()))[:3] != (granules, 0, 0):
                return f'{path} expected {granules} clean DSP granules'
            if not isinstance(result, dict) or result['slices'] != int(m[4]) or not result['slices']:
                return f'{path} transfer counters disagree'
            if pcm != expected or result['backend'] != 'mp3-dsp':
                return f'{path} expected mp3-dsp PCM {expected}'
        # FLAC's decoder (EL71) replaces the codec overlay: MP3's program and tables come back.
        if a.board == 'el71':
            for _ in range(2):
                pcm, result = ph.decode('/data/switch.flac', 'flac-dsp')
                if not pcm or not isinstance(result, dict) or result['backend'] != 'flac-dsp':
                    return f'switch.flac with flac-dsp {result}'
                path, expected, granules = streams[0]
                pcm, result = ph.decode(path, 'mp3-dsp')
                print(f'mp3 after flac-dsp {pcm} {result}', flush=True)
                if pcm != expected or not isinstance(result, dict) or \
                        result['dsp_frames'] != granules or result['dsp_refused']:
                    return f'cannot decode {path} after an overlay switch'
        for backend in ('pvmp3', 'helix-mp3', 'mp3-dsp'):
            _, result = ph.decode(streams[0][0], backend, timing=True)
            print(f'mp3 time {result}', flush=True)
            if not isinstance(result, dict) or result['backend'] != backend:
                return f'timing {backend}'
            if backend == 'mp3-dsp' and (result['dsp_frames'] != streams[0][2] or
                                         result['dsp_refused']):
                return 'MP3 DSP refused during timing'
        ph.cmd('fw89 audio stats reset', r'audio: stats -?\d+', 15)
        before = counters(ph)
        err, _ = ph.play(streams[0][0], 'mp3-dsp')
        if err:
            return err
        stats = ph.cmd('fw89 dsp-info', r'dsp-info: mp3 ')
        print(f'mp3 after play {stats}', flush=True)
        m = INFO.search(stats or '')
        if not m or not streams[0][2] < int(m[1]) <= 2 * streams[0][2] or int(m[2]) or int(m[3]):
            return 'DSP granules during playback'
        after = counters(ph)
        print(f'mp3 direct: before {before}, after {after}', flush=True)
        if not before or not after or after['blocks'] != before['blocks'] or \
                after['readback'] != before['readback'] or after['direct'] <= before['direct'] or \
                after['jobs'] - before['jobs'] < streams[0][2] - 2:
            # The last granules, wholly trimmed off by the decoder, aren't sent.
            return 'flat-EQ playback copied PCM through the ARM or missed direct output'
        audiod = ph.cmd('fw89 audio stats', r'audio: stats ') or ''
        print(f'mp3 direct: {audiod}', flush=True)
        m = re.search(r'output=(\d+) direct=(\d+)', audiod)
        if not m or int(m[1]) or not int(m[2]):
            return 'audiod sent PCM blocks during direct output'
        # Before the volume plays: the S75's capture rises over its first 3 s or so.
        if ph.cmd('fw89 audio play /data/n22.mp3', r'audio: play -?\d+') != 'audio: play 0':
            return 'play n22.mp3'
        phone_sleep(ph.name, 1)
        st = status(ph)
        print(f'mp3 22.05 kHz: {st}', flush=True)
        if 'out_rate=22050 ' not in st or 'direct=1' not in st:
            return '22.05 kHz MP3 not played directly at 22.05 kHz'
        deadline = PhoneDeadline(a.name, 30)
        while ph.state() != 'stopped' and not deadline.expired():
            time.sleep(0.5)
        err, direct = play_volume(ph, '/data/vol.mp3', 'custom 0 0 0 0 1')
        gain = (counters(ph) or {}).get('gain', 0)
        if err or not direct:
            return f'volume, direct output: {err or "not direct"}'
        err, arm = play_volume(ph, '/data/vol.wav', 'custom 0 0 0 0 1')
        ph.cmd('fw89 audio eq flat', r'audio: eq -?\d+')
        if err or arm is not False:
            return f'volume, ARM path: {err or "direct"}'
        gain_db = 20 * math.log10(gain / 16384) if gain else -999
        print(f'mp3 volume: level {VOL_LEVEL} DSP gain {gain} ({gain_db:+.2f} dB)', flush=True)
        if not -40 < gain_db < -0.3:
            return f'level {VOL_LEVEL} has DSP gain {gain}: pick a level with a digital part'
        final = counters(ph)
        print(f'mp3 direct: final {final}', flush=True)
    finally:
        emu('stop', a.name)
    rate, x = audio.read_wav(ROOT / 'build/run' / a.name / 'audio.wav')
    spans = tones(x, rate, 997, 0.9)
    if len(spans) != 1:
        return 'missing one-second tone'
    _, _, span = spans[0]
    segment = x[int(span.start * rate):int(span.end * rate)]
    freq = audio.dominant_frequency(segment, rate)
    purity = sine_purity(segment[:, 0] if segment.ndim > 1 else segment, rate, freq)
    gap_ms = max((gap[1] for gap in span.gaps), default=0)
    print(f'mp3 playback {freq:.1f} Hz, purity {purity:.4f}, longest gap {gap_ms:.1f} ms')
    if abs(freq - 997) > 10 or purity < 0.98 or gap_ms > 5:
        return 'tone distorted, repeated or dropped samples'
    spans = tones(x, rate, N22_HZ, 1.8)
    if len(spans) != 1:
        return 'missing the 22.05 kHz tone'
    a, b, span = spans[0]
    segment = x[a:b]
    freq = audio.dominant_frequency(segment, rate)
    purity = sine_purity(audio.mono(segment), rate, freq)
    gap_ms = max((gap[1] for gap in span.gaps), default=0)
    print(f'mp3 22.05 kHz playback {freq:.1f} Hz, purity {purity:.4f}, longest gap {gap_ms:.1f} ms')
    if abs(freq - N22_HZ) > 10 or purity < 0.98 or gap_ms > 5:
        return '22.05 kHz tone distorted, repeated or dropped samples'
    # Both volume plays are at VOL_HZ: the direct one first, then the ARM path's.
    steps = volume_steps(x, rate)
    if len(steps) != 2:
        return f'{len(steps)} volume plays, want 2'
    print(f'mp3 volume 20 -> {VOL_LEVEL}: direct {steps[0]:+.2f} dB, ARM path {steps[1]:+.2f} dB')
    if steps[1] > -3 or abs(steps[0] - steps[1]) > VOL_DB_TOL:
        return f'volume step {steps[0]:+.2f} dB with direct output, {steps[1]:+.2f} dB on the ARM'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=('el71', 'e71', 's75', 'c81', 's68', 'c81'), default='el71')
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
