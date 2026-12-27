#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The idle screen's Phone menu in the emulator (doc/ui/README.md, "power-menu"), on one board.

Builds the debug image (unless --no-build), makes a flash from the user's fullflash with UI
traces on, boots it with the serial console and checks, each step after the one before:
  menu:    END on the idle screen opens the menu ("ui: shown home+sheet");
  gsm off: once services/telephony reports a registration state, Turn GSM off (the third row)
           keeps the setting ("telephony: gsm off 0"), stops layer 1 ("telephony: radio off")
           and the status is "gsm off"; the stack's search stopped: layer 1's indication
           counters in two of telephony's reports 10 s apart after that ("fw89 telephony
           report 10") are the same, and no other status comes;
  restart: Restart (the second row) goes through powerd ("powerd: restart request",
           "power: restart: SCU reset as the stock's (...)", the SCU reset) and FW89 starts
           again, with GSM still off: the setting read at start ("telephony: l1 start 0, radio
           off", status "gsm off");
  gsm on:  Turn GSM on starts layer 1 ("telephony: radio on 0") and the search resumes (a
           status other than "gsm off" and "off");
  reset:   after a system reset of the emulator GSM is on from the start ("telephony: l1 start
           0" without "radio off");
  off:     Switch off (the first row) goes through powerd to "power: off".
Screenshots go to tmp/power-menu-shots/<board>-*.png. The instance is stopped.

  test/emu/power_menu_test.py --board el71|s75 [--name N] [--no-build] [--shots DIR]
"""
import argparse
import os
import re
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from power_test import EMU, ROOT, Phone, emu_ok, run  # noqa: E402
import emu  # noqa: E402  (tools/emu, on the path through power_test)

SHORT_MS = 120
IDLE = rb'ui: shown home keys'
SHEET = rb'ui: shown home\+sheet'
STATUS = rb'telephony: (searching|unregistered|registered|roaming|pin required) '
CRASH = re.compile(rb'up_assert|PANIC|ui: FAIL|Assertion failed')
REPORT = re.compile(rb'telephony: l1 requests [^|\r\n]*\| indications ([^\r\n]*)\r?\n')


class Failed(Exception):
    pass


def need(phone, pattern, start, what, timeout=60):
    m = phone.wait(pattern, start, timeout)
    if not m:
        raise Failed(what)
    return m


def menu(phone, rows_down):
    """END on the idle screen, then the row rows_down below the first, chosen with the centre."""
    start = len(phone.log())
    phone.key('end', SHORT_MS)
    need(phone, SHEET, start, 'END on the idle screen did not open its menu', 20)
    for _ in range(rows_down):
        phone.key('down', SHORT_MS)
    phone.key('center', SHORT_MS)
    return start


def booted(phone, start, label):
    need(phone, IDLE, start, f'{label}: no idle screen', 180)
    phone.release_end(start)


def gsm_off(phone):
    need(phone, STATUS, 0, 'gsm off: telephony never reported a registration state', 180)
    start = menu(phone, 2)
    need(phone, rb'telephony: gsm off 0\r?\n', start, 'gsm off: the setting was not kept')
    off = need(phone, rb'telephony: radio off\r?\n', start, 'gsm off: layer 1 did not stop')
    need(phone, rb'telephony: gsm off - signal 0', start, 'gsm off: the status is not "gsm off"')
    phone.shot('gsm-off')
    print('gsm off: kept, layer 1 stopped, status "gsm off"', flush=True)
    if not phone.command('telephony report 10', rb'telephony: report every 10 0\r?\n'):
        raise Failed('gsm off: no answer to "fw89 telephony report 10"')
    reports = []
    deadline = emu.PhoneDeadline(phone.name, 90)
    while len(reports) < 2 and not deadline.expired():
        reports = REPORT.findall(phone.log(), off.end())
        time.sleep(1)
    phone.command('telephony report off', rb'telephony: report off 0\r?\n')
    if len(reports) < 2:
        raise Failed('gsm off: fewer than two layer 1 reports after the radio went off')
    print(f'gsm off: indications {reports[0].decode()} then {reports[1].decode()}', flush=True)
    if reports[0] != reports[1]:
        raise Failed('gsm off: layer 1 still indicates (the search goes on)')
    if re.search(STATUS, phone.log()[off.end():]):
        raise Failed('gsm off: another status came while GSM is off')


def restart(phone):
    start = menu(phone, 1)
    need(phone, rb'powerd: restart request\r?\n', start, 'restart: powerd was not asked')
    at = need(phone, rb"power: restart: SCU reset as the stock's \([^\r\n]*\)\r?\n", start,
              'restart: no "power: restart: SCU reset ..." line').end()
    booted(phone, at, 'restart')
    need(phone, rb'fw89_main: start ', at, 'restart: FW89 did not start again')
    need(phone, rb'ui: battery history restored [1-9][0-9]* samples', at,
         'restart: battery history was not restored')
    need(phone, rb'telephony: l1 start 0, radio off\r?\n', at,
         'restart: layer 1 started although GSM is off')
    need(phone, rb'telephony: gsm off - signal 0', at, 'restart: the status is not "gsm off"')
    print('restart: FW89 started again, GSM still off (the setting read at start)', flush=True)


def gsm_on(phone):
    start = len(phone.log())
    phone.key('end', SHORT_MS)
    need(phone, SHEET, start, 'gsm on: END did not open the menu', 20)
    phone.shot('menu-gsm-on')
    for _ in range(2):
        phone.key('down', SHORT_MS)
    phone.key('center', SHORT_MS)
    need(phone, rb'telephony: gsm on 0\r?\n', start, 'gsm on: the setting was not kept')
    need(phone, rb'telephony: radio on 0\r?\n', start, 'gsm on: layer 1 did not start')
    m = need(phone, STATUS, start, 'gsm on: the search did not resume', 120)
    print(f'gsm on: layer 1 started, then "{m.group(0).decode().strip()}"', flush=True)


def reset(phone):
    start = len(phone.log())
    emu_ok('mon', phone.name, 'system_reset')
    booted(phone, start, 'reset')
    m = need(phone, rb'telephony: l1 start 0(, radio off)?\r?\n', start, 'reset: no layer 1 start')
    if m.group(1):
        raise Failed('reset: GSM is off after the reset, it was turned on')
    print('reset: GSM on from the start', flush=True)


def switch_off(phone):
    start = menu(phone, 0)
    need(phone, rb'powerd: shutdown request\r?\n', start, 'off: powerd was not asked')
    need(phone, rb'power: off\r?\n', start, 'off: no "power: off"')
    print('off: switched off through powerd', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: power-menu-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--shots', default=str(ROOT / 'tmp/power-menu-shots'), help='screenshot folder')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'power_menu_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    name = a.name or f'power-menu-{a.board}'
    data = out / f'{name}-data'
    shutil.rmtree(data, ignore_errors=True)
    data.mkdir()
    (data / 'fw89var').mkdir()
    (data / 'fw89var' / 'fw89-test.cfg').write_text('trace=1\n')
    flash = out / f'flash-{name}.bin'
    run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board, '--debug',
         '--base', str(Path(base).resolve()), '--data-dir', data, '--out', flash])
    phone = Phone(name, a.board, Path(a.shots))
    failures = []
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'])
    try:
        booted(phone, 0, 'boot')
        start = len(phone.log())
        phone.key('end', SHORT_MS)
        need(phone, SHEET, start, 'menu: END on the idle screen did not open its menu', 20)
        phone.shot('menu')
        print('menu: END on the idle screen opens it', flush=True)
        phone.key('end', SHORT_MS)
        need(phone, IDLE, start, 'menu: END again did not close it', 20)
        gsm_off(phone)
        restart(phone)
        gsm_on(phone)
        reset(phone)
        switch_off(phone)
    except Failed as e:
        failures.append(str(e))
    finally:
        emu_ok('stop', name)
    crash = CRASH.search(phone.log())
    if crash:
        failures.append(f'{crash.group(0).decode()} on the console')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: power-menu')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
