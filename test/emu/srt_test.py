#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The stock's SRT tones through audiod (doc/hw/srt.md): `fw89 audio srt N`.

Each tone writes the PMIC as the stock's player does: AMPLIFIER_GAIN_0 (0x40) and MONO_CONTROL
(0x42) read at every note, then gain 0x39 and MONO_CONTROL 0x04 unless they are already so, then
the gain of the volume step; MONO_CONTROL back as it was at the end. The time between two notes'
writes is the note's length in stock ticks (duration x 1300 / 6 / 1000 frames of 60/13 ms). The
ringer's PWM on CAPCOM1 CC5 is not traced by the emulator; the sound is not judged.

  test/emu/srt_test.py --board el71 [--base FULLFLASH] [--name N] [--no-build]
"""
import argparse
import os
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
from settings_test import BOOTED, TRACE  # noqa: E402
from uidemo import EMU, FW89IMG, ROOT, Phone, emu_ok, run, wait_registered  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

GAIN, MONO = 0x40, 0x42
TICK_MS = 60 / 13
GAIN_39, MONO_04 = 0x39, 0x04


def pmic_writes(rundir, first_line):
    """(time s, register, value) of the PMIC accesses in the trace from line first_line on."""
    p = rundir / 'trace.log'
    out = []
    if not p.exists():
        return out
    for line in p.read_text(errors='replace').splitlines()[first_line:]:
        m = TRACE.match(line)
        if m and m.group(2) == 'PMIC':
            out.append((float(m.group(1)), int(m.group(4), 16), int(m.group(5), 16), m.group(3)))
    return out


def trace_lines(rundir):
    p = rundir / 'trace.log'
    return len(p.read_text(errors='replace').splitlines()) if p.exists() else 0


def notes_of(accesses, gain):
    """The notes among the PMIC accesses of the audio block: each is the gain written after the
    registers were read, with its time."""
    notes, pending = [], None
    for t, reg, val, op in accesses:
        if reg not in (GAIN, MONO):
            continue
        if op == 'READ' and reg == GAIN:
            pending = t
        elif op == 'WRITE' and reg == GAIN and pending is not None and val == gain:
            notes.append(pending)
            pending = None
    return notes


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
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--trace-io', 'PMIC', '--trace-time', '--siemens-imei', '490154203237518',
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
        print(f'srt: tone 13 (one note of 10000 ms, then the end)', flush=True)
        mark = trace_lines(rundir)
        log_mark = phone.size()
        if err := phone.console(['audio', 'srt', '13']):
            failures.append(err)
        phone.wait(re.compile(rb'audiod: srt tone ended after \d+ ms'), log_mark, 30)
        time.sleep(0.5)  # the trace file is written in batches
        acc = pmic_writes(rundir, mark)
        audio = [x for x in acc if x[1] in (GAIN, MONO)]
        gain = next((v for _, r, v, op in audio if r == GAIN and op == 'WRITE' and v != GAIN_39),
                    None)
        print('srt: ' + ' '.join(f'{t - audio[0][0]:.3f} {"W" if op == "WRITE" else "R"} '
                                f'{r:02X}={v:02X}' for t, r, v, op in audio[:6]), flush=True)
        if gain is None:
            failures.append('tone 13 wrote no gain but 0x39')
        else:
            # The stock's first note: 0x39 and 0x04 (the registers were not so), then the gain.
            writes = [(r, v) for _, r, v, op in audio if op == 'WRITE']
            if writes[:3] != [(GAIN, GAIN_39), (MONO, MONO_04), (GAIN, gain)]:
                failures.append(f'tone 13 starts with {writes[:3]}, not 40=39, 42=04, 40={gain:02X}')
            # 10000 ms is 2166 stock ticks, 9996 ms; then MONO_CONTROL back as it was (0x00).
            mono = [(t, v) for t, r, v, op in audio if r == MONO and op == 'WRITE']
            last = mono[-1][0] - audio[0][0] if mono else 0
            if len(mono) != 2 or mono[-1][1] != 0 or not 9700 <= last * 1000 <= 10300:
                failures.append(f'tone 13 wrote MONO_CONTROL {[hex(v) for _, v in mono]} and lasted '
                                f'{last * 1000:.0f} ms, not 9996')
        ended = re.findall(rb'audiod: srt tone ended after (\d+) ms', phone.log.read_bytes()[log_mark:])
        if not ended or ended[0] != b'9996':
            failures.append(f'tone 13 counted {ended[0] if ended else b"?"} ms, not 9996')

        # Tone 1 loops until stopped: a note of 600 ms (130 ticks) and a pause of 148 ms (32
        # ticks, 150 ms); each writes the gain.
        mark = trace_lines(rundir)
        if err := phone.console(['audio', 'srt', '1']):
            failures.append(err)
        # 2.2 s of the phone's time, ten notes, however slowly the host runs it.
        deadline = emu.PhoneDeadline(name, 30)
        while True:
            time.sleep(0.5)
            acc = pmic_writes(rundir, mark)
            if not gain or len(notes_of(acc, gain)) >= 10 or deadline.expired():
                break
        if err := phone.console(['audio', 'srt', 'stop']):
            failures.append(err)
        time.sleep(0.5)
        acc += pmic_writes(rundir, mark)[len(acc):]
        notes = notes_of(acc, gain) if gain else []
        gaps = [(b - a) * 1000 for a, b in zip(notes, notes[1:])]
        print(f'srt: tone 1: {len(notes)} notes, gaps ' +
              ' '.join(f'{g:.0f}' for g in gaps), flush=True)
        if len(notes) < 9:
            failures.append(f'tone 1 made {len(notes)} notes in 30 s, fewer than 10')
        long_ = gaps[::2] + gaps[1::2]
        if any(not 560 <= g <= 640 for g in gaps[::2]) or any(not 120 <= g <= 180 for g in gaps[1::2]):
            failures.append(f'tone 1: a note or a pause is not 600 / 148 ms: {gaps[:4]}')
        stopped = pmic_writes(rundir, mark)[len(acc):]
        time.sleep(0.6)
        later = pmic_writes(rundir, mark)[len(acc) + len(stopped):]
        if [x for x in later if x[1] in (GAIN, MONO)]:
            failures.append('tone 1 went on writing the PMIC after "srt stop"')

        # No such tone: nothing is written.
        mark = trace_lines(rundir)
        log_mark = phone.size()
        if err := phone.console(['audio', 'srt', '99']):
            failures.append(err)
        time.sleep(0.5)
        if [x for x in pmic_writes(rundir, mark) if x[1] in (GAIN, MONO)]:
            failures.append('tone 99 (not in the table) wrote the PMIC')
        if not phone.wait(re.compile(rb'audiod: srt: no tone 99'), log_mark, 5):
            failures.append('no "no tone 99" on the console')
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
