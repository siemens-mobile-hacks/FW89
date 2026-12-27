#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
An appointment's reminder in a phone that is off (doc/ui/README.md, "Reminders"): the RTC is armed for it
at the switch-off, and a start by it only shows it. The halves are checked as alarm_start_test.py does.

  reminder_test.py --board el71|s75 [--base FULLFLASH] [--name NAME] [--no-build] [--shots DIR]

Cases, each a start of the emulator from the same flash copy, with an all-day event that the first enters
by keys, so that the reminder is at 9:00:
  off    the Phone menu's Switch off arms it
  close  shown without the telephony; Close: off again without a question, nothing armed
  snooze Snooze: off, armed for 5 minutes later
  on     shown over the idle screen of a phone that is on
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import alarm_start_test as alarm  # noqa: E402
import data_image  # noqa: E402
from alarm_start_test import (ARMED, DAY, EMU, FW89IMG, NL, TUESDAY_0650, Failed, command,  # noqa: E402
                              need, press, rings, rtc_at_off, set_time, start_by_alarm)
from power_test import ROOT, Phone, run  # noqa: E402
import emu  # noqa: E402

MARK_OFF = 0xFE000000  # hal/rtc.h: switched off as asked, which stands there only with no alarm armed


def add_event(phone):
    """An all-day event today; returns the time of its reminder in the RTC."""
    set_time(phone, TUESDAY_0650 - 3600 * 4)
    offset = alarm.utc_offset(phone)
    local = TUESDAY_0650 + offset
    nine = local - local % DAY + 9 * 3600 - offset
    set_time(phone, nine - 7200)
    start = len(phone.log())
    command(phone, 'app-open calendar', rb'app-open: OK' + NL)
    need(phone, rb'ui: shown calendar/calendar keys', start, 'the Calendar did not open')
    press(phone, 'center', rb'calendar/agenda')
    press(phone, 'soft_left', rb'calendar/event')
    press(phone, 'center', rb'calendar/editor')
    phone.key('6', 120)
    press(phone, 'soft_left', rb'calendar/event')
    start = len(phone.log())
    press(phone, 'soft_left', rb'calendar/agenda')
    m = need(phone, ARMED, start, 'the reminder was not armed')
    if int(m[1]) != nine or m[2] != b'0':
        raise Failed(f'armed {m[1]!r}: {m[2]!r}, not {nine}')
    press(phone, 'end', rb'home')
    print(f'off: reminder at {nine}', flush=True)
    return nine


def case_off(phone, at):
    alarm.case_off(phone, at)


def case_close(phone, at):
    start = start_by_alarm(phone, at)
    rings(phone, start)
    phone.shot('reminder-off')
    if re.search(rb'telephony: start', phone.log()[start:]):
        raise Failed('the telephony started in alarm mode')
    phone.key('soft_right', 120)
    need(phone, rb'power: off', start, 'close: not switched off', 30)
    got = rtc_at_off(phone)
    print(f'close: ALARM {got:#x} at POWEROFF', flush=True)
    if got != MARK_OFF:
        raise Failed('close: an alarm is left armed')
    if b'+alarmask' in phone.log()[start:]:
        raise Failed('close: the question was shown')


def case_snooze(phone, at):
    start = start_by_alarm(phone, at)
    rings(phone, start)
    m = re.search(r'now=(\d+)', command(phone, 'time', rb'time: now=[^\r\n]*' + NL))
    phone.key('soft_left', 120)
    need(phone, rb'power: off', start, 'snooze: not switched off', 30)
    got = rtc_at_off(phone)
    print(f'snooze: ALARM {got} at POWEROFF, snoozed after {m[1]}', flush=True)
    if not 0 <= got - 300 - int(m[1]) <= 30:
        raise Failed('snooze: not armed for 5 minutes later')


def case_on(phone, at):
    set_time(phone, at - 600)
    alarm.wait_armed(phone, at)
    set_time(phone, at - 5)
    start = len(phone.log())
    need(phone, rb'ui: shown home\+alarm keys', start, 'on: not shown', 40)
    phone.shot('reminder-on')
    press(phone, 'soft_right', rb'home')


CASES = [case_off, case_close, case_snooze, case_on]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name (default: reminder-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--shots', default=str(ROOT / 'tmp/reminder-shots'), help='screenshot folder')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'reminder_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    name = a.name or f'reminder-{a.board}'
    work = out / f'reminder-{name}'
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir()
    flash = work / 'flash.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json',
         '--base', Path(base).resolve(), '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    data_image.install_default_packages(a.board, flash, out / 'gen/flashmap.json')
    failures, at = [], None
    for case in CASES:
        what = case.__name__.removeprefix('case_')
        phone = Phone(name, a.board, Path(a.shots))
        phone.keys['6'] = '6'
        try:
            alarm.boot(phone, flash)
            if at is None:
                at = add_event(phone)
            case(phone, at)
        except (Failed, emu.EmuError) as e:
            failures.append(f'{what}: {e}')
            log = ROOT / 'tmp' / f'{name}-{what}.log'
            log.parent.mkdir(exist_ok=True)
            log.write_bytes(phone.log())
            print(f'{what}: {e}; console in {log}', flush=True)
            if what == 'off':
                break
        finally:
            subprocess.run(EMU + ['stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
        if what == 'off':
            shutil.copyfile(phone.dir / 'flash.bin', flash)  # with the event
    shutil.rmtree(work, ignore_errors=True)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: reminder')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
