#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S66 Files → Music playback on a private control with generated WAV, MP3 and MIDI audio.

On the flash image it also checks the CPU governor: the stock's 26 MHz idle divider, 52 MHz waits
while it plays and a log line for each change, each new running clock timed by the STM; --cap
plays at another cap chosen in Settings (208: the AHB on phase shifter 2). --phone installs on a copy
of another phone's fullflash of flash layout a ($FW89_FULLFLASH_<PHONE> or --base), on that phone's
emulator device. --unknown plays on a phone no board knows, whose loudspeaker FW89
can't drive: the UI must say so."""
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

from sgold_shell import default_apps, dsp_started, Console, EMU, FAULT, ROOT, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold import audio  # noqa: E402
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
import r65_stock  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402


# The phones whose stock volumes lie as with_files() writes them.
LAYOUT_A = ('s66', 's65', 'sp65', 'cx65', 'cx70', 'm65', 'c65', 'c6v', 'c72', 'sl65')


def tones(tmp, base, low_rate=False):
    directory = tmp / 'files' / 'Sounds'
    directory.mkdir(parents=True)
    for filename, rate, channels, hz in [('A.wav', 16000, 2, 1320), ('B.wav', 8000, 1, 1980),
                                         ('C.wav', 44100, 2, 1560), ('D.wav', 48000, 1, 2340)]:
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
    return with_files(tmp, base, directory.parent)


def with_files(tmp, base, root):
    """A copy of the S66/S65 fullflash BASE whose FFS (/data) holds the files under ROOT only."""
    fs = ROOT / 'third_party/sieffs'
    tool = tmp / 'sgold-pack'
    run('cc', '-std=c17', '-O2', '-I', fs / 'include', '-I', fs / 'src',
        fs / 'tools/sgold_pack.c', *sorted((fs / 'src').glob('*.c')), '-o', tool)
    volume = tmp / 'tones.ffs'
    run(tool, root, volume, 'FFS', '89')
    data = volume.read_bytes()
    require(len(data) == 89 * 131072 and len(base) == 32 << 20, 'unexpected S66 layout')
    copy = bytearray(base)
    copy[0x4e0000:0x800000] = data[:0x320000]
    copy[0x1800000:] = data[0x320000:]
    return copy


def midi(path):
    """C7 (2093 Hz) on a flute, 2.9 s at 120 bpm; the release ends the track at about 3 s."""
    def var(n):
        out = [n & 0x7F]
        while n > 0x7F:
            n >>= 7
            out.insert(0, 0x80 | (n & 0x7F))
        return bytes(out)
    events = (var(0) + bytes([0xC0, 73]) + var(0) + bytes([0x90, 96, 127]) +
              var(2784) + bytes([0x80, 96, 0]) + var(0) + bytes([0xFF, 0x2F, 0]))
    path.write_bytes(b'MThd' + (6).to_bytes(4, 'big') + bytes([0, 0, 0, 1, 1, 0xE0]) +
                     b'MTrk' + len(events).to_bytes(4, 'big') + events)


# (Hz, the least share of the power at it): above the bass that some models' filters cut
# (R65_SPEAKER_FILTER). The MIDI flute, the bank's on the DSP synth, has 71 % at C7; FW89's records
# match the stock's (doc/audiod.md "MIDI").
TONES = ((1320, .98), (1980, .98), (1560, .98), (2340, .98), ((2090, 2092, 2094, 2096), .65))


def spectrum(wav):
    raw = subprocess.check_output(['ffmpeg', '-v', 'error', '-i', wav, '-ar', '8000',
                                   '-ac', '1', '-f', 's16le', '-'])
    samples = np.frombuffer(raw, dtype='<i2')
    # The gain differs by phone: a window counts from 3.5 % of the loudest sample.
    quiet = .035 * np.max(np.abs(samples.astype(float)))
    bins = []
    for pos in range(0, len(samples) - 3999, 4000):
        segment = samples[pos:pos + 4000]
        if np.max(np.abs(segment.astype(float))) < quiet:
            continue
        power = np.abs(np.fft.rfft(segment * np.hanning(len(segment)))) ** 2
        peak = int(np.argmax(power))
        fraction = power[max(0, peak - 2):peak + 3].sum() / power.sum()
        bins.append((peak * 2, fraction))
    print('audio windows (Hz, tone power %)', [(f, round(100 * float(v), 2)) for f, v in bins])
    for tone, clean in TONES:
        near = tone if isinstance(tone, tuple) else (tone,)
        require(sum(hz in near and share > clean for hz, share in bins) >= 4,
                f'insufficient clean audio at {tone} Hz')


def amplifier(trace):
    changes = re.findall(r'\[\s*([0-9.]+)\] \[PMIC\] WRITE\[1\] 50: ([0-9A-F]{2})',
                         trace.read_text(errors='replace'))
    return changes[1:] if changes[:1] and changes[0][1] == '39' else changes  # the PMIC's start image


def intervals(changes):
    return [float(end) - float(start) for (start, _), (end, _) in zip(changes[::2], changes[1::2])]


def verify_audio(path, board, log):
    reports = re.findall(r'audiod: local ms=\d+ played=(\d+) queue gaps=(\d+)', log)
    print('audio reports (played ms, gaps)', reports)
    require(reports and all(int(played) > 1000 and gaps == '0' for played, gaps in reports),
            'no clean playback report')
    # The amplifier's step for audiod's (out_sgold.c): the last ones are the stock's own.
    step = int(re.search(r'audio: s66 start rate=16000 step=(\d+)', log)[1])
    steps = r65_stock.R65_SPEAKER[board][1]
    gain = f'{steps[max(0, step + len(steps) - 17)]:02X}'
    changes = amplifier(path / 'trace.log')
    durations = intervals(changes)
    require(1 <= len(durations) <= len(TONES) and
            [v for _, v in changes] == [gain, 'B9'] * len(durations),
            f'unexpected amplifier switches {changes}')
    print('audio speaker intervals', [round(d, 3) for d in durations])
    # Library queues can keep the speaker enabled across gapless transitions.
    tracks = [round(d / 3) for d in durations]
    require(sum(tracks) == len(TONES) and abs(sum(durations) - 3 * len(TONES)) < .2 and
            all(n > 0 and abs(d - 3 * n) < .15 for d, n in zip(durations, tracks)),
            'three-second track duration mismatch')
    spectrum(path / 'audio.wav')


def exercise(name, tmp, base, image, ram=None, boost=False, cap=104, board='s66'):
    flash = tmp / 'guest.bin'
    if ram:
        flash.write_bytes(base)
    else:
        package(board, base, image, flash)
        default_apps(flash)
    con = Console(name)
    path = con.log.parent
    trace = path / 'trace.log'
    run(*EMU, 'start', name, '--device', f'siemens-{board}', '--flash', flash, '--rw', '--serial',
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
        dsp_ready = re.compile(dsp_started(board, ram.read_bytes() if ram else image), re.M)
        if ram:
            require('fw89_main: dsp deferred' in con.text(), 'eager DSP startup')
        time.sleep(.8)
        # RAM boots at minimum volume. Match the normal 9/15 test level via the side key.
        keys = ['kp_add'] * 8 if ram else []
        keys.append('kp_enter')
        if boost:
            # Settings → Processor → 208 MHz, Home, back to Music.
            keys += ['down'] * 3 + ['kp_enter'] + ['down'] * 3
            keys += ['kp_enter', 'up', 'kp_enter', 'f4', 'kp_enter'] + ['up'] * 3
        if cap != 104:
            # Settings (below Terminal) → Processor (row 7, on 104 MHz: 208 above, 52 and 26
            # below) → the cap, Home, the launcher again.
            moves = {208: ['up'], 52: ['down'], 26: ['down', 'down']}[cap]
            keys += ['down', 'down', 'kp_enter'] + ['down'] * 6 + ['kp_enter', *moves, 'kp_enter']
            keys += ['f4', 'kp_enter']
        # Files (digit 0 in the launcher's grid) → Phone (the first row, the card's below it) →
        # Sounds (below fw89var and Java, which FW89 makes) → A.wav. The player goes on to the next song.
        keys += ['0', 'kp_enter', 'down', 'down', 'kp_enter', 'kp_enter']
        def press(keys, starts=False):
            for index, key in enumerate(keys):
                if starts and index == len(keys) - 1:
                    require(not dsp_ready.search(con.text()), 'DSP started before playback')
                before = len(con.text())
                monitor(name, f'sendkey {key} 100')
                wait(con, r'sgold: \w+ release', before)
                emu.phone_sleep(name, .5 if ram else .25)

        def played(tracks):
            deadline = emu.PhoneDeadline(name, 180)
            while not deadline.expired():
                require(not re.search(FAULT, con.text()), 'firmware fault during playback')
                if sum(intervals(amplifier(trace))) >= 3 * tracks - .15:
                    break
                time.sleep(.6)

        press(keys, bool(ram))
        # The library has no MIDI files, so the queue ends with D.wav. E.mid is the folder's last.
        played(len(TONES) - 1)
        wait(con, r'audio: s66 stop -?\d+')
        press(['f4', 'kp_enter', '0', 'up', 'kp_enter'])  # Files is still on A.wav
        played(len(TONES))
        if ram:
            require(len(dsp_ready.findall(con.text())) == 1, f'expected a single "{dsp_ready.pattern}"')
        # The speaker goes off inside the stop, before its line.
        wait(con, r'audio: s66 midi stop -?\d+')
        require('audio: s66 midi start 0' in con.text() and
                'audio: s66 midi stop 0' in con.text(), 'MIDI not on the DSP synth')
    finally:
        run(*EMU, 'stop', name)
        if ram:
            after = (path / 'flash.bin').read_bytes()
            # FW89's own files go to the stock FFS volumes; nothing else may change.
            for start, end in ((0, 0x260000), (0x800000, 0x1800000)):
                require(after[start:end] == base[start:end], 'NOR changed outside stock FFS')
        else:
            package(board, base, image, path / 'flash.bin', verify=True, after_run=True)
    if boost:
        require('F45000A8: 00420002 (CGU_CON1)' in trace.read_text(errors='replace'),
                '208 MHz phase not selected')
    if not ram:
        verify_governor(con.text(), trace, cap)
    verify_audio(path, board, con.text())


def unknown(name, tmp, base, image):
    """A song on a phone no board knows: nothing reaches the amplifier, and the UI says why."""
    base = bytearray(base)
    base[0x210:0x218] = b'X66'.ljust(8, b'\0')
    flash = tmp / 'guest.bin'
    package('generic', bytes(base), image, flash)
    default_apps(flash)
    con = Console(name)
    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--trace-io', 'PMIC')
    try:
        wait(con, 'fw89_main: ui 0')
        require('board: detected-generic' in con.text(), 'the phone was recognised')
        emu.phone_sleep(name, 3)
        for key in ('kp_enter', '0', 'kp_enter', 'down', 'down', 'kp_enter', 'kp_enter'):
            before = len(con.text())
            monitor(name, f'sendkey {key} 100')
            wait(con, r'sgold: \w+ release', before)
            emu.phone_sleep(name, .4)
        wait(con, 'ui: no known loudspeaker on this phone')
        run(*EMU, 'shot', name, con.log.parent / 'unknown.png')
    finally:
        run(*EMU, 'stop', name)
    writes = re.findall(r'WRITE\[1\] (5[0B]|42): ([0-9A-F]{2})', (con.log.parent / 'trace.log').read_text(errors='replace'))
    require(not writes, f'the amplifier was switched: {writes}')
    print('PASS a phone without a known loudspeaker: the player says so')


def measured_line(log, run, cap, by):
    """The line of a new running clock, its STM measurement within 3 % of the clock."""
    m = re.search(rf'cpu: run={run} idle=\d+ cap={cap} by={by} cpu_mhz={run} measured=([\d.]+)', log)
    require(m, f'no {run} MHz line by {by}')
    require(abs(float(m[1]) - run) < run * .03, f'{run} MHz measured as {m[1]}')


def verify_governor(log, trace, cap):
    """The stock S66's clock switching and the 208 MHz AHB (doc/hw/sgold-s66-clocks.md), each
    change logged."""
    measured_line(log, 104, 104, 'cap')
    if cap != 104:
        measured_line(log, cap, cap, 'cap')
    if cap > 26:
        # 52 MHz waits while it plays; at 208 the divider's / 4 is the lowest it gets.
        require(f'cpu: run={cap} idle=52 cap={cap} by=audio cpu_mhz={cap}' in log,
                'no 52 MHz idle line for playback')
        require(f'cpu: run={cap} idle=26 cap={cap} by=audio cpu_mhz={cap}' in log,
                'no 26 MHz idle line after playback')
    text = trace.read_text(errors='replace')
    dividers = {int(v, 16) & 0x1300 for v in re.findall(r'WRITE\[4\] F45000AC: ([0-9A-F]{8})', text)}
    want = {104: {0x1300, 0x1100, 0x0100}, 52: {0x1300, 0x1100}, 26: {0x1300},
            208: {0x1300, 0x0100}}[cap]
    require(want <= dividers, f'CGU_CON2 CPU dividers {sorted(map(hex, dividers))}')
    ahb = {int(v, 16) & 0x700000 for v in re.findall(r'WRITE\[4\] F45000A8: ([0-9A-F]{8})', text)}
    require((0x400000 in ahb) == (cap == 208), f'CGU_CON1 AHB sources {sorted(map(hex, ahb))}')
    ebu = {int(v, 16) & 0x70 for v in re.findall(r'WRITE\[4\] F45000AC: ([0-9A-F]{8})', text)}
    require(ebu <= {0x00, 0x20}, f'the EBU left the PLL: {sorted(map(hex, ebu))}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', required=True)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--phone', default='s66',
                        choices=LAYOUT_A)
    parser.add_argument('--unknown', action='store_true')
    parser.add_argument('--base', type=Path, help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--ram', action='store_true')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--boost', action='store_true', help='select 208 MHz on the S66 RAM UI')
    mode.add_argument('--low-rate', action='store_true', help='use 8/16 kHz tracks on a 26 MHz CPU')
    mode.add_argument('--cap', type=int, choices=[208, 52, 26], default=104,
                      help='select this CPU cap in Settings (flash image)')
    args = parser.parse_args()
    if args.boost and not args.ram:
        parser.error('--boost requires --ram')
    if args.cap != 104 and args.ram:
        parser.error('--cap is for the flash image')
    args.board = args.phone
    if args.board != 's66' and args.ram:
        parser.error('--ram is for the S66')
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176',
            *(['--ram'] if args.ram else []))
    base = args.base or os.environ.get(f'FW89_FULLFLASH_{args.board.upper()}')
    if not base:
        print(f'skipped: FW89_FULLFLASH_{args.board.upper()} not set')
        sys.exit(77)
    control = Path(base).read_bytes()
    if args.unknown:
        image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
        with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
            unknown(args.name, Path(directory), tones(Path(directory), control), image)
        return
    ram = ROOT / 'build/sgold-132x176-ram/fw89-s66.bin' if args.ram else None
    image = None if ram else (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    # The bank, route and stream are the image's or payload's own: erased in the control, they
    # must not be missed.
    if not audio.embedded(ram.read_bytes() if ram else image):
        sys.exit(f'FAIL {args.board}: audio: the {"payload" if ram else "image"} has no S66 resources')
    if args.board == 's66':
        control = bytearray(control)
        for _, lo, hi, _ in audio.PARTS:
            control[lo:hi] = b'\xff' * (hi - lo)
        print('audio embedded resources, the stock\'s copies erased')
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        tmp = Path(directory)
        # 44.1 kHz MP3 decoding overloads at 52 MHz, as at the RAM image's 26.
        low_rate = args.low_rate or args.cap < 104
        exercise(args.name, tmp, tones(tmp, control, low_rate), image, ram, args.boost,
                 args.cap, args.board)
    rates = '8/16 kHz' if low_rate else '8/16/44.1/48 kHz'
    kept = 'non-FFS regions'
    clock = '' if ram else f', CPU governor at {args.cap} MHz'
    print(f'PASS {args.board.upper()} speaker, playlist, MP3, WAV, MIDI, {rates}{clock} and unchanged {kept}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
