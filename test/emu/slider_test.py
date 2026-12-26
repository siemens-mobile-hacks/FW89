#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The EL71's slider in the emulator (doc/ui/README.md, "Conventions"; doc/hw/keypad.md facts 15,
21), moved over QOM, with the PMIC trace:

  close   closing it from an app goes to the idle screen, locked; the keypad's light (LIGHT_PWM2)
          goes off at once and the screen 3 s later
  dark    a key on the closed, dark phone lights the display alone
  open    opening it lights both and unlocks: Centre opens the menu
  dim     opening it on a dark, unlocked phone (Lock on close is no condition) lights it

The keypad lock's other rules and "Lock on close" off are test/ui/slider.walk's.

  test/emu/slider_test.py --board el71 [--name N] [--no-build]
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
import powerd_test as pt  # noqa: E402

SLIDER = '/machine/peripheral/SLIDER'
LEVEL = 3
PWM = pt.PWM[LEVEL]


def lights(phone, want):
    """(LIGHT_PWM1, LIGHT_PWM2) as the trace has them, once they are WANT or after 10 s."""
    def now(writes):
        last = {reg: v for _, reg, v in writes}
        return last.get(pt.LIGHT_PWM1), last.get(pt.LIGHT_PWM2)
    return now(pt.trace_until(phone, lambda w: now(w) == want))


def move(phone, is_open):
    return pt.emu_ok('mon', phone.name, 'qom-set', SLIDER, 'open', 'true' if is_open else 'false')


def check(phone, failures):
    def expect(what, pattern, start, timeout=20):
        ok = phone.wait(pattern, start, timeout) is not None
        print(f'{what}: {"ok" if ok else "missing"}', flush=True)
        if not ok:
            failures.append(what)
        return ok

    def expect_light(what, want):
        got = lights(phone, want)
        print(f'{what}: display {got[0]}, keypad {got[1]}', flush=True)
        if got != want:
            failures.append(f'{what}: display and keypad light {got}, want {want}')

    phone.command('test-cfg trace=1 noanim=1', rb'test-cfg: (OK|FAIL)[^\r\n]*' + pt.NL)
    phone.command(f'powerd set brightness {LEVEL}', rb'powerd: set -?\d+' + pt.NL)
    start = len(phone.log())
    phone.command('app-open files', rb'app-open: (OK|FAIL)[^\r\n]*' + pt.NL)
    expect('files open', rb'ui: shown files/', start)
    expect_light('before', (PWM, PWM))

    start = len(phone.log())
    move(phone, False)
    expect('close: powerd told', rb'powerd: slider closed', start)
    expect('close: idle and locked', rb'ui: shown home\+toast', start)
    expect('close: dark', rb'powerd: screen off', start)
    expect_light('close', (0, 0))

    start = len(phone.log())
    phone.key('center', 120)
    expect('dark: a key lights it', rb'powerd: screen on', start)
    expect_light('dark', (PWM, 0))
    start = len(phone.log())
    phone.key('center', 120)
    expect('dark: still locked', rb'ui: locked, key', start)

    start = len(phone.log())
    move(phone, True)
    expect('open: powerd told', rb'powerd: slider open', start)
    expect_light('open', (PWM, PWM))
    start = len(phone.log())
    phone.key('center', 120)
    expect('open: unlocked', rb'ui: shown menu', start)

    phone.key('end', 120)
    move(phone, False)
    expect('dim: closed and dark', rb'powerd: screen off', start)
    start = len(phone.log())
    move(phone, True)
    expect('dim: lit by opening', rb'powerd: screen on', start)
    expect_light('dim', (PWM, PWM))


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_EL71)')
    p.add_argument('--name', default='slider-test-el71')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get('FW89_FULLFLASH_EL71')
    if not base:
        sys.exit('slider_test: set FW89_FULLFLASH_EL71 or --base')
    out = ROOT / 'build/el71-debug'
    if not a.no_build:
        subprocess.run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', 'el71',
                        '--debug'], cwd=ROOT, check=True)
    work = out / 'slider-test'
    work.mkdir(exist_ok=True)
    flash = work / 'flash.bin'
    pt.run([pt.FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
            Path(base).resolve(), '--image', out / 'fw89-el71.img', '--out', flash] +
           data_image.args('el71', out / 'gen/flashmap.json'))
    failures = []
    phone = pt.Phone(a.name, 'el71', work)
    try:
        if pt.boot(phone, flash, failures):
            phone.release_end(0)
            check(phone, failures)
    finally:
        pt.emu_ok('stop', phone.name)
        flash.unlink(missing_ok=True)
    for f in failures:
        print(f'FAIL el71: {f}')
    print(f'{"PASS" if not failures else "FAIL"} el71: slider-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
