#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check timed vibration and cancellation on the PASIC trace."""
import argparse
import sys
from tempfile import TemporaryDirectory

from powerd_test import LIGHT_PWM1, ROOT, Phone, boot, emu, emu_ok, run, trace_until


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 's68'])
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    fw = [sys.executable, str(ROOT / 'tools/fw89.py')]
    opts = ['--board', args.board, '--debug']
    if not args.no_build:
        run(fw + ['build'] + opts)
    phone = Phone(args.name, args.board, None)
    failures = []

    def pulse(strength, ms):
        out = phone.command(f'powerd vibrate {strength} {ms}', rb'powerd: vibrate -?\d+\r?\n')
        if not out or 'powerd: vibrate 0' not in out:
            raise SystemExit(f'FAIL vibration request {strength} {ms}: {out}')

    with TemporaryDirectory(dir=ROOT / 'build', prefix=args.name) as work:
        flash = work + '/flash.bin'
        run(fw + ['flash'] + opts + ['--out', flash])
        try:
            if not boot(phone, flash, failures):
                raise SystemExit(f'FAIL {failures}')
            phone.release_end(0)
            pulse(100, 400)
            emu.phone_sleep(phone.name, 0.7)
            pulse(60, 2000)
            pulse(100, 10000)
            if not phone.command('powerd set brightness 1', rb'powerd: set 0\r?\n'):
                raise SystemExit('FAIL brightness during vibration')
            emu.phone_sleep(phone.name, 2.2)
            pulse(0, 0)
            writes = trace_until(phone, lambda w: sum(r == 0x47 for _, r, _ in w) >= 6)
            motor = [(t, v) for t, r, v in writes if r == 0x47]
            print(f'vibra: {motor}')
            if len(motor) < 6 or any(v for _, v in motor[:-5]):
                raise SystemExit('FAIL missing initialization or unexpected drive')
            (start, a), (stop, b), (first, c), (replacement, d), (cancel, e) = motor[-5:]
            if not (0 < a <= 84 and 0 < c <= 84 and 0 < d <= 84 and b == e == 0):
                raise SystemExit('FAIL vibration codes')
            if not any(replacement <= t < cancel and r == LIGHT_PWM1 for t, r, _ in writes):
                raise SystemExit('FAIL no backlight write during vibration')
            if not (replacement < first + 2 < cancel < replacement + 10):
                raise SystemExit('FAIL vibration replacement or cancellation')
            if not 0.38 <= stop - start <= 0.65:
                raise SystemExit('FAIL vibration timing')
            print('PASS vibration')
        finally:
            emu_ok('stop', phone.name)


if __name__ == '__main__':
    main()
