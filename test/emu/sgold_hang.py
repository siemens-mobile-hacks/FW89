#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD phone's DSP that stops answering (D123), on the emulator's DSP.

  test/emu/sgold_hang.py --board s66 [--phone c65] [--base FULLFLASH] --name N [--no-build]

"fw89 dsp-hang" (debug images) stops the DSP while a WAV plays, while the synth plays a MIDI file, while
the microphone records and while nothing uses it. Each time FW89 must take it for hung, reset it by the
stock's steps (doc/hw/sgold-s66-dsp.md "Restarting the DSP", read back from the register trace) and load
its stream again. The DSP's clock is on only while something uses it, stopped and started in the stock's order. The WAV goes on to its end, and sounds; the MIDI file and the recording end with an
error, and the next one runs. A phone whose drives lie unlike the S66's (sgold_audio.py) only records."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import wave

import numpy as np

from sgold_audio import LAYOUT_A, midi, with_files
from sgold_shell import Console, dsp_started, EMU, FAULT, ROOT, require, run, wait
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/emu')]
import audio  # noqa: E402
import emu  # noqa: E402
from tools.boardgen import boardgen  # noqa: E402
from tools.sgold.full import package  # noqa: E402

FREQ = 1320
SECONDS = 12
RST_REQ, DSP_INT, COM_SET, COM_CLR, COM_STAT = 0xF4400018, 0xF4400030, 0xF600001C, 0xF6000020, 0xF6000024
CGU_CON2, CGU_STAT, PIPE0 = 0xF45000AC, 0xF45000B0, 0xF600100A
ACCESS = re.compile(r'\] \[\w+\]\s+(WRITE|READ)\[\d\] ([0-9A-F]{8}): ([0-9A-F]+)')


def fixture(directory):
    directory.mkdir(parents=True)
    x = np.arange(16000 * SECONDS) * (2 * np.pi * FREQ / 16000)
    with wave.open(str(directory / 'W.wav'), 'wb') as out:
        out.setparams((1, 2, 16000, 0, 'NONE', ''))
        out.writeframes((12000 * np.sin(x)).astype('<i2').tobytes())
    midi(directory / 'M.mid')


class Phone:
    def __init__(self, name):
        self.name, self.con = name, Console(name)

    def send(self, text):
        at = len(self.con.text())
        emu.serial_send(self.name, f'fw89 {text}\r'.encode())
        return at

    def ask(self, text, answer, timeout=30):
        at = self.send(text)
        wait(self.con, answer, at, timeout)
        return re.search(answer, self.con.text()[at:])

    def status(self):
        m = self.ask('audio status', r'audio: status state=(\w+) pos=(\d+) ')
        return m[1], int(m[2])

    def play(self, path, reached):
        require(self.ask(f'audio play {path}', r'audio: play (-?\d+)')[1] == '0', f'{path} does not play')
        deadline = emu.PhoneDeadline(self.name, 40)
        while not deadline.expired():
            state, pos = self.status()
            if state == 'playing' and pos >= reached:
                return pos
            emu.phone_sleep(self.name, .3)
        raise ValueError(f'{path} did not reach {reached} ms')

    def hang(self):
        at = len(self.con.text())
        require(self.ask('dsp-hang', r'dsp-hang: (-?\d+)')[1] == '0', 'the DSP could not be stopped')
        return at

    def recovered(self, at, what, why='timeouts'):
        wait(self.con, rf'dsp: restarted after hang \({why}\) in \d+ us, restart \d+', at, 60)
        text = self.con.text()[at:]
        for line in re.findall(r'dsp: (?:hung|at the hang|restarted after)[^\r\n]*', text):
            print(f'hang: {what}: {line}')
        require(f'dsp: hung ({why})' in text, f'{what}: the log does not say that it hung')

    def ended(self):
        deadline = emu.PhoneDeadline(self.name, 60)
        while not deadline.expired():
            state, pos = self.status()
            if state != 'playing':
                return state, pos
            emu.phone_sleep(self.name, .5)
        raise ValueError('the track does not end')


def seconds_of_tone(path, skip=0):
    rate, x = audio.read_wav(path)
    span = audio.tone_span(x[skip:], rate, FREQ)
    return span.end - span.start if span else 0


def frames(name):
    path = ROOT / 'build/run' / name / 'audio.wav'
    return max(0, (path.stat().st_size - 44) // 4) if path.exists() else 0


def check_resets(trace, count):
    """The first reset boots the DSP; every other is a restart by the stock's steps, in their order."""
    ops = [(m[1], int(m[2], 16), int(m[3], 16)) for m in map(ACCESS.search, trace.read_text(
        errors='replace').splitlines()) if m]
    ups = [i for i, (kind, reg, value) in enumerate(ops)
           if kind == 'WRITE' and reg == RST_REQ and value & 1]
    require(len(ups) == count, f'{len(ups)} DSP resets, {count} restarts')
    for i in ups:
        before = [o for o in ops[max(0, i - 8):i] if o[0] == 'WRITE' and o[1] == COM_CLR]
        require(before and before[-1][2] == 0xFFFF, 'COM flags not cleared before the reset')
        after = [o for o in ops[i + 1:i + 400] if o[1] in (RST_REQ, DSP_INT, COM_STAT)]
        writes = [o for o in after if o[0] == 'WRITE'][:2]
        require([w[1] for w in writes] == [RST_REQ, DSP_INT] and not writes[0][2] & 1 and not writes[1][2] & 7,
                f'not the steps of the stock after the reset: {writes}')
        waited = after[:after.index(writes[0])]
        require(any(o[1] == COM_STAT for o in waited), 'the reset ends without a look at the COM flag')
        require(ops[i][2] & ~1 == writes[0][2], 'other bits of SCU_RST_REQ changed')
    print(f'hang: {count} restarts, each by the stock\'s steps')


def check_clock(trace, hung, *, offset=0):
    """Each stop as the stock's (doc/hw/sgold-s66-dsp.md "The DSP's clock"): IDLE, the DSP's clock seen off,
    then the two selectors; on again in the same order before the next command."""
    with trace.open('rb') as log:
        log.seek(offset)
        lines = log.read().decode(errors='replace').splitlines()
    state, booted = ((1, 7), True) if offset else ((2, 2), False)
    stops, cuts, wakes, last = 0, 0, 0, None
    word = idle = False  # the pipe has IDLE; it was the last command sent
    order = {(2, 2): (1, 2), (1, 2): (1, 7), (1, 7): (2, 7), (2, 7): (2, 2)}
    for match in filter(None, map(ACCESS.search, lines)):
        kind, reg, value = op = match[1], int(match[2], 16), int(match[3], 16)
        if reg != CGU_CON2:
            booted |= op[:2] == ('WRITE', COM_SET)
            require(state == (2, 2) or op[:2] != ('WRITE', COM_SET), 'a command to a stopped DSP')
            word = op == ('WRITE', PIPE0, 14) or (word and op[:2] != ('WRITE', PIPE0))
            if op[:2] == ('WRITE', COM_SET):
                idle, word = word and op[2] == 1, False
            last = op
            continue
        new = (value >> 28, value & 7)
        if kind == 'READ' or new == state or not booted:
            continue
        require(new == order[state], f'DSP clock {state} -> {new}')
        if new == (1, 2):
            clean = idle and last[:2] == ('READ', CGU_STAT) and not last[2] & 0x200
            stops += clean
            cuts += not clean
        wakes += new == (2, 2)
        state = new
    scope = ' (radio off)' if offset else ''
    print(f'hang: the DSP stopped {stops} times by IDLE, cut {cuts} times, woken {wakes} times{scope}')
    require(state == (1, 7), f'clock {state} at the end{scope}')
    require(stops >= 3 and wakes >= 3, f'expected at least 3 IDLE stops and 3 wakeups{scope}')
    require(cuts == hung, f'{cuts} cuts without IDLE, {hung} hangs with nobody using it')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], default='s66')
    parser.add_argument('--phone', default='s66')
    parser.add_argument('--base', type=Path)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    base = a.base or os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base:
        print(f'skipped: FW89_FULLFLASH_{a.phone.upper()} not set')
        sys.exit(77)
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold')
    image = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
    files = a.phone in LAYOUT_A
    device = f'siemens-{boardgen.R65_BSP.get(a.phone, a.phone)}' + ('' if a.phone in ('cx75', 'm75') else '+mic')
    phone = Phone(a.name)
    folder = phone.con.log.parent
    trace = folder / 'trace.log'
    radio_off_offset = 0
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        tmp = Path(directory)
        flash, mic, data = tmp / 'flash.bin', tmp / 'mic.wav', Path(base).read_bytes()
        if files:
            fixture(tmp / 'files/Sounds')
            data = bytes(with_files(tmp, data, tmp / 'files'))
        package(a.phone, data, image, flash)
        feed = subprocess.Popen([sys.executable, str(ROOT / 'tools/emu/micfeed.py'), str(mic), '--rate',
                                 '16000', '--freq', '1000', '--level', '-12'])
        try:
            run(*EMU, 'start', a.name, '--device', device, '--flash', flash, '--rw', '--serial', '--sim',
                'none', '--gsm', 'off', '--mic', mic, '--wav', '--trace-io', 'DSP,SCU,CGU', '--trace-time')
            wait(phone.con, r'fw89_main: ui 0', timeout=90)
            restarts = 0
            require('usage' not in phone.ask('mic 2 16000', r'mic: (PASS|FAIL)[^\r\n]*', 60)[0], 'no "fw89 mic"')
            require(re.search(dsp_started(a.phone, image), phone.con.text(), re.M),
                    "not the DSP stream of this phone's stock")
            if files:
                phone.play('/data/Sounds/W.wav', 2000)
                at, before = phone.hang(), frames(a.name)
                phone.recovered(at, 'WAV')
                state, pos = phone.ended()
                require(state == 'stopped' and pos >= 1000 * SECONDS - 300, f'the WAV ended at {pos} ms, {state}')
                require('the player starts over' in phone.con.text()[at:], 'the player was not set up again')
                emu.phone_sleep(a.name, 1)
                heard = seconds_of_tone(folder / 'audio.wav', before)
                print(f'hang: WAV: played to its end, {heard:.1f} s of the tone after the hang')
                require(heard > SECONDS - 5, 'the WAV is not heard after the restart')
                restarts += 1

                phone.play('/data/Sounds/M.mid', 500)
                at = phone.hang()
                phone.recovered(at, 'MIDI')
                state, pos = phone.ended()
                print(f'hang: MIDI: {state} at {pos} ms')
                phone.play('/data/Sounds/M.mid', 1500)
                phone.ended()
                restarts += 1

                # A layer 1 that searches finds the hang by its own commands.
                phone.ask('radio off', r'radio: off 0')
                at = phone.hang()
                phone.play('/data/Sounds/W.wav', 1000)
                phone.recovered(at, 'idle', 'IDLE')
                phone.ask('audio stop', r'audio: stop 0')
                restarts += 1
            at = len(phone.con.text())
            answer = phone.ask('mic 8 16000 hang', r'mic: (PASS|FAIL)[^\r\n]*', 60)[0]
            require('FAIL' in answer, 'a recording without frames counts as good')
            phone.recovered(at, 'microphone')
            answer = phone.ask('mic 3 16000', r'mic: (PASS|FAIL)[^\r\n]*', 60)[0]
            print(f'hang: microphone: the next recording: {answer}')
            require('PASS' in answer, 'no recording after the restart')
            restarts += 1
            if not files:  # until here with layer 1 searching: its use of the DSP ends now
                phone.ask('radio off', r'radio: off 0')
                # Searching can hold the clock on across the earlier recordings.
                radio_off_offset = trace.stat().st_size
                for _ in range(3):
                    answer = phone.ask('mic 1 16000', r'mic: (PASS|FAIL)[^\r\n]*', 60)
                    require(answer[1] == 'PASS', 'no recording with the radio off')
            require(not re.search(FAULT, phone.con.text()), 'firmware fault')
        finally:
            feed.kill()
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    check_resets(trace, restarts)
    check_clock(trace, int(files))
    if radio_off_offset:
        check_clock(trace, 0, offset=radio_off_offset)
    print(f'PASS {a.phone}: the DSP comes back from {restarts} hangs')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration) as exc:
        sys.exit(f'FAIL {exc!r}')
