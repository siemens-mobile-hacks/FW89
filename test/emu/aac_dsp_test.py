#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""aac-dsp on the phone (doc/aac-dsp.md): Helix with the AAC-LC synthesis jobs on the DSP.

The same Helix build (ARM kernels) with the C model of the DSP program runs under qemu-arm; the
phone's PCM must match it exactly with every frame done by the DSP. aac-dsp and m4a-dsp must be
the automatic choice for AAC-LC and play a clean tone through direct
output: no PCM block or readback through the ARM. Then the overlay switches: FLAC's decoder
(EL71), MP3's and AAC's job programs in turn, each decode the same PCM as before, with every
frame on the DSP. Boot without a cell to keep layer 1 from taking over the decoder workspace.

--gprs: with the built-in cell instead, decodes during the packet channel. A decode while it
runs may leave frames to Helix's ARM path (refused jobs, or the whole stream when the DSP is
busy at open; the PCM differs from the DSP's) and must still give every frame. Decodes outside
it must match the model exactly, and the DSP must take jobs again after it. A play through
audiod across a packet channel must end normally.

--handover aac|mp3: a tone plays from the start of the phone through its first packet channels, with
the DSP's PCM read back (audio.dsp_decoders = 3): the synthesis moves between the DSP and the ARM and
the level must not move.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

from flac_dsp_test import EMU, ROOT, Phone, audio, emu, packet_channel_during, run, sine_purity
from mp3_dsp_test import MODEL, counters, prepare, status, tones
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402

FW = [sys.executable, ROOT / 'tools/fw89.py']
INFO = re.compile(r'dsp-info: aac frames=(\d+) fallback=(\d+) errors=(\d+) slices=(\d+)')
AAC = re.compile(r'dsp-info: aac .*readback=(\d+) direct=(\d+)')
TONE_HZ = 997
HANDOVER_S = 30
HANDOVER_FILES = {'aac': 'play.m4a', 'mp3': 'play.mp3'}
FADE_IN_S = 3  # the S75's loudspeaker (doc/hw/dsp-audio-s75.md fact 14)
LEVEL_DB = 1


def ffmpeg(*args):
    run(['ffmpeg', '-loglevel', 'error', '-y', *map(str, args)])


def model(path, backend):
    """The PCM (frames, sha256) and job count of the DSP's model under qemu-arm."""
    pcm = path.parent.parent / 'model.pcm'
    result = run(['qemu-arm', '-cpu', 'arm926', MODEL / 'pcmdec.elf', '-A', '0', '-b', backend,
                  '-o', pcm, path], stdout=subprocess.PIPE)
    ref = json.loads(result.stdout)
    if ref['backend'] != backend or ref['aac_jobs'] <= 0:
        raise RuntimeError(f'model decode {ref}')
    return (ref['decoded'], hashlib.sha256(pcm.read_bytes()).hexdigest()), ref['aac_jobs']


def fixtures(data, long_tone):
    """(phone path, backend, model PCM, jobs) of each stream, and the other files."""
    ffmpeg('-f', 'lavfi', '-i', f'sine=frequency={TONE_HZ}:sample_rate=44100:duration=1',
           '-ac', '2', '-c:a', 'aac', '-b:a', '128k', data / 'tone.aac')
    ffmpeg('-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=16000:duration=1', '-ac', '1',
           '-c:a', 'aac', '-b:a', '32k', data / 'mono.m4a')
    # Clicks: short windows, TNS; noise between them: intensity and mid/side bands.
    ffmpeg('-f', 'lavfi', '-i', 'aevalsrc=exprs=0.8*lt(mod(t\\,0.25)\\,0.004)*sin(6283*t)'
           '+0.05*(random(0)-0.5)|0.8*lt(mod(t\\,0.25)\\,0.004)*sin(4000*t)'
           '+0.05*(random(1)-0.5):s=48000:d=2', '-c:a', 'aac', '-b:a', '96k', data / 'clicks.aac')
    ffmpeg('-f', 'lavfi', '-i', f'sine=frequency={TONE_HZ}:sample_rate=44100:duration={long_tone}',
           '-ac', '2', '-c:a', 'aac', '-b:a', '128k', data / 'play.m4a')
    ffmpeg('-i', data / 'play.m4a', '-c:a', 'libmp3lame', '-b:a', '128k', data / 'play.mp3')
    ffmpeg('-f', 'lavfi', '-i', 'sine=frequency=500:sample_rate=44100:duration=1', '-ac', '2',
           '-c:a', 'flac', data / 'switch.flac')
    ffmpeg('-f', 'lavfi', '-i', 'sine=frequency=600:sample_rate=44100:duration=1', '-ac', '2',
           '-c:a', 'libmp3lame', '-b:a', '128k', data / 'switch.mp3')
    streams = []
    for name, backend in (('tone.aac', 'aac-dsp'), ('mono.m4a', 'm4a-dsp'),
                          ('clicks.aac', 'aac-dsp')):
        pcm, jobs = model(data / name, backend)
        streams.append(('/data/' + name, backend, pcm, jobs))
    return streams


def decode(ph, path, backend=None, timing=False):
    """Phone.decode, again once when a log line cut into the console's decode line."""
    pcm, result = ph.decode(path, backend, timing)
    if not isinstance(result, dict):
        pcm, result = ph.decode(path, backend, timing)
    return pcm, result


def aac_info(ph, codec='aac'):
    line = ph.cmd('fw89 dsp-info', rf'dsp-info: {codec} [^\r\n]*[\r\n]') or ''
    m = INFO.search(line.replace(f': {codec}', ': aac').replace('granules=', 'frames='))
    return tuple(map(int, m.groups())) if m else None


def check_decodes(ph, streams):
    for path, backend, expected, jobs in streams:
        pcm, result = decode(ph, path, backend)
        after = aac_info(ph)
        print(f'aac {path} PCM {pcm} {result} {after}', flush=True)
        if pcm != expected or not isinstance(result, dict) or result['backend'] != backend:
            return f'{path} expected {backend} PCM {expected}'
        # The counters are the last stream's.
        if not after or after[:3] != (jobs, 0, 0):
            return f'{path} expected {jobs} clean DSP frames'
        if result['dsp_frames'] != jobs or result['dsp_refused'] or not result['slices']:
            return f'{path} decode counters {result}'
    return None


def check_automatic(ph):
    for name, backend in (('tone.aac', 'aac-dsp'), ('mono.m4a', 'm4a-dsp')):
        pcm, result = decode(ph, '/data/' + name)
        if not pcm or not isinstance(result, dict) or result['backend'] != backend:
            return f'{name} automatic selection {result}'
    return None


def check_switches(ph, board, streams):
    """FLAC's decoder (checked on the EL71 only), MP3's and AAC's job programs in turn in the codec
    overlay."""
    sequence = [('/data/switch.mp3', 'mp3-dsp'), (streams[0][0], 'aac-dsp')]
    if board == 'el71':
        sequence.insert(0, ('/data/switch.flac', 'flac-dsp'))
    first = {}
    for path, backend in sequence * 2:
        pcm, result = decode(ph, path, backend)
        print(f'aac switch {backend} {pcm} {result}', flush=True)
        if not pcm or not isinstance(result, dict) or result['backend'] != backend:
            return f'cannot decode {path} with {backend} after an overlay switch'
        if not result['dsp_frames'] or result['dsp_refused'] or first.setdefault(path, pcm) != pcm:
            return f'inconsistent DSP decode of {path} after an overlay switch'
    if first[streams[0][0]] != streams[0][2]:
        return 'AAC PCM after the overlay switches differs from the model'
    return None


def check_play(ph):
    ph.cmd('fw89 audio stats reset', r'audio: stats -?\d+', 15)
    before = counters(ph)
    aac_before = AAC.search(ph.cmd('fw89 dsp-info', r'dsp-info: aac ') or '')
    if ph.cmd('fw89 audio eq flat', r'audio: eq -?\d+') != 'audio: eq 0' or \
            ph.cmd('fw89 audio play /data/play.m4a', r'audio: play -?\d+') != 'audio: play 0':
        return 'play play.m4a'
    phone_sleep(ph.name, 1)
    st = status(ph)
    print(f'aac play: {st}', flush=True)
    if 'direct=1' not in st:
        return 'flat-EQ AAC not played through direct output'
    deadline = PhoneDeadline(ph.name, 30)
    while ph.state() != 'stopped':
        if deadline.expired():
            return 'play.m4a did not end'
        time.sleep(0.5)
    after = counters(ph)
    aac_after = AAC.search(ph.cmd('fw89 dsp-info', r'dsp-info: aac ') or '')
    print(f'aac direct: before {before} {aac_before and aac_before.groups()}, after {after} '
          f'{aac_after and aac_after.groups()}', flush=True)
    if not before or not after or not aac_before or not aac_after or \
            after['blocks'] != before['blocks'] or aac_after[1] != aac_before[1] or \
            int(aac_after[2]) - int(aac_before[2]) < 40:
        return 'flat-EQ playback copied PCM through the ARM or missed direct output'
    return None


def check_eq(ph):
    """Change presets between AAC half-frame jobs without losing direct output."""
    if ph.cmd('fw89 audio play /data/play.m4a', r'audio: play -?\d+') != 'audio: play 0':
        return 'start EQ test'
    for preset in ('flat', 'rock', 'bass', 'flat'):
        if ph.cmd('fw89 audio eq ' + preset, r'audio: eq -?\d+') != 'audio: eq 0':
            return 'set EQ ' + preset
        phone_sleep(ph.name, 2)
        st = status(ph)
        print(f'aac EQ: {st}', flush=True)
        if not all(x in st for x in ('state=playing', 'eq=' + preset, 'underruns=0', 'direct=1')):
            return 'failed live AAC EQ change to ' + preset
    if ph.cmd('fw89 audio stop', r'audio: stop -?\d+') != 'audio: stop 0':
        return 'stop EQ test'
    return None


def check_tone(wav, seconds):
    rate, x = audio.read_wav(wav)
    spans = tones(x, rate, TONE_HZ, seconds - 0.2)
    if len(spans) != 1:
        return f'missing the {seconds} s tone'
    a, b, span = spans[0]
    segment = x[a:b]
    freq = audio.dominant_frequency(segment, rate)
    purity = sine_purity(audio.mono(segment), rate, freq)
    gap_ms = max((gap[1] for gap in span.gaps), default=0)
    print(f'aac playback {freq:.1f} Hz, purity {purity:.4f}, longest gap {gap_ms:.1f} ms')
    if abs(freq - TONE_HZ) > 10 or purity < 0.98 or gap_ms > 5:
        return 'tone distorted, repeated or dropped samples'
    return None


def check_gprs(ph, streams):
    """Decodes until one ran during the packet channel and one after it."""
    path, backend, expected, jobs = streams[0]
    during = after = False
    deadline = PhoneDeadline(ph.name, 600)
    while not deadline.expired() and not (during and after):
        cmd = f'fw89 decode {path} --backend {backend}'
        pcm, result = decode(ph, path, backend)
        busy = packet_channel_during(ph.text(), cmd)
        print(f'aac gprs busy={busy} {pcm} {result}', flush=True)
        if not pcm or not isinstance(result, dict) or pcm[0] != expected[0]:
            return f'decode during GPRS {result}'
        # Frames layer 1's packet channel kept from the DSP go to Helix's ARM path.
        if busy and result['dsp_frames'] - result['dsp_refused'] < jobs:
            during = True
        elif not busy:
            if pcm != expected or result['dsp_refused'] or result['dsp_frames'] != jobs:
                return f'decode outside the packet channel differs or refused jobs {result}'
            after = during
        phone_sleep(ph.name, 1)
    if not during:
        return 'no decode during a packet channel (SKIP)'
    if not after:
        return 'no clean DSP decode after the packet channel'
    if ph.cmd('fw89 audio play /data/play.m4a', r'audio: play -?\d+') != 'audio: play 0':
        return 'play play.m4a under GPRS'
    deadline = PhoneDeadline(ph.name, 60)
    while ph.state() != 'stopped':
        if deadline.expired():
            return 'play.m4a under GPRS did not end'
        time.sleep(0.5)
    print(f'aac gprs play: {ph.cmd("fw89 dsp-info", r"dsp-info: aac ")}', flush=True)
    return None


def check_handover(ph, codec):
    """Plays the tone while layer 1 takes the DSP and gives it back."""
    name = HANDOVER_FILES[codec]
    if ph.cmd(f'fw89 audio play /data/{name}', r'audio: play -?\d+') != 'audio: play 0':
        return f'play {name}'
    deadline = PhoneDeadline(ph.name, HANDOVER_S + 20)
    while ph.state() != 'stopped':
        if deadline.expired():
            return f'{name} did not end'
        time.sleep(0.5)
    info = aac_info(ph, codec)
    frames = HANDOVER_S * 44100 // (1024 if codec == 'aac' else 576)
    print(f'{codec} handover: {info}, {frames} jobs', flush=True)
    if not info or not info[0]:
        return 'no job on the DSP'
    if info[0] >= frames - 16:
        return 'no packet channel during the play (SKIP)'
    return None


def check_level(wav, seconds, codec):
    """The tone's amplitude in every 4 ms, against its median."""
    rate, x = audio.read_wav(wav)
    spans = tones(x, rate, TONE_HZ, seconds - FADE_IN_S - 0.5)
    if len(spans) != 1:
        return f'missing the {seconds} s tone'
    end = spans[0][1] - rate // 10
    x = audio.mono(x)[end - int((seconds - FADE_IN_S - 0.5) * rate):end]
    n = rate // 250
    x = x[:len(x) // n * n].reshape(-1, n)
    t = 2 * np.pi * TONE_HZ * np.arange(n) / rate
    basis = np.column_stack((np.cos(t), np.sin(t)))
    level = np.hypot(*np.linalg.lstsq(basis, x.T, rcond=None)[0])
    db = 20 * np.log10(np.maximum(level, 1e-9) / np.median(level))
    bad = np.count_nonzero(np.abs(db) > LEVEL_DB)
    print(f'{codec} handover level {db.min():+.2f} to {db.max():+.2f} dB, {bad * 4} ms outside '
          f'{LEVEL_DB} dB')
    return 'the level moved where the synthesis changed hands' if bad else None


def check(a, base):
    folder = f'{a.handover or "aac"}-dsp-{"gprs" if a.gprs else "handover" if a.handover else "test"}'
    work = ROOT / 'build' / (a.board + '-debug') / folder
    data = work / 'data'
    (data / 'fw89var').mkdir(parents=True, exist_ok=True)
    # The DSP decodes and plays directly on the phone's own outputs only when told to.
    (data / 'fw89var/fw89-test.cfg').write_text(
        f'audio.dsp_decoders = {3 if a.handover else 2}\n')
    seconds = HANDOVER_S if a.handover else 20 if a.gprs or a.eq else 3
    streams = fixtures(data, seconds)
    flash = work / 'test.bin'
    run(FW + ['flash', '--board', a.board, '--debug', '--base', Path(base).resolve(),
              '--data-dir', data, '--no-samples', '--out', flash])
    ph = Phone(a.name)
    try:
        run(EMU + ['start', a.name, '--device', 'siemens-' + a.board, '--flash', flash,
                   '--serial', '--wav', *([] if a.gprs or a.handover else ['--gsm', 'off'])])
        if not emu('wait', a.name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180):
            return 'boot'
        if a.eq:
            return check_eq(ph)
        if a.handover:
            error = check_handover(ph, a.handover)
            if error:
                return error
        elif a.gprs:
            if not emu('wait', a.name, '--serial', r'gprs pdch tn', '--timeout', 600):
                return 'no packet channel (SKIP)'
            return check_gprs(ph, streams)
        else:
            for step in (lambda: check_automatic(ph), lambda: check_decodes(ph, streams),
                         lambda: check_switches(ph, a.board, streams), lambda: check_play(ph)):
                error = step()
                if error:
                    return error
            for backend in ('pvaac', 'helix-aac', 'aac-dsp'):
                _, result = decode(ph, streams[0][0], backend, timing=True)
                print(f'aac time {result}', flush=True)
                if not isinstance(result, dict) or result['backend'] != backend:
                    return f'timing {backend}'
    finally:
        emu('stop', a.name)
    wav = ROOT / 'build/run' / a.name / 'audio.wav'
    return check_level(wav, seconds, a.handover) if a.handover else check_tone(wav, seconds)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=('el71', 'e71', 's75', 'c81', 's68', 'c81'), default='el71')
    parser.add_argument('--name', default='aac-dsp')
    parser.add_argument('--base')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--gprs', action='store_true')
    mode.add_argument('--handover', choices=HANDOVER_FILES)
    mode.add_argument('--eq', action='store_true', help='exercise live EQ changes during direct AAC')
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    base = a.base or os.getenv('FW89_FULLFLASH_' + a.board.upper())
    if not base:
        return 77
    if not a.no_build:
        prepare()
        run(FW + ['build', '--board', a.board, '--debug'])
    failure = check(a, base)
    if failure and failure.endswith('(SKIP)'):
        print(f'SKIP {a.board} {failure}')
        return 77
    print(f'FAIL {a.board} {failure}' if failure else
          f'PASS {a.board} {a.handover or "aac"}-dsp'
          f'{" gprs" if a.gprs else " handover" if a.handover else ""}')
    return int(bool(failure))


if __name__ == '__main__':
    sys.exit(main())
