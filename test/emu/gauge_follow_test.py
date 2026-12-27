#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The battery level follows a discharge and agrees with the next start (doc/powerd.md, "Battery
gauge"; the owner's EL71 on 2026-12-19 showed 52 % for 8 minutes of heavy use, then 24 % at the
next start). One start of FW89's debug image on a copy of the fullflash; the emulator's battery is
driven through QOM on the phone's clock (/proc/uptime), and as the emulator has no load, the
screen's sag is set with it: the rested voltage less 10 mV while the screen is lit.

  1. From the UI's start, a load that drops the battery 85 mV for 40 s (the owner's camera, inside
     the gauge's first 2 minutes), the screen lit (backlight 600 s).
  2. The rested voltage falls 60 mV over 3 minutes, the screen lit.
  3. The screen off (backlight 5 s) for 90 s, at the rested voltage; then lit again for 60 s.
  4. "fw89 restart" at the rested voltage: the next start's first battery line.
Pass: the level shown ("powerd: battery ... percent=") falls during the session and never rises,
and the last one is within 10 points of the next start's.

  test/emu/gauge_follow_test.py --board el71|s75|s68|c81 [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
from powerd_test import EMU, FW89IMG, NL, ROOT, Phone, emu_ok, run  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

BATTERY = '/machine/peripheral/BATTERY'
REST_MV = 3800  # tools/emu/emu.py's BATTERY_MV
SAG_MV = 10
LOAD_MV = 85
LOAD_S = 40
FALL_MV = 60
FALL_S = 180
DARK_S = 90
LIT_S = 60
AGREE = 10
LINE = rb'powerd: battery mv=(\d+) raw=(\d+) offset=(-?\d+) load=(\d) capacity=(\d+) ' \
       rb'percent=(\d+)[^\r\n]*' + NL


def mon(name, line, tries=5):
    """'' once the monitor took the line, else its last answer (a busy host can time it out)."""
    for _ in range(tries):
        out = subprocess.run(EMU + ['mon', name, line], capture_output=True, text=True)
        if out.returncode == 0 and 'rror' not in out.stdout:
            return ''
        emu.phone_sleep(name, 1)
    return (out.stdout + out.stderr).strip() or f'exit {out.returncode}'


class Run:
    def __init__(self, phone, failures):
        self.phone, self.failures, self.mv = phone, failures, None

    def uptime(self):
        start = len(self.phone.log())
        emu_ok('serial', self.phone.name, '--send', 'cat /proc/uptime\\r')
        m = self.phone.wait(rb'\n\s*(\d+\.\d+)\s[^\r\n]*' + NL, start, 20)
        return float(m.group(1)) if m else None

    def battery(self, mv):
        mv = int(mv)
        if mv == self.mv:
            return
        err = mon(self.phone.name, f'qom-set {BATTERY} voltage {mv}')
        if err:
            self.failures.append(f'qom-set BATTERY voltage {mv}: {err}')
        else:
            self.mv = mv

    def until(self, t0, s, mv_at):
        """Sets mv_at(phone seconds since t0) every couple of seconds until s have passed."""
        while True:
            now = self.uptime()
            if now is None:
                self.failures.append('no answer to "cat /proc/uptime"')
                return False
            if now - t0 >= s:
                return True
            self.battery(mv_at(now - t0))
            emu.phone_sleep(self.phone.name, 1)


def levels(log):
    return [(int(m.group(6)), m.group(0).decode().strip()) for m in re.finditer(LINE, log)]


def check(phone, failures):
    if not phone.wait(rb'fw89_main: ui -?\d+' + NL, 0, 180):
        failures.append('FW89 did not start')
        return
    phone.release_end(0)
    if not phone.command('powerd set backlight 600', rb'powerd: set 0' + NL):
        failures.append('"powerd set backlight 600" failed')
        return
    r = Run(phone, failures)
    t0 = r.uptime()
    if t0 is None:
        failures.append('no answer to "cat /proc/uptime"')
        return
    print(f'load: from {t0:.0f} s, {LOAD_MV} mV for {LOAD_S} s', flush=True)
    if not r.until(t0, LOAD_S, lambda t: REST_MV - SAG_MV - LOAD_MV):
        return
    rest = lambda t: REST_MV - int(FALL_MV * min(t - LOAD_S, FALL_S) / FALL_S)  # noqa: E731
    print(f'fall: {FALL_MV} mV over {FALL_S} s, lit', flush=True)
    if not r.until(t0, LOAD_S + FALL_S, lambda t: rest(t) - SAG_MV):
        return
    start = len(phone.log())
    if not phone.command('powerd set backlight 5', rb'powerd: set 0' + NL) or \
            not phone.wait(rb'powerd: screen off', start, 60):
        failures.append('dark: the screen did not go off')
        return
    t1 = r.uptime()
    print(f'dark: {DARK_S} s at {REST_MV - FALL_MV} mV', flush=True)
    r.battery(REST_MV - FALL_MV)
    if not r.until(t1, DARK_S, lambda t: REST_MV - FALL_MV):
        return
    start = len(phone.log())
    r.battery(REST_MV - FALL_MV - SAG_MV)
    phone.command('powerd set backlight 600', rb'powerd: set 0' + NL)
    phone.key('up', 100)
    if not phone.wait(rb'powerd: screen on', start, 30):
        failures.append('lit: the screen did not light')
    t2 = r.uptime()
    if not r.until(t2, LIT_S, lambda t: REST_MV - FALL_MV - SAG_MV):
        return

    before = levels(phone.log())
    for (a, _), (b, line) in zip(before, before[1:]):
        if b > a:
            failures.append(f'the level rose without a charger: {line}')
    for _, line in before:
        print(f'session: {line}', flush=True)
    diag = re.findall(rb'powerd: gauge differs[^\r\n]*', phone.log())
    for d in diag:
        print(f'session: {d.decode()}', flush=True)
    if len(before) < 2 or before[-1][0] >= before[0][0]:
        failures.append(f'the level did not fall: {before[0][1] if before else None} '
                        f'... {before[-1][1] if before else None}')
    r.battery(REST_MV - FALL_MV)
    start = len(phone.log())
    emu_ok('serial', phone.name, '--send', 'fw89 restart\\r')
    if not phone.wait(rb'FW89 [0-9a-f]{8}', start, 120):
        failures.append('the phone did not start again after "fw89 restart"')
        return
    m = phone.wait(LINE, start, 120)
    if not m:
        failures.append('no battery line after the restart')
        return
    print(f'next start: {m.group(0).decode().strip()}', flush=True)
    last, nxt = before[-1][0] if before else -1, int(m.group(6))
    print(f'agree: {last} % at the end, {nxt} % at the next start', flush=True)
    if abs(last - nxt) > AGREE:
        failures.append(f'the level shown at the end ({last} %) and at the next start ({nxt} %) '
                        f'differ by more than {AGREE}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name (default: gauge-follow-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'gauge_follow: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    name = a.name or f'gauge-follow-{a.board}'
    work = out / name
    work.mkdir(exist_ok=True)
    flash = work / 'flash.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
         Path(base).resolve(), '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    failures = []
    phone = Phone(name, a.board, ROOT / 'tmp/gauge-shots')
    try:
        run(EMU + ['start', phone.name, '--device', f'siemens-{a.board}', '--flash', flash,
                   '--serial'])
        check(phone, failures)
    except subprocess.CalledProcessError as e:
        failures.append(f'emulator: {e}')
    finally:
        emu_ok('stop', phone.name)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: gauge-follow')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
