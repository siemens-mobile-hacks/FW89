#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tones of notes through audiod (doc/hw/srt.md).

The ringer: `fw89 audio srt N` plays the stock's tone N on CAPCOM1's CC5: a note is timer 0's reload
value and its compare value 0 is a pause. The PMIC is written only at the tone's start (mute, the
gain's rise in ten steps of 100 ms, facts 14 and 15) and at its end.

The DSP's generator, on the board's recorded sound: the same tone on the loudspeaker, then a call's
own tones (`fw89 audio call-state`, services/audiod/src/call_tone.c) after a call. In one, where the
emulator has no speech to mix them with, the blocks the DSP gets. Last, the first tone after the
DSP's sleep.

  test/emu/srt_test.py --board el71 [--base FULLFLASH] [--name N] [--no-build]
"""
import argparse
import os
import re
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
from settings_test import BOOTED, TRACE  # noqa: E402
from uidemo import EMU, FW89IMG, ROOT, Phone, emu_ok, run, wait_registered  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import audio  # noqa: E402
import emu  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from audio_scripts import read_trace  # noqa: E402

GAIN, MONO = 0x40, 0x42
MUTE, RINGER = 0x39, 0x04
RELOAD, COMPARE = 0xF4100044, 0xF4100018  # CAPCOM1 T0REL and CC5
RISE = [0x1C, 0x1B, 0x1A, 0x18, 0x17, 0x15, 0x13, 0x11, 0x0F, 0x0C]  # srt.md fact 15


def writes(rundir, first_line, registers):
    """(time s, register, value) of the writes to the registers from the trace's line on."""
    out = []
    for line in (rundir / 'trace.log').read_text(errors='replace').splitlines()[first_line:]:
        m = TRACE.match(line)
        if m and m.group(3) == 'WRITE' and int(m.group(4), 16) in registers:
            out.append((float(m.group(1)), int(m.group(4), 16), int(m.group(5), 16)))
    return out


def trace_lines(rundir):
    return len((rundir / 'trace.log').read_text(errors='replace').splitlines())


def pitch(reload):
    """Hz of a reload value: 26 MHz through the 16-bit timer (srt.md fact 17)."""
    return 26e6 / (0x10000 - reload)


def ringer(phone, rundir, failures):
    """The stock's tones 13 (one note of 10000 ms) and 1 (600 ms and a pause of 150 ms, for ever)."""
    mark, log_mark = trace_lines(rundir), phone.size()
    if err := phone.console(['audio', 'srt', '13']):
        failures.append(err)
    phone.wait(re.compile(rb'audiod: srt tone ended after \d+ ms'), log_mark, 40)
    time.sleep(0.5)  # the trace file is written in batches
    pmic = writes(rundir, mark, {GAIN, MONO})
    print('srt: tone 13: ' + ' '.join(f'{t - pmic[0][0]:.3f} {r:02X}={v:02X}' for t, r, v in pmic),
          flush=True)
    gains = [(t, v) for t, r, v in pmic if r == GAIN and v != MUTE]
    mono = [(t, v) for t, r, v in pmic if r == MONO]
    steps = [v for _, v in gains]
    if [(r, v) for _, r, v in pmic[:2]] != [(GAIN, MUTE), (MONO, RINGER)]:
        failures.append(f'tone 13 does not start with 40={MUTE:02X} 42={RINGER:02X}')
    if len(steps) < 2 or steps != sorted(steps, reverse=True) or not set(steps[:-1]) <= set(RISE):
        failures.append(f'tone 13 rises over {[hex(s) for s in steps]}, not the table of fact 15')
    elif not 600 <= (gains[-1][0] - gains[0][0]) * 1000 <= 2200:
        failures.append(f'tone 13 rises for {(gains[-1][0] - gains[0][0]) * 1000:.0f} ms')
    if len(mono) != 2 or mono[1][1] != 0 or not 9.7 <= mono[1][0] - mono[0][0] <= 10.3:
        failures.append(f'tone 13 wrote MONO_CONTROL {[hex(v) for _, v in mono]} in '
                        f'{mono[-1][0] - mono[0][0] if mono else 0:.2f} s, not twice in 10 s')

    mark = trace_lines(rundir)
    if err := phone.console(['audio', 'srt', '1']):
        failures.append(err)
    deadline = emu.PhoneDeadline(phone.name, 60)
    while len(writes(rundir, mark, {RELOAD})) < 5 and not deadline.expired():
        time.sleep(0.5)
    if err := phone.console(['audio', 'srt', 'stop']):
        failures.append(err)
    time.sleep(0.5)
    w = writes(rundir, mark, {RELOAD, COMPARE})
    starts = [(t, v) for t, r, v in w if r == RELOAD]
    pauses = [t for t, r, v in w if r == COMPARE and v == 0]
    lengths = [(next((p for p in pauses if p > t), 0) - t) * 1000 for t, _ in starts[:4]]
    periods = [(b[0] - a[0]) * 1000 for a, b in zip(starts, starts[1:])]
    print('srt: tone 1: ' + ' '.join(f'{pitch(v):.0f} Hz' for _, v in starts[:4]) + ', notes ' +
          ' '.join(f'{n:.0f}' for n in lengths) + ' ms, passes ' +
          ' '.join(f'{n:.0f}' for n in periods) + ' ms', flush=True)
    if len(starts) < 5 or any(not 1900 <= pitch(v) <= 1960 for _, v in starts):
        failures.append('tone 1 is not a row of notes of 1900 Hz (1953 on this timer)')
    if any(not 575 <= n <= 640 for n in lengths) or any(not 720 <= n <= 790 for n in periods[:4]):
        failures.append(f'tone 1 has notes of {lengths} ms every {periods} ms, not 600 every 750')
    mark = trace_lines(rundir)
    time.sleep(2)
    if writes(rundir, mark, {GAIN, MONO, RELOAD, COMPARE}):
        failures.append('tone 1 went on after "srt stop"')

    mark, log_mark = trace_lines(rundir), phone.size()
    phone.console(['audio', 'srt', '99'])
    if not phone.wait(re.compile(rb'audiod: srt: no tone 99'), log_mark, 10):
        failures.append('no "no tone 99" on the console')
    time.sleep(0.5)
    if writes(rundir, mark, {GAIN, MONO, RELOAD, COMPARE}):
        failures.append('tone 99 (not in the table) sounded')


def generator(phone, rundir, failures):
    wav = rundir / 'audio.wav'

    def record(what, commands, seconds):
        """The sound from the first command until the phone's seconds have gone by."""
        rate, x = audio.read_wav(wav)
        begin = len(x)
        for c in commands:
            if err := phone.console(['audio', *c.split()]):
                failures.append(f'{what}: {err}')
        emu.phone_sleep(phone.name, seconds)
        time.sleep(0.5)
        rate, x = audio.read_wav(wav)
        return rate, x[begin:]

    def expect(what, commands, seconds, notes, count, level, endless=False):
        """The recorded sound is notes [(Hz, ms), ...], the gaps' Hz None, `count` times in all;
        level: the least and the most dBFS. Returns the notes' level."""
        rate, x = record(what, commands, seconds)
        segs = audio.active_segments(x, rate, threshold_db=-60, window_ms=5)
        heard = []
        for s, e in segs:
            part = audio.mono(x)[int(s * rate):int(e * rate)]
            heard.append((audio.dominant_frequency(part, rate), (e - s) * 1000, audio.rms_db(part)))
        print(f'srt: {what}: ' + ' '.join(f'{f:.0f} Hz {ms:.0f} ms {db:.1f} dBFS;'
                                         for f, ms, db in heard[:8]) + f' {len(heard)} in all',
              flush=True)
        if len(heard) < count if endless else len(heard) != count:
            failures.append(f'{what}: {len(heard)} sounds, not {count}')
        for f, ms, db in heard[:count]:
            if not any(abs(f - hz) <= hz * 0.02 and abs(ms - length) <= 30 for hz, length in notes):
                failures.append(f'{what}: a sound of {f:.0f} Hz for {ms:.0f} ms, not one of {notes}')
                break
            if not level[0] <= db <= level[1]:
                failures.append(f'{what}: {db:.1f} dBFS, not {level[0]} to {level[1]}')
                break

    def blocks(what, commands, seconds):
        """The generator's blocks (doc/hw/srt.md fact 20) from the first command on, as
        [(seconds, sounds), ...]. A call's graph makes no sound without a network's speech."""
        mark = trace_lines(rundir)
        record(what, commands, seconds)
        with tempfile.NamedTemporaryFile('w', suffix='.log') as f:
            f.write('\n'.join((rundir / 'trace.log').read_text(errors='replace')
                              .splitlines()[mark:]) + '\n')
            f.flush()
            sent = [(t, any(w & 0xFFFF for w in e[3][7:10])) for t, e in read_trace(f.name)
                    if e[0] == 'dsp' and e[1] == 43 and e[3][0] & 0xFFFF == 0xFFF7]
        print(f'srt: {what}: ' + ' '.join(f'{t - sent[0][0]:.3f} {"on" if on else "off"}'
                                         for t, on in sent), flush=True)
        return sent

    loud, quiet = (-45, -3), (-55, -20)
    expect('tone 1 on the DSP', ['srt 1 1'], 3.9, [(1900, 600)], 5, loud, endless=True)
    record('stop', ['srt stop'], 1)
    expect('busy', ['call-state 1', 'call-state 6 17'], 7, [(425, 500)], 5, quiet)
    expect('dropped', ['call-state 4', 'call-state 6 41'], 4, [(425, 200)], 3, quiet)
    expect('hung up', ['call-state 4', 'call-state 6 0'], 2, [], 0, quiet)
    record('a call', ['call on', 'call-state 4'], 3)
    sent = blocks('waiting', ['call-state 7'], 5)
    gaps = [(b[0] - a[0]) * 1000 for a, b in zip(sent, sent[1:])][:4]
    if [on for _, on in sent[:5]] != [True, False, True, False, True] or any(
            abs(gap - want) > 30 for gap, want in zip(gaps, (200, 600, 200, 3000))):
        failures.append(f'waiting: blocks {sent}, not 200 ms on, 600 off, 200 on, 3000 off')
    if any(on for _, on in blocks('the call goes on', ['call-state 4'], 5)):
        failures.append('the tone for a waiting call goes on after it')
    sent = blocks('an alarm', ['beep 5'], 2)
    if [on for _, on in sent] != [True, False] or abs((sent[1][0] - sent[0][0]) * 1000 - 210) > 30:
        failures.append(f'an alarm in the call: blocks {sent}, not 210 ms on, then off')
    record('its end', ['call-state 6 0', 'call off', 'call-state 0'], 2)


def after_sleep(phone, rundir, failures):
    """The first sound after powerd has stopped the DSP (doc/powerd.md) starts whole and without a
    click: tone 1's first note against its second."""
    log = phone.size()
    if err := phone.console(['radio', 'off']):
        failures.append(f'after the sleep: {err}')
    if not phone.wait(re.compile(rb'powerd: dsp gated 0\r?\n'), log, 60):
        failures.append('after the sleep: the DSP was not stopped')
        return
    rate, x = audio.read_wav(rundir / 'audio.wav')
    begin = len(x)
    if err := phone.console(['audio', 'srt', '1', '1']):
        failures.append(f'after the sleep: {err}')
    emu.phone_sleep(phone.name, 2)
    phone.console(['audio', 'srt', 'stop'])
    time.sleep(0.5)
    rate, x = audio.read_wav(rundir / 'audio.wav')
    x = audio.mono(x)[begin:]
    # A call leaves the emulated DAC at a constant -59 dBFS until the next sound; the notes are at -38.
    segs = audio.active_segments(x, rate, threshold_db=-50, window_ms=5)[:2]
    notes = [((e - s) * 1000, float(abs(x[int(s * rate):int(e * rate)]).max())) for s, e in segs]
    print('srt: after the sleep: ' + ' '.join(f'{ms:.0f} ms peak {p:.4f}' for ms, p in notes),
          flush=True)
    if len(notes) != 2 or any(abs(ms - 600) > 30 for ms, _ in notes):
        failures.append(f'after the sleep: notes {notes}, not 600 ms each')
    elif notes[0][1] > notes[1][1] * 1.05:
        failures.append('after the sleep: the first note starts with a click')


def check(a, base):
    failures = []
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    flash = out / f'flash-test-srt.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base', base,
         '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    name = a.name or f'srt-{a.board}'
    rundir = ROOT / 'build/run' / name
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial', '--wav',
               '--trace-io', 'PMIC,CAPCOM1,DSP', '--trace-time', '--siemens-imei', '490154203237518',
               '--siemens-esn', '12345678'])
    try:
        phone = Phone(name, a.board)
        if not phone.wait(BOOTED, 0, 90):
            return ['no "fw89_main: bus OK"']
        if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
                re.compile(rb'input: END released\r?\n'), 0, timeout=60):
            return ['no "input: END released"']
        if err := wait_registered(phone.name):
            print(f'note: {err}', flush=True)
        ringer(phone, rundir, failures)
        generator(phone, rundir, failures)
        after_sleep(phone, rundir, failures)
    finally:
        emu_ok('stop', name)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: srt-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'srt_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: srt')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
