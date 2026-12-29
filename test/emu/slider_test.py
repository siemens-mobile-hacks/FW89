#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The EL71's and the SL65's slider in the emulator (doc/ui/README.md, "Conventions"; doc/hw/keypad.md facts 15,
21, 24, 25), moved over QOM through the three settings of closing, with the PMIC trace:

  idle    "Lock on the idle screen", the default: in an app closing puts out only the keypad's light
          (LIGHT_PWM2); on the idle screen it locks, and the screen goes dark 3 s later
  keys    closed, locked and dark: a key lights the display alone, the next one says how to unlock;
          END asks, the centre key says no, the left softkey unlocks; held, END does nothing
  dark    END asks at once from the dark, and opening the slider unlocks
  hash    locked with the slider open, a held # unlocks
  always  "Always lock": from an app to the idle screen, locked; opening lights both and unlocks
  never   "Do nothing": closing changes nothing but the keypad's light, opening lights a dark phone

The emulator's slider passes half-way on each move; staying there is test/ui/slider.walk's.

  test/emu/slider_test.py --board el71|sl65 [--name N] [--no-build]
"""
import argparse
import contextlib
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'tools/emu'))
import data_image  # noqa: E402
import emu  # noqa: E402
import powerd_test as pt  # noqa: E402

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402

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

    def press(what, key, shown, hold=120):
        start = len(phone.log())
        phone.key(key, hold)
        expect(f'{what}: {key}', shown, start)

    def slide(what, is_open, *patterns):
        start = len(phone.log())
        move(phone, is_open)
        for name, pattern in patterns:
            expect(f'{what}: {name}', pattern, start)
        return start

    def stays(what, start, *patterns):
        emu.phone_sleep(phone.name, 4)
        seen = [p for p in patterns if re.search(p, phone.log()[start:])]
        print(f'{what}: {"ok" if not seen else seen}', flush=True)
        if seen:
            failures.append(f'{what}: {seen}')

    def setting(steps):
        """From the idle screen through the menu to the slider's choices, and back."""
        for key in ['center', 'hash'] + steps:
            phone.key(key, 120)
            emu.phone_sleep(phone.name, 0.5)
        press('setting', 'end', rb'ui: shown home keys')

    def slider_lock():
        text = phone.command('sys', rb'sys: OK' + pt.NL)
        return pt.field(text, 'slider_lock')

    def app():
        start = len(phone.log())
        phone.command('app-open files', rb'app-open: (OK|FAIL)[^\r\n]*' + pt.NL)
        expect('files open', rb'ui: shown files/', start)

    def darken(what):
        start = len(phone.log())
        phone.command('powerd set backlight 5', rb'powerd: set -?\d+' + pt.NL)
        expect(what, rb'powerd: screen off', start, 60)

    def lit_for_long():
        phone.command('powerd set backlight 30', rb'powerd: set -?\d+' + pt.NL)

    both, display, none = (PWM, PWM), (PWM, 0), (0, 0)
    locked, dark = ('locked', rb'ui: shown home\+toast'), ('dark', rb'powerd: screen off')
    lit = ('lit', rb'powerd: screen on')
    fully = ('fully open', rb'ui: slider open')  # half-way it stays locked
    phone.command('test-cfg trace=1 noanim=1', rb'test-cfg: (OK|FAIL)[^\r\n]*' + pt.NL)
    phone.command(f'powerd set brightness {LEVEL}', rb'powerd: set -?\d+' + pt.NL)

    if slider_lock() != '1':
        failures.append('idle: "Lock on the idle screen" is not the default')
    app()
    expect_light('idle: before', both)
    start = slide('idle: in an app', False, ('powerd told', rb'powerd: slider closed'))
    expect_light('idle: in an app', display)
    stays('idle: in an app nothing else', start, rb'ui: shown (?!files/)', rb'powerd: screen')
    slide('idle: in an app', True, ('open', rb'powerd: slider open'))
    expect_light('idle: open', both)
    press('idle', 'end', rb'ui: shown home keys')
    slide('idle: close', False, locked, dark)
    expect_light('idle: close', none)

    press('keys: dark', '5', lit[1])
    expect_light('keys: dark', display)
    press('keys', '5', rb'ui: shown home\+lockclosed')
    press('keys', 'volume_up', rb'ui: locked, key')
    press('keys', 'play_pause', rb'ui: locked, key')
    press('keys', 'end', rb'ui: shown home\+lockask')
    phone.shot('slider-ask')
    press('keys: no', 'center', rb'ui: shown home keys')
    start = len(phone.log())
    phone.key('end', 1200)
    stays('keys: held END', start, rb'ui: shown (?!home keys)', rb'powerd: (screen|switch) off')
    darken('keys: dark again')

    press('dark', 'end', rb'ui: shown home\+lockask')
    lit_for_long()
    expect_light('dark', display)
    press('dark', 'soft_left', rb'ui: shown home\+toast')
    press('dark: unlocked', 'center', rb'ui: shown menu')
    press('dark', 'end', rb'ui: shown home keys')
    slide('dark: open', True, ('open', rb'powerd: slider open'))
    slide('dark: close', False, locked, dark)
    press('dark: again', 'end', rb'ui: shown home\+lockask')
    slide('dark: from the question', True, ('unlocked', rb'ui: shown home keys'))
    press('dark: opened', 'center', rb'ui: shown menu')
    press('dark', 'end', rb'ui: shown home keys')

    press('hash: lock', 'hash', rb'ui: shown home\+toast', 1000)
    press('hash', '5', rb'ui: shown home\+lock ')
    press('hash: unlock', 'hash', rb'ui: shown home\+toast', 1000)

    # Settings, Keyboard, Keypad lock: the list opens on "Never" of the automatic lock, and up from there wraps
    # to the sounds.
    # Without Bluetooth the SL65's list has a row less above Keyboard.
    setting(['down'] * (6 if phone.board == 'el71' else 5) + ['center', 'center', 'up', 'up', 'center'])
    if slider_lock() != '2':
        failures.append(f'always: slider_lock={slider_lock()}')
    app()
    slide('always: close', False, locked, dark)
    expect_light('always: close', none)
    slide('always: open', True, lit, fully)
    expect_light('always: open', both)
    press('always: unlocked', 'center', rb'ui: shown menu')
    press('always', 'end', rb'ui: shown home keys')

    setting(['up', 'up', 'center'])  # as it was left, on "Always lock"
    if slider_lock() != '0':
        failures.append(f'never: slider_lock={slider_lock()}')
    start = slide('never: close', False, ('powerd told', rb'powerd: slider closed'))
    expect_light('never: close', display)
    stays('never: nothing else', start, rb'ui: shown (?!home keys)', rb'powerd: screen')
    press('never: unlocked', 'center', rb'ui: shown menu')
    press('never', 'end', rb'ui: shown home keys')
    darken('never: dark')
    slide('never: open', True, lit, fully)
    expect_light('never: open', both)


class Slider(pt.Phone):
    def __init__(self, name, board, shots):
        super().__init__(name, 'el71', shots)
        self.board = board
        if board == 'sl65':  # no music keys
            self.keys['play_pause'] = pt.QEMU_KEYS['VOLUME_DOWN']


def start(phone, flash, failures):
    if phone.board == 'el71':
        return pt.boot(phone, flash, failures)
    pt.run(pt.EMU + ['start', phone.name, '--device', 'siemens-sl65+slider', '--flash', flash, '--rw', '--serial',
                     '--sim', 'none', '--gsm', 'off', '--trace-io', 'PMIC', '--trace-time'])
    if not phone.wait(rb'input: END released', 0, 120):
        failures.append('FW89 did not start')
        return False
    return True


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'sl65'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='default: slider-test-<board>')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    variable = f'FW89_FULLFLASH_{a.board.upper()}'
    base = a.base or os.environ.get(variable)
    if not base:
        sys.exit(f'slider_test: set {variable} or --base')
    a.name = a.name or f'slider-test-{a.board}'
    image = 'el71' if a.board == 'el71' else 'sgold'
    out = ROOT / 'build' / image
    if not a.no_build:
        subprocess.run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', image], cwd=ROOT, check=True)
    work = out / 'slider-test'
    work.mkdir(exist_ok=True)
    flash = work / f'{a.board}.bin'
    if a.board == 'sl65':
        with contextlib.suppress(FileNotFoundError):
            flash.unlink()
        package('sl65', Path(base).read_bytes(), (out / 'fw89-sgold.img').read_bytes(), flash)
    else:
        pt.run([pt.FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
                Path(base).resolve(), '--image', out / 'fw89-el71.img', '--out', flash] +
               data_image.args('el71', out / 'gen/flashmap.json'))
    failures = []
    phone = Slider(a.name, a.board, work)
    phone.keys.update({'5': pt.QEMU_KEYS['NUM5'], 'hash': pt.QEMU_KEYS['HASH']})
    try:
        if start(phone, flash, failures):
            phone.release_end(0)
            check(phone, failures)
    finally:
        pt.emu_ok('stop', phone.name)
        flash.unlink(missing_ok=True)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: slider-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
