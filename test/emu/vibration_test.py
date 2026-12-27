#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Vibrations' length, rhythm, replacement and cancellation in the PMIC trace (doc/hw/vibra.md,
"FW89 runtime"): from the console, the stock's patterns against those in the phone's own dump, from
the list that chooses one, from a MIDlet (test/java/midlets/vibra) that draws and computes
meanwhile, and a crash that stops the motor."""
import argparse
import os
from pathlib import Path
import shutil
import sys
import time
from tempfile import TemporaryDirectory

from powerd_test import LIGHT_PWM1, ROOT, Phone, boot, emu, emu_ok, run
from sgold_audio import with_files

sys.path.insert(0, str(ROOT))
import tools.fw89 as fw89  # noqa: E402
from tools.re import vibra_patterns  # noqa: E402
from tools.sgold.full import package  # noqa: E402

MOTOR = 0x47
# A start or a stop may come late by an interrupt's or a PMIC transfer's time.
EARLY, LATE = 0.004, 0.004
SPLIT, APART = 1.35, 1.7  # seconds of silence that part two items, and that the test leaves
LENGTHS = (20, 50, 100, 200)
RING_S66 = 9
JAVA_LENGTHS = (10, 20, 50, 100, 200, 500, 1000)  # the MIDlet's
JAVA_STEP = 60
TICK = 0.01  # the system tick: a pattern's edges come at the first one after the stock's
PATTERN, TEST = 512, 31  # POWERD_VIBRATE_PATTERN, POWERD_PATTERN_TEST
FAINT = 10  # the calibration's lowest level: less is a pause (doc/hw/vibra.md)


class SgoldPhone(Phone):
    def __init__(self, name, board):
        self.name, self.board = name, board
        self.dir = ROOT / 'build/run' / name
        self.keys = {'end': 'f4', 'center': 'kp_enter', 'down': 'down'}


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


def runs(writes):
    """(start, seconds) of every time the motor was on, at whatever drive."""
    out = []
    for t, n, _ in pulses(writes):
        if out and t - sum(out[-1]) < 0.001:
            out[-1] = (out[-1][0], t + n - out[-1][0])
        else:
            out.append((t, n))
    return out


def stock_runs(steps, seconds):
    """The same of a stock's pattern [(ticks, strength)] repeated for so long, from 0."""
    out, at = [], 0
    while at < seconds - 1e-6:
        for ticks, strength in steps:
            n = min(ticks * 0.06 / 13, seconds - at)
            if strength >= FAINT and n > 1e-6:
                if out and at - sum(out[-1]) < 1e-6:
                    out[-1] = (out[-1][0], at + n - out[-1][0])
                else:
                    out.append((at, n))
            at += n
    return out


def like_stock(got, want):
    """What differs between the runs of a pattern and the stock's; None if nothing does."""
    if len(got) != len(want):
        return f'{len(got)} runs, the stock {len(want)}'
    first = got[0][0] - want[0][0]
    for i, ((t, n), (st, sn)) in enumerate(zip(got, want)):
        if abs(t - first - st) > TICK + LATE or abs(n - sn) > TICK + LATE:
            return f'run {i}: {n * 1000:.1f} ms at {t - first:.3f} s, the stock {sn * 1000:.1f} at {st:.3f}'
    on, stock = sum(n for _, n in got), sum(n for _, n in want)
    if on > stock * 1.01 + TICK:
        return f'on for {on:.3f} s, the stock {stock:.3f}'
    gaps = [b[0] - sum(a) for a, b in zip(got, got[1:])]
    if gaps and min(gaps) < 0.006:
        return f'a pause of {min(gaps) * 1000:.1f} ms'
    return None


def items(writes):
    """The writes to the motor between two pauses longer than any inside one item of the test."""
    out, end = [], None
    for w in (w for w in writes if w[1] == MOTOR):
        if w[2] and (end is None or w[0] - end > SPLIT):
            out.append([])
        if out:
            out[-1].append(w)
            end = w[0]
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
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81', 's66'])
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
    dump = Path(os.environ[f'FW89_FULLFLASH_{args.board.upper()}']).read_bytes()
    stock = vibra_patterns.read(dump, sgold)
    if not stock:
        raise SystemExit(f'FAIL no vibration patterns in FW89_FULLFLASH_{args.board.upper()}')

    def say(text, answer, timeout=20):
        """phone.command() without a process of its own, which takes seconds on a loaded host."""
        start = len(phone.log())
        emu.serial_send(phone.name, f'fw89 {text}\r'.encode())
        m = phone.wait(answer, start, timeout)
        return phone.log()[start:m.end()].decode(errors='replace') if m else None

    def pulse(strength, ms):
        out = say(f'powerd vibrate {strength} {ms}', rb'powerd: vibrate -?\d+\r?\n')
        if not out or 'powerd: vibrate 0' not in out:
            raise SystemExit(f'FAIL vibration request {strength} {ms}: {out}')

    plays = []  # (what, the stock's runs), judged after the end: the trace comes in blocks

    def play(what, act, want):
        act()
        emu.phone_sleep(phone.name, sum(want[-1]) + APART)
        plays.append((what, want))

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
            # Settings > Sound > Call vibration: the next row's pattern plays once.
            for key in ('center', 'hash', *['down'] * (2 if sgold else 3), 'center', 'down', 'down', 'down'):
                emu_ok('key', phone.name, 'kp_divide') if key == 'hash' else phone.key(key, 120)
                emu.phone_sleep(phone.name, 0.4)
            emu.shot(phone.name, phone.dir / 'vibration-sound.png')
            phone.key('center', 120)
            emu.phone_sleep(phone.name, 1)
            emu.shot(phone.name, phone.dir / 'vibration-list.png')
            order = sorted(stock)
            at = order.index(RING_S66 if sgold else 2)
            for key, number in (('down', order[at + 1]), ('center', order[at + 1])):
                play(f'"{key}" in the list plays {number} once', lambda: phone.key(key, 120),
                     stock_runs(stock[number], sum(t for t, _ in stock[number]) * 0.06 / 13))
            emu.shot(phone.name, phone.dir / 'vibration-chosen.png')
            phone.key('end', 120)
            emu.phone_sleep(phone.name, 1)

            for ms in LENGTHS:
                pulse(100, ms)
                emu.phone_sleep(phone.name, ms / 1000 + 0.3)
            emu.phone_sleep(phone.name, APART)
            pulse(60, 5000)
            pulse(100, 200000)  # far longer than the cancel can be late
            if not say('powerd set brightness 1', rb'powerd: set 0\r?\n'):
                raise SystemExit('FAIL brightness during vibration')
            emu.phone_sleep(phone.name, 5.2)
            pulse(0, 0)
            emu.phone_sleep(phone.name, APART)

            # Each of the stock's patterns that the phone offers, repeated.
            for number, steps in sorted(stock.items()):
                play(f'pattern {number} as the stock plays it',
                     lambda: pulse(PATTERN + number, 3000), stock_runs(steps, 3))

            # The stock's test of its motor: 1 s on, 1 s off (SGOLD: the phone's ring).
            play('the stock\'s test', lambda: pulse(PATTERN + TEST, 3000),
                 stock_runs(stock[RING_S66] if sgold else [(217, 100), (217, 0)], 3))

            # The MIDlet's lengths while it draws without a pause and a thread of it computes.
            start = len(phone.log())
            if not say('j2me open /data/Java/vibra.jar', rb'VibraMIDlet: ready', 60):
                raise SystemExit('FAIL the MIDlet did not start')
            emu.phone_sleep(phone.name, 1)
            phone.key('down', 120)  # the first key only lights a dark screen
            emu.phone_sleep(phone.name, 0.5)
            emu_ok('key', phone.name, '9')
            if not phone.wait(rb'VibraMIDlet: done', start, 90):
                raise SystemExit('FAIL the MIDlet did not finish')
            emu.phone_sleep(phone.name, APART)
            pulse(PATTERN + TEST, 60000)
            emu.phone_sleep(phone.name, 0.15)  # it runs by now
            if not say('logs crash', rb'logs: crash\r?\n'):
                raise SystemExit('FAIL no crash')
            time.sleep(5)
            emu_ok('stop', phone.name)

            # The emulator writes its trace in blocks: it is whole only now.
            writes = phone.pmic_writes()
            done = items(writes)
            if len(done) != len(plays) + 4:
                raise SystemExit(f'FAIL the motor ran {len(done)} times, not {len(plays) + 4}: '
                                 f'{[(round(i[0][0], 2), len(i)) for i in done]}')
            (*listed, lengths, replaced), patterns, (java, crashed) = done[:4], done[4:-2], done[-2:]
            on = [n for _, n, _ in pulses(lengths)]
            check(fits(on, [ms / 1000 for ms in LENGTHS]),
                  f'pulses of {LENGTHS} ms: {[round(n * 1000, 1) for n in on]}')
            both = pulses(replaced)
            # However late the second request came: the motor rests after each run in the run's own
            # share, across the change too, and goes on when the first request's time is over.
            changes = [i for i in range(1, len(both)) if both[i][2] != both[i - 1][2]]
            drives = [d for _, _, d in both]
            if len(changes) != 1 or not 0 < drives[0] < drives[-1] <= 84:
                raise SystemExit(f'FAIL vibration replacement: {both}')
            most, ratio = (0.24, 130 / 240) if sgold else (0.5, 1)
            first, second, last = both[0][0], both[changes[0]][0], sum(both[-1][:2])
            check(4 < last - second < 190, f'cancelled {last - second:.2f} s after the change of strength')
            rests = [(n, b[0] - t - n) for (t, n, _), b in zip(both, both[1:])]
            check(all(n < most + LATE and rest > n * ratio - LATE for n, rest in rests),
                  f'runs and rests in a long one: {[(round(n, 2), round(r, 2)) for n, r in rests]} s')
            check(any(first <= t < last and reg == LIGHT_PWM1 for t, reg, _ in writes),
                  'the backlight set meanwhile')
            for (what, want), got in zip(plays, listed + patterns):
                wrong = like_stock(runs(got), want)
                check(not wrong, what + (f': {wrong}' if wrong else ''))
            groups = []
            for t, n, _ in pulses(java):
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

            # A crash in the middle of a run: the motor stops at once, for good.
            longest = max(n for _, n in runs(crashed))
            check(not crashed[-1][2] and longest <= (0.752 if sgold else 1.0) + TICK + LATE,
                  f'the motor is off after a crash, {longest * 1000:.0f} ms on at most')
        finally:
            emu_ok('stop', phone.name)
    if failures:
        raise SystemExit(f'FAIL {args.board}: {failures}')
    print('PASS vibration')


if __name__ == '__main__':
    main()
