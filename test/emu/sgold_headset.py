#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Music and the recorder on a wired headset of an emulated SGOLD phone, compared with that phone's own
routing script (doc/hw/sgold-board-facts.md "The headset").

  test/emu/sgold_headset.py --board s66 [--phone cx75] [--headset mono] --name N [--no-build]

Installs the debug image on a copy of the phone's fullflash ($FW89_FULLFLASH_<PHONE>). A song at 16 kHz and
a MIDI one start on the loudspeaker; the headset goes in while they play, the side keys change the volume,
and the headset comes out. Then the same with a recording at 8 and at 16 kHz. In each part the DSP
commands and PMIC writes must be one "on" of the script for what plays or records, with a volume change per
step and an "off" at the end (tools/re/sgold_call_trace.py --headset, which also reads the stocks'
recordings), and the loudspeaker's amplifier must stay off in between.

On the phones of flash layout a the songs are made here; on the others they are the stock's own. Only the
S66, S65, SP65 and SL65 have volume keys: on the others the synth is started a second time at the highest
volume instead."""
import argparse
import os
from pathlib import Path
import re
import sys
import tempfile
import wave

import numpy as np

from sgold_audio import LAYOUT_A, with_files
from sgold_shell import Console, dsp_started, EMU, FAULT, ROOT, monitor, require, run, wait
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/re'), str(ROOT / 'tools/emu')]
import audio_scripts  # noqa: E402
import emu  # noqa: E402
import sgold_call_trace  # noqa: E402
import stock_accessory  # noqa: E402
from sgold import routes  # noqa: E402
from tools.sgold.full import package  # noqa: E402

SECONDS = 60
VOLUME_KEYS = ('s66', 's65', 'sp65', 'sl65')


def midi(path):
    """A note a second on a flute."""
    note = bytes([0x90, 84, 127, 0x87, 0x00, 0x80, 84, 0, 0x00])  # 896 of 960 ticks, a second at 120 bpm
    events = b'\0' + bytes([0xC0, 73]) + b'\0' + note * SECONDS + bytes([0xFF, 0x2F, 0])
    path.write_bytes(b'MThd' + (6).to_bytes(4, 'big') + bytes([0, 0, 0, 1, 1, 0xE0]) + b'MTrk' +
                     len(events).to_bytes(4, 'big') + events)


def songs(tmp, base):
    sounds = tmp / 'files' / 'Sounds'
    sounds.mkdir(parents=True)
    with wave.open(str(sounds / 'a.wav'), 'wb') as out:
        out.setparams((1, 2, 16000, 0, 'NONE', ''))
        x = np.arange(16000 * SECONDS) * (2 * np.pi * 1000 / 16000)
        out.writeframes((12000 * np.sin(x)).astype('<i2').tobytes())
    midi(sounds / 'b.mid')
    return with_files(tmp, base, sounds.parent)


class Phone:
    def __init__(self, name, kind):
        self.name, self.kind, self.con = name, kind, Console(name)
        self.trace = self.con.log.parent / 'trace.log'
        self.ahead = float('-inf')

    def now(self):
        """The phone's 1 MHz counter in seconds. The trace's file lags behind the phone; the reading that
        lags the least gives how far the trace's time is ahead of the counter."""
        with self.trace.open('rb') as f:
            f.seek(max(0, self.trace.stat().st_size - 4096))
            last = float(re.findall(rb'\[\s*([\d.]+)\] \[', f.read())[-1])
        now = emu.phone_us(self.name) / 1e6
        self.ahead = max(self.ahead, last - now)
        return now

    def ask(self, line, pattern):
        at = len(self.con.text())
        emu.serial_send(self.name, b'fw89 ' + line.encode() + b'\r')
        return wait(self.con, pattern, at, 40)

    def sounds(self):
        """The largest WAV and MIDI file of the stock's; a recording for a WAV shorter than 3 s."""
        files, folders = [], ['/data/Sounds']
        while folders:
            folder, at = folders.pop(0), len(self.con.text())
            emu.serial_send(self.name, f'ls -l "{folder}"\r'.encode())
            emu.phone_sleep(self.name, 1)
            self.ask('audio status', r'audio: status \d')  # the list is out before the next command runs
            for mode, size, name in re.findall(r'^ ([-d])\S+\s+(\d+) \S+ \S+ ([ -~]+)', self.con.text()[at:], re.M):
                if mode == 'd':
                    folders.append(f'{folder}/{name.strip().rstrip("/")}')
                elif ' ' not in folder + name.strip():  # "fw89 audio play" has no quotes
                    files.append((int(size), f'{folder}/{name.strip()}'))
            if any(f.endswith('.mid') for _, f in files):
                break
        size, wav = max((f for f in files if f[1].endswith('.wav')), default=(0, None))
        if size < 96000:
            wav = '/data/song.wav'
            self.ask(f'mic 9 16000 {wav}', r'mic: PASS')
        return wav, max(f for f in files if f[1].endswith('.mid'))[1]

    def accessory(self, what, seconds=2):
        monitor(self.name, f'qom-set /machine/peripheral/IO_CONNECTOR accessory {what}')
        emu.phone_sleep(self.name, seconds)
        self.now()

    def with_headset(self, line, pattern, keys=()):
        """Starts LINE on the cable, has the headset in for a while and returns the trace's span."""
        start = self.now()
        self.ask(line, pattern)
        self.accessory('headset-' + self.kind, 1.5)
        for key in keys:
            run(*EMU, 'key', self.name, key)
            emu.phone_sleep(self.name, .3)
        emu.phone_sleep(self.name, .5)
        self.accessory('none', 1.5)
        self.accessory('data-cable', 1)
        return start, self.now()


def check(what, script, trace, span, first, steps, kind):
    """The requests in the span: the wanted "on", its volume changes, "off", with the amplifier's writes."""
    events = audio_scripts.read_trace(str(trace), *span, sgold=True)
    found, _ = sgold_call_trace.requests(script, events, headset=True)
    said = [sgold_call_trace.name(entry, request) for _, entry, request, _ in found]
    print(f'headset: {what}: {", ".join(said)}')
    for t, entry, request, wrong in found:
        require(not wrong, f'{what}: {sgold_call_trace.name(entry, request)} at {t}: the script writes\n'
                           f'  {wrong and wrong[0]}\nFW89\n  {wrong and wrong[1]}')
    on = next((i for i, s in enumerate(said) if s != 'over'), None)
    require(on is not None, f'{what}: no request of the script')
    # Where the script does the same for both, it can't be told which one was asked for.
    require(said[on].replace('mono', kind).startswith(first), f'{what}: {said[on]}, not {first}')
    require('over' in said[on:], f'{what}: no "off"')
    off = on + said[on:].index('over')
    volumes = [int(s.split()[4]) for s in said[on:off] if 'kHz ' in s]
    require(all(s.split()[0] in ('play', 'volume', 'record') for s in said[on:off]) and
            (not steps or len(set(volumes)) > 1), f'{what}: the volume did not change: {said}')
    begin, end = found[on][0], found[off][0]
    speaker = [e for t, e in events if begin < t < end and e[0] == 'pmic' and e[1] == 0x50 and e[2] != 0xB9]
    require(not speaker, f'{what}: the loudspeaker\'s amplifier is written: {speaker}')


def exercise(name, flash, phone, device, kind, image, made):
    script = audio_scripts.phone_script(audio_scripts.find_sgold_scripts(Path(flash).with_name(
        'stock.bin').read_bytes()), routes.TYPES[phone])
    p = Phone(name, kind)
    run(*EMU, 'start', name, '--device', device, '--flash', flash, '--rw', '--serial', '--sim', 'none',
        '--gsm', 'off', '--trace-io', 'DSP,PMIC', '--trace-time')
    try:
        wait(p.con, r'fw89_main: ui 0', timeout=120)
        wait(p.con, r'calls and headset by the routing script of this phone\'s', timeout=20)
        require(re.search(dsp_started(phone, image), p.con.text(), re.M), "not this phone's DSP stream")
        emu.phone_sleep(name, 4)
        wav, mid = ['/data/Sounds/a.wav', '/data/Sounds/b.mid'] if made else p.sounds()
        p.ask('audio vol 12', r'audio: vol 0')
        sides = phone in VOLUME_KEYS
        spans = [('song', p.with_headset(f'audio play {wav}', r'audio: play 0', ['kp_add', 'kp_add'] if sides else []),
                  f'play {kind} 16 kHz', sides)]
        keys = ['kp_subtract'] * 2 + ['kp_add'] * 3 if sides else []
        p.ask('audio stop', r'audio: stop')
        spans.append(('synth', p.with_headset(f'audio play {mid}', r'audio: play 0',
                                              keys), f'play {kind} 32 kHz', bool(keys)))
        p.ask('audio stop', r'audio: stop')
        if not keys:
            p.ask('audio vol 20', r'audio: vol 0')
            spans.append(('synth, loudest', p.with_headset(f'audio play {mid}', r'audio: play 0'),
                          f'play {kind} 32 kHz {len(routes.steps(script))}', False))
            p.ask('audio stop', r'audio: stop')
        for khz in (8, 16):
            spans.append((f'recording at {khz} kHz', p.with_headset(f'mic 9 {khz}000', r'mic:|microphone on'),
                          f'record {kind} {khz} kHz', False))
            emu.phone_sleep(name, 6)
        text = p.con.text()
        require(not re.search(FAULT, text), 'fault')
    finally:
        run(*EMU, 'stop', name)
        print('\n'.join(re.findall(r'^(?:audio|audiod|accessory|s66 mic|mic): [^\r\n]*', p.con.text(), re.M)))
    for what, span, first, steps in spans:
        check(what, script, p.trace, [t + p.ahead for t in span], first, steps, kind)
    print(f'PASS {phone.upper()}: {kind} headset')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', choices=['s66'], default='s66')
    parser.add_argument('--phone', choices=sorted(routes.TYPES), default='s66')
    parser.add_argument('--headset', choices=['stereo', 'mono'], default='stereo')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    base = os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base:
        print(f'skipped: FW89_FULLFLASH_{a.phone.upper()} not set')
        sys.exit(77)
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        tmp = Path(directory)
        stock = Path(base).read_bytes()
        (tmp / 'stock.bin').write_bytes(stock)
        made = a.phone in LAYOUT_A
        package(a.phone, bytes(songs(tmp, stock)) if made else stock, image, tmp / 'flash.bin')
        exercise(a.name, tmp / 'flash.bin', a.phone, stock_accessory.device_of(a.phone, directory), a.headset,
                 image, made)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration) as exc:
        sys.exit(f'FAIL {exc!r}')
