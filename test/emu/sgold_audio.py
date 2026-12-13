#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S66 Files → Music playback on a private control with generated WAV and MP3 audio."""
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
from tools.sgold.full import package  # noqa: E402


def tones(tmp, base):
    directory = tmp / 'files' / 'Sounds'
    directory.mkdir(parents=True)
    for filename, rate, channels, hz in [('A.wav', 16000, 2, 440), ('B.wav', 8000, 1, 660),
                                         ('C.wav', 44100, 2, 520), ('D.wav', 48000, 1, 780)]:
        with wave.open(str(directory / filename), 'wb') as out:
            out.setparams((channels, 2, rate, 0, 'NONE', ''))
            x = np.arange(rate * 3) * (2 * np.pi * hz / rate)
            pcm = np.repeat(12000 * np.sin(x), channels).reshape(-1, channels)
            if channels == 2:
                pcm[:, 0 if filename == 'A.wav' else 1] = 0
            out.writeframes(pcm.astype('<i2').tobytes())
    run('ffmpeg', '-v', 'error', '-i', directory / 'C.wav', '-b:a', '128k', directory / 'C.mp3')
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
    for tone in (440, 660, 520, 780):
        require(sum(hz == tone and share > .99 for hz, share in bins) >= 4,
                f'insufficient clean audio at {tone} Hz')


def exercise(name, tmp, base, image, ram=None):
    flash = tmp / 'guest.bin'
    if ram:
        flash.write_bytes(base)
    else:
        package('s66', base, image, flash)
    con = Console(name)
    path = con.log.parent
    trace = path / 'trace.log'
    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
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
        time.sleep(.8)
        # Home → Files → Phone → Sounds → A.wav. The player advances automatically.
        for key in ('kp_enter', 'down', 'kp_enter', 'down', 'kp_enter', 'kp_enter', 'kp_enter'):
            before = len(con.text())
            monitor(name, f'sendkey {key} 100')
            wait(con, r'sgold: \w+ release', before)
            time.sleep(.5 if ram else .25)
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            require(not re.search(FAULT, con.text()), 'firmware fault during playback')
            if trace.read_text(errors='replace').count('WRITE[1] 50: B9') >= 4:
                break
            time.sleep(.6)
    finally:
        run(*EMU, 'stop', name)
        if ram:
            require((path / 'flash.bin').read_bytes() == base, 'NOR changed during RAM playback')
        else:
            package('s66', base, image, path / 'flash.bin', verify=True)
    changes = re.findall(r'\[\s*([0-9.]+)\] \[PMIC\] WRITE\[1\] 50: ([0-9A-F]{2})',
                         trace.read_text(errors='replace'))
    require([v for _, v in changes] == ['83', 'B9'] * 4, f'unexpected amplifier switches {changes}')
    durations = [float(end) - float(start) for (start, _), (end, _) in zip(changes[::2], changes[1::2])]
    print('audio speaker intervals', [round(d, 3) for d in durations])
    require(all(2.85 < d < 3.15 for d in durations), 'three-second track duration mismatch')
    spectrum(path / 'audio.wav')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', required=True)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--ram', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176',
            *(['--ram'] if args.ram else []))
    control = Path(os.environ['FW89_FULLFLASH_S66']).read_bytes()
    ram = ROOT / 'build/sgold-132x176-ram/fw89-s66.bin' if args.ram else None
    image = None if ram else (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        tmp = Path(directory)
        exercise(args.name, tmp, tones(tmp, control), image, ram)
    print('PASS S66 speaker, playlist, both stereo channels, MP3, WAV, four rates and unchanged NOR')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
