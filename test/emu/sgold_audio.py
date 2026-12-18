#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S66 Files → Music playback on a private control with generated WAV, MP3 and MIDI audio.

On the flash image it also checks the CPU governor: the stock's 26 MHz idle divider, 52 MHz waits
while it plays and a log line for each change; --cap-52 plays at the 52 MHz cap from Settings."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import wave

import numpy as np

from sgold_shell import Console, EMU, FAULT, ROOT, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold import audio  # noqa: E402
from tools.sgold.full import package  # noqa: E402


def tones(tmp, base, low_rate=False):
    directory = tmp / 'files' / 'Sounds'
    directory.mkdir(parents=True)
    for filename, rate, channels, hz in [('A.wav', 16000, 2, 440), ('B.wav', 8000, 1, 660),
                                         ('C.wav', 44100, 2, 520), ('D.wav', 48000, 1, 780)]:
        if low_rate and rate > 16000:
            rate, channels = 16000, 1
        with wave.open(str(directory / filename), 'wb') as out:
            out.setparams((channels, 2, rate, 0, 'NONE', ''))
            x = np.arange(rate * 3) * (2 * np.pi * hz / rate)
            pcm = np.repeat(12000 * np.sin(x), channels).reshape(-1, channels)
            if channels == 2:
                pcm[:, 0 if filename == 'A.wav' else 1] = 0
            out.writeframes(pcm.astype('<i2').tobytes())
    midi(directory / 'E.mid')
    run('ffmpeg', '-v', 'error', '-i', directory / 'C.wav', '-b:a',
        '32k' if low_rate else '128k', directory / 'C.mp3')
    (directory / 'C.wav').unlink()
    fs = ROOT / 'third_party/sieffs'
    tool = tmp / 'sgold-pack'
    run('cc', '-std=c17', '-O2', '-I', fs / 'include', '-I', fs / 'src',
        fs / 'tools/sgold_pack.c', *sorted((fs / 'src').glob('*.c')), '-o', tool)
    volume = tmp / 'tones.ffs'
    run(tool, directory.parent, volume, 'FFS', '89')
    data = volume.read_bytes()
    require(len(data) == 89 * 131072 and len(base) == 32 << 20, 'unexpected S66 layout')
    copy = bytearray(base)
    copy[0x4e0000:0x800000] = data[:0x320000]
    copy[0x1800000:] = data[0x320000:]
    return copy


def midi(path):
    """C5 (523.25 Hz) on a flute, 2.9 s at 120 bpm; the release ends the track at about 3 s."""
    def var(n):
        out = [n & 0x7F]
        while n > 0x7F:
            n >>= 7
            out.insert(0, 0x80 | (n & 0x7F))
        return bytes(out)
    events = (var(0) + bytes([0xC0, 73]) + var(0) + bytes([0x90, 72, 127]) +
              var(2784) + bytes([0x80, 72, 0]) + var(0) + bytes([0xFF, 0x2F, 0]))
    path.write_bytes(b'MThd' + (6).to_bytes(4, 'big') + bytes([0, 0, 0, 1, 1, 0xE0]) +
                     b'MTrk' + len(events).to_bytes(4, 'big') + events)


TONES = ((440, .99), (660, .99), (520, .99), (780, .99), (524, .9))


def spectrum(wav):
    raw = subprocess.check_output(['ffmpeg', '-v', 'error', '-i', wav, '-ar', '8000',
                                   '-ac', '1', '-f', 's16le', '-'])
    samples = np.frombuffer(raw, dtype='<i2')
    bins = []
    for pos in range(0, len(samples) - 3999, 4000):
        segment = samples[pos:pos + 4000]
        if np.max(np.abs(segment.astype(float))) < 100:
            continue
        power = np.abs(np.fft.rfft(segment * np.hanning(len(segment)))) ** 2
        peak = int(np.argmax(power))
        fraction = power[max(0, peak - 2):peak + 3].sum() / power.sum()
        bins.append((peak * 2, fraction))
    print('audio windows (Hz, tone power %)', [(f, round(100 * float(v), 2)) for f, v in bins])
    # The MIDI synth's FM flute has weak harmonics: 90% of its power at the fundamental.
    for tone, clean in TONES:
        require(sum(hz == tone and share > clean for hz, share in bins) >= 4,
                f'insufficient clean audio at {tone} Hz')


def amplifier(trace):
    return re.findall(r'\[\s*([0-9.]+)\] \[PMIC\] WRITE\[1\] 50: ([0-9A-F]{2})',
                         trace.read_text(errors='replace'))


def intervals(changes):
    return [float(end) - float(start) for (start, _), (end, _) in zip(changes[::2], changes[1::2])]


def verify_audio(path):
    changes = amplifier(path / 'trace.log')
    durations = intervals(changes)
    require(1 <= len(durations) <= len(TONES) and
            [v for _, v in changes] == ['83', 'B9'] * len(durations),
            f'unexpected amplifier switches {changes}')
    print('audio speaker intervals', [round(d, 3) for d in durations])
    # Library queues can keep the speaker enabled across gapless transitions.
    tracks = [round(d / 3) for d in durations]
    require(sum(tracks) == len(TONES) and abs(sum(durations) - 3 * len(TONES)) < .2 and
            all(n > 0 and abs(d - 3 * n) < .15 for d, n in zip(durations, tracks)),
            'three-second track duration mismatch')
    spectrum(path / 'audio.wav')


def exercise(name, tmp, base, image, ram=None, boost=False, cap_52=False, device='siemens-s66'):
    flash = tmp / 'guest.bin'
    if ram:
        flash.write_bytes(base)
    else:
        package('s66', base, image, flash)
    con = Console(name)
    path = con.log.parent
    trace = path / 'trace.log'
    run(*EMU, 'start', name, '--device', device, '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--trace-io', 'GPIO,PMIC,CGU', '--wav', '--trace-time',
        *(['--wait-serial'] if ram else []))
    try:
        if ram:
            from ramboot_test import boot
            errors = []
            boot(name, ram, 921600, 'fw89_main: ui 0|PANIC|Assertion failed', 180, errors)
            require(not errors, str(errors))
        else:
            wait(con, 'input: END released')
            wait(con, 'fw89_main: ui 0')
        require('fw89_main: audiod 0' in con.text(), 'audio service unavailable')
        dsp_ready = 'sgold: DSP mask 0602 accepted 20 records, branch 0020'
        if ram:
            require('fw89_main: dsp deferred' in con.text(), 'eager DSP startup')
        time.sleep(.8)
        # RAM boots at minimum volume. Match the normal 9/15 test level via the side key.
        keys = ['kp_add'] * 8 if ram else []
        keys.append('kp_enter')
        if boost:
            # Settings → Processor → 208 MHz → confirm, Home, back to Music.
            keys += ['down'] * 3 + ['kp_enter'] + ['down'] * 4
            keys += ['kp_enter', 'up', 'kp_enter', 'f1', 'f4', 'kp_enter'] + ['up'] * 3
        if cap_52:
            # Settings (below Terminal) → Processor (row 7) → 52 MHz, Home, the launcher again.
            keys += ['down', 'down', 'kp_enter'] + ['down'] * 6 + ['kp_enter', 'down', 'kp_enter']
            keys += ['f4', 'kp_enter']
        # Files (digit 0 in the launcher's grid) → Phone → Sounds → A.wav. The player advances
        # automatically.
        keys += ['0'] + (['down'] if ram else []) + ['kp_enter'] * 3
        for index, key in enumerate(keys):
            if ram and index == len(keys) - 1:
                require(dsp_ready not in con.text(), 'DSP started before playback')
            before = len(con.text())
            monitor(name, f'sendkey {key} 100')
            wait(con, r'sgold: \w+ release', before)
            time.sleep(.5 if ram else .25)
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            require(not re.search(FAULT, con.text()), 'firmware fault during playback')
            if sum(intervals(amplifier(trace))) >= 3 * len(TONES) - .15:
                break
            time.sleep(.6)
        if ram:
            require(con.text().count(dsp_ready) == 1, 'expected a single DSP boot')
    finally:
        run(*EMU, 'stop', name)
        if ram:
            after = (path / 'flash.bin').read_bytes()
            # FW89's own files go to the stock FFS volumes; nothing else may change.
            for start, end in ((0, 0x260000), (0x800000, 0x1800000)):
                require(after[start:end] == base[start:end], 'NOR changed outside stock FFS')
        else:
            package('s66', base, image, path / 'flash.bin', verify=True, after_run=True)
    if boost:
        require('F45000A8: 00420002 (CGU_CON1)' in trace.read_text(errors='replace'),
                '208 MHz phase not selected')
    if not ram:
        verify_governor(con.text(), trace, cap_52)
    verify_audio(path)


def verify_governor(log, trace, cap_52):
    """The stock S66's clock switching (doc/hw/sgold-s66-clocks.md), each change logged."""
    require('cpu: run=104 idle=26 cap=104 by=cap cpu_mhz=104' in log, 'no 104 MHz start line')
    run = 52 if cap_52 else 104
    if cap_52:
        require('cpu: run=52 idle=26 cap=52 by=cap cpu_mhz=52' in log, 'no 52 MHz cap line')
    require(f'cpu: run={run} idle=52 cap={run} by=audio cpu_mhz={run}' in log,
            'no 52 MHz idle line for playback')
    require(f'cpu: run={run} idle=26 cap={run} by=audio cpu_mhz={run}' in log,
            'no 26 MHz idle line after playback')
    dividers = {int(v, 16) & 0x1300 for v in
                re.findall(r'WRITE\[4\] F45000AC: ([0-9A-F]{8})', trace.read_text(errors='replace'))}
    want = {0x1300} | ({0x1100} if cap_52 else {0x1100, 0x0100})
    require(want <= dividers, f'CGU_CON2 CPU dividers {sorted(map(hex, dividers))}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', required=True)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--ram', action='store_true')
    # The emulator's S65 is the S66's hardware (pmb887x-emu siemens-s66.toml extends it).
    parser.add_argument('--device', choices=['siemens-s66', 'siemens-s65'], default='siemens-s66')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--boost', action='store_true', help='select 208 MHz on the S66 RAM UI')
    mode.add_argument('--low-rate', action='store_true', help='use 8/16 kHz tracks on a 26 MHz CPU')
    mode.add_argument('--cap-52', action='store_true', help='select the 52 MHz cap in Settings')
    args = parser.parse_args()
    if args.boost and not args.ram:
        parser.error('--boost requires --ram')
    if args.cap_52 and args.ram:
        parser.error('--cap-52 is for the flash image')
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176',
            *(['--ram'] if args.ram else []))
    control = Path(os.environ['FW89_FULLFLASH_S66']).read_bytes()
    ram = ROOT / 'build/sgold-132x176-ram/fw89-s66.bin' if args.ram else None
    image = None if ram else (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    if image and audio.embedded(image):
        control = bytearray(control)
        for _, lo, hi, _ in audio.PARTS:
            control[lo:hi] = b'\xff' * (hi - lo)
        print('audio embedded resources, both legacy ranges erased')
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        tmp = Path(directory)
        # 44.1 kHz MP3 decoding overloads at 52 MHz, as at the RAM image's 26.
        low_rate = args.low_rate or args.cap_52
        exercise(args.name, tmp, tones(tmp, control, low_rate), image, ram, args.boost,
                 args.cap_52, args.device)
    rates = '8/16 kHz' if args.low_rate or args.cap_52 else '8/16/44.1/48 kHz'
    kept = 'non-FFS regions'
    clock = '' if ram else f', CPU governor at {52 if args.cap_52 else 104} MHz'
    print(f'PASS S66 speaker, playlist, MP3, WAV, MIDI, {rates}{clock} and unchanged {kept}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
