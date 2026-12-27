#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Vibrations' length, rhythm, replacement and cancellation in the PMIC trace (doc/hw/vibra.md,
"FW89 runtime"): from the console, and from a MIDlet (test/java/midlets/vibra) that draws and
computes meanwhile."""
import argparse
import os
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory

from powerd_test import LIGHT_PWM1, ROOT, Phone, boot, emu, emu_ok, run, trace_until
from sgold_audio import with_files

sys.path.insert(0, str(ROOT))
import tools.fw89 as fw89  # noqa: E402
from tools.sgold.full import package  # noqa: E402

MOTOR = 0x47
# A start or a stop may come late by an interrupt's or a PMIC transfer's time.
EARLY, LATE = 0.004, 0.004
LENGTHS = (20, 50, 100, 200)
JAVA_LENGTHS = (10, 20, 50, 100, 200, 500, 1000)  # the MIDlet's
JAVA_STEP = 60


class SgoldPhone(Phone):
    def __init__(self, name, board):
        self.name, self.board = name, board
        self.dir = ROOT / 'build/run' / name
        self.keys = {'end': 'f4'}


def sgold_flash(board, work, data, flash):
    """The debug image and its packages on the phone's fullflash, with DATA on its disk."""
    base = Path(os.environ[f'FW89_FULLFLASH_{board.upper()}']).read_bytes()
    image = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
    package(board, with_files(work, base, data), image.read_bytes(), flash)
    fw89.write_sgold_apps(image, flash, None, fw89.default_packages('sgold-132x176', True))


def pulses(writes):
    """(start, seconds, drive) of every time the motor was on."""
    out, on = [], None
    for t, reg, v in writes:
        if reg != MOTOR:
            continue
        if on and (not v or v != on[1]):
            out.append((on[0], t - on[0], on[1]))
            on = None
        if v and not on:
            on = (t, v)
    return out


def rhythm(ms, on, off):
    """The pulses' lengths of a MIDlet's vibration of MS."""
    left, out = ms - ms % JAVA_STEP, []
    while left > 0:
        out.append(min(left, on) / 1000)
        left -= on + off
    return out


def fits(got, want):
    return len(got) == len(want) and all(w - EARLY <= g <= w + LATE for g, w in zip(got, want))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 's68', 's66'])
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    sgold = args.board == 's66'
    fw = [sys.executable, str(ROOT / 'tools/fw89.py')]
    opts = ['--board', 'sgold-132x176' if sgold else args.board, '--debug']
    if not args.no_build:
        run(fw + ['build'] + opts)
    phone = SgoldPhone(args.name, args.board) if sgold else Phone(args.name, args.board, None)
    failures = []
    beat = (240, 60) if sgold else (10, 10)

    def pulse(strength, ms):
        out = phone.command(f'powerd vibrate {strength} {ms}', rb'powerd: vibrate -?\d+\r?\n')
        if not out or 'powerd: vibrate 0' not in out:
            raise SystemExit(f'FAIL vibration request {strength} {ms}: {out}')

    def check(ok, what):
        print(f'vibra: {"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)

    with TemporaryDirectory(dir=ROOT / 'build', prefix=args.name) as work:
        flash = work + '/flash.bin'
        java = Path(work) / 'data/Java'
        java.mkdir(parents=True)
        for f in ('vibra.jar', 'vibra.jad'):
            shutil.copyfile(ROOT / 'test/java' / f, java / f)
        if sgold:
            sgold_flash(args.board, Path(work), java.parent, Path(flash))
        else:
            run(fw + ['flash'] + opts + ['--data-dir', java.parent, '--no-samples', '--out', flash])
        try:
            if not boot(phone, flash, failures, '--accessory', 'none'):
                raise SystemExit(f'FAIL {failures}')
            phone.release_end(0)
            emu.phone_sleep(phone.name, 2)
            check(not pulses(phone.pmic_writes()), 'no drive at the start')

            for ms in LENGTHS:
                pulse(100, ms)
                emu.phone_sleep(phone.name, ms / 1000 + 0.3)
            got = trace_until(phone, lambda w: len(pulses(w)) >= len(LENGTHS))
            on = [n for _, n, _ in pulses(got)]
            check(fits(on, [ms / 1000 for ms in LENGTHS]),
                  f'pulses of {LENGTHS} ms: {[round(n * 1000, 1) for n in on]}')

            begin = len(on)
            pulse(60, 2000)
            pulse(100, 10000)
            if not phone.command('powerd set brightness 1', rb'powerd: set 0\r?\n'):
                raise SystemExit('FAIL brightness during vibration')
            emu.phone_sleep(phone.name, 2.2)
            pulse(0, 0)
            writes = trace_until(phone, lambda w: len(pulses(w)) >= begin + 4)
            both = pulses(writes)[begin:]
            if len(both) != 4:  # the replaced one, then 500 ms of every second for 2.2 s
                raise SystemExit(f'FAIL vibration replacement: {both}')
            (first, some, a), (second, _, b), *_ = both
            last = both[-1][0] + both[-1][1]
            long = last - second
            check(0 < a <= b <= 84 and abs(first + some - second) < LATE and 2.1 < long < 9,
                  f'replaced at once, cancelled after {long:.2f} s, not at the first one\'s end')
            runs = [n for _, n, _ in both]
            check(max(runs) < 0.5 + LATE and sum(runs[1:]) < 0.65 * long + LATE,
                  f'pauses in a long one: {[round(n, 2) for n in runs]} s on')
            check(any(second <= t < second + long and reg == LIGHT_PWM1 for t, reg, _ in writes),
                  'the backlight set meanwhile')

            # The MIDlet's lengths while it draws without a pause and a thread of it computes.
            start = len(phone.log())
            if not phone.command('j2me open /data/Java/vibra.jar', rb'VibraMIDlet: ready', 60):
                raise SystemExit('FAIL the MIDlet did not start')
            emu.phone_sleep(phone.name, 1)
            before = len(pulses(phone.pmic_writes()))
            emu_ok('key', phone.name, '9')
            if not phone.wait(rb'VibraMIDlet: done', start, 90):
                raise SystemExit('FAIL the MIDlet did not finish')
            groups = []
            for t, n, _ in pulses(phone.pmic_writes())[before:]:
                if groups and t - end < 0.2:
                    groups[-1].append(n)
                else:
                    groups.append([n])
                end = t + n
            wants = [w for ms in JAVA_LENGTHS if (w := rhythm(ms, *beat))]
            check(len(groups) == len(wants), f'{len(groups)} of {len(wants)} Java vibrations')
            for got, want in zip(groups, wants):
                check(fits(got, want), f'Java: {len(got)} pulses, the motor on for '
                      f'{sum(got) * 1000:.0f} of {sum(want) * 1000:.0f} ms, one at most '
                      f'{max(got) * 1000:.1f} ms')
        finally:
            emu_ok('stop', phone.name)
    if failures:
        raise SystemExit(f'FAIL {args.board}: {failures}')
    print('PASS vibration')


if __name__ == '__main__':
    main()
