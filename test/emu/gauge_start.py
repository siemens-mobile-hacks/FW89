#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The battery level after a start with a bad first reading, and the supply's settle time
(doc/powerd.md, "The start's readings"; doc/hw/charging.md fact 76). One EL71 (or E71) start
of FW89's debug image on a copy of the fullflash, the emulator's battery and charger driven
through QOM:

  1. The battery reads 2900 mV at the start (the owner's EL71 read 2729, 3211 and 3600 mV at
     three starts while the battery was at 3780-3900 mV); as soon as powerd's first battery line
     is on the console it is set to 3800 mV. Within 30 s: no "powerd: alert low" or "alert
     empty", no shutdown, and a battery line with the level of 3800 mV (at least 40 %).
  2. The charger in and out within a few milliseconds of each other (the PMIC's USB bit while a
     plug comes out): platform/power logs both, powerd reports no supply ("powerd: charge
     state=" stays quiet for 3 s).
  3. The charger in and held: powerd's "charge state=wait" or "active" comes after it.
  4. A second start at 2900 mV throughout: still "shutdown battery-low-at-start", now on the
     median of the start's readings.

The emulator can't reproduce what a real watchdog reset left behind (doc/emu-gaps/
2026-12-18-gauge-start.md); the first reading is set through the battery's voltage instead.

  test/emu/gauge_start.py --board el71|e71 [--name N] [--no-build]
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
PMIC = '/machine/peripheral/PMIC'
LINE = rb'powerd: battery mv=(\d+) raw=(\d+) [^\r\n]*capacity=(\d+) percent=(\d+)[^\r\n]*' + NL


def mon(name, line):
    out = subprocess.run(EMU + ['mon', name, line], capture_output=True, text=True)
    return out.returncode == 0 and 'rror' not in out.stdout


def check(phone, failures):
    m = phone.wait(LINE, 0, 120)
    if not m:
        failures.append('no first battery line')
        return
    print(f'first: {m.group(0).decode().strip()}', flush=True)
    if not mon(phone.name, f'qom-set {BATTERY} voltage 3800'):
        failures.append('qom-set BATTERY voltage failed')
        return
    if not phone.wait(rb'fw89_main: ui -?\d+' + NL, 0, 120):
        failures.append('FW89 did not start')
        return
    phone.release_end(0)
    deadline, best = emu.PhoneDeadline(phone.name, 30), None
    while not deadline.expired():
        for x in re.finditer(LINE, phone.log()):
            best = x
        emu.phone_sleep(phone.name, 1)
    log = phone.log()
    for bad in (rb'powerd: alert (low|empty)', rb'powerd: shutdown'):
        if re.search(bad, log):
            failures.append(f'start: {bad.decode()} after a low first reading')
    if not best or int(best.group(4)) < 40:
        failures.append(f'start: last battery line {best.group(0).decode().strip() if best else None},'
                        ' expected the level of 3800 mV')
    else:
        print(f'start: {best.group(0).decode().strip()}', flush=True)

    start = len(phone.log())
    if not (mon(phone.name, f'qom-set {PMIC} charger true') and
            mon(phone.name, f'qom-set {PMIC} charger false')):
        failures.append('blip: the emulator has no charger (qom-set PMIC charger)')
        return
    emu.phone_sleep(phone.name, 3)
    log = phone.log()[start:]
    seen = re.findall(rb'charger: (\w+), events', log)
    print(f'blip: platform saw {[s.decode() for s in seen]}', flush=True)
    if re.search(rb'powerd: charge state=', log):
        failures.append('blip: powerd reported a supply that held for milliseconds')

    start = len(phone.log())
    mon(phone.name, f'qom-set {PMIC} charger true')
    if not phone.wait(rb'powerd: charge state=(wait|active)', start, 30):
        failures.append('held: no "powerd: charge state=" after the charger came')
    else:
        print('held: powerd reports the charger', flush=True)
    mon(phone.name, f'qom-set {PMIC} charger false')


def check_low(phone, failures):
    m = phone.wait(rb'powerd: low at start, median=(\d+)' + NL, 0, 120)
    if not m:
        failures.append('low: no "low at start, median=" for a start at 2900 mV')
        return
    if not phone.wait(rb'powerd: shutdown battery-low-at-start', m.end(), 20):
        failures.append('low: a start at 2900 mV throughout did not switch off')
        return
    print(f'low: median {m.group(1).decode()} mV, shutdown battery-low-at-start', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=['el71', 'e71'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name (default: gauge-start-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'gauge_start: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    name = a.name or f'gauge-start-{a.board}'
    work = out / name
    work.mkdir(exist_ok=True)
    flash = work / 'flash.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
         Path(base).resolve(), '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    failures = []
    for suffix, steps in (('', check), ('-low', check_low)):
        phone = Phone(name + suffix, a.board, ROOT / 'tmp/gauge-shots')
        try:
            run(EMU + ['start', phone.name, '--device', f'siemens-{a.board}', '--flash', flash,
                       '--serial', '--battery', '2900'])
            steps(phone, failures)
        except subprocess.CalledProcessError as e:
            failures.append(f'emulator: {e}')
        finally:
            emu_ok('stop', phone.name)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: gauge-start')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
