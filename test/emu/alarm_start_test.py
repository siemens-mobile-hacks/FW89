#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
An alarm in a phone that is off (doc/hw/alarm-stock.md, doc/powerd.md): the RTC's alarm is armed when
FW89 switches off, and a start by it only rings.

The emulator ends at a switch-off and doesn't start the phone from the RTC
(doc/emu-gaps/2026-12-06-pmic-d1094xx.md), so the two halves are checked separately:
 - the switch-off by the Phone menu, "No", a snooze, an unanswered alarm and an empty battery: the
   RTC's ALARM register before the PMIC's POWEROFF in the trace;
 - the start: the RTC's alarm fires while the UI is paused and doesn't answer it. The RTC keeps that
   through a reset, which leaves what a phone started by the alarm finds.

  alarm_start_test.py --board el71|s75|s68|c81 [--base FULLFLASH] [--name NAME] [--no-build]
                      [--shots DIR]

Cases, each a start of the emulator from the same flash copy, with a daily alarm that the first sets by
keys:
  off    the Phone menu's Switch off arms the alarm
  no     rings without the telephony; Stop, "No": off again, armed for the next day
  yes    Stop, "Yes": the rest of the start, the idle screen
  end    END stops it and switches on without the question
  snooze any key: off, armed for 9 minutes later
  alone  nobody answers: off after a minute, armed for the next day
  empty  a battery that is empty, but above the normal start's minimum: off again without a sound,
         nothing armed
  summer a region's summer time begins while the phone is on, and while it is off: the clock and the
         alarm follow
  stock  FW89's first start on a flash with the stock's volumes: its alarm and time zone are taken over
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime, timedelta, timezone
from pathlib import Path
from zoneinfo import ZoneInfo

sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
from power_test import EMU, PMIC_POWER, POWEROFF, ROOT, Phone, emu_ok, emu_running, run  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(ROOT / 'lib/zones'))
import emu  # noqa: E402
import zones  # noqa: E402

FW89IMG = str(ROOT / 'tools/fw89img/fw89img')
RTC_ALARM = 0xF470002C
MARKS = 0xFE000000  # from here on ALARM holds a mark, not a time (doc/hw/rtc.md)
BATTERY = '/machine/peripheral/BATTERY'
DAY = 86400
BERLIN = 4  # lib/zones
STOCK_FILE = '/cache/system/alarmclock.pd'
TUESDAY_0650 = 1796712600  # 2026-12-08 06:50 UTC
NL = rb'\r?\n'
STARTED = rb'fw89_main: ui -?\d+' + NL
ARMED = rb"ui: the RTC's alarm (-?\d+): (-?\d+)" + NL


class Failed(Exception):
    pass


def need(phone, pattern, start, what, timeout=60):
    m = phone.wait(pattern, start, timeout)
    if not m:
        raise Failed(f'{what} (no {pattern!r})')
    return m


def press(phone, role, shown, hold=120):
    """A key, then the screen it leads to."""
    start = len(phone.log())
    if not phone.key(role, hold):
        raise Failed(f'key {role} not sent')
    need(phone, rb'ui: shown %s keys \d+' % shown + NL, start, f'{role}: not on {shown!r}', 20)


def command(phone, text, answer):
    out = phone.command(text, answer)
    if out is None:
        raise Failed(f'no answer to "fw89 {text}"')
    return out


def set_time(phone, seconds):
    command(phone, f'time set {seconds}', rb'time: set %d 0' % seconds + NL)


def boot(phone, flash):
    run(EMU + ['start', phone.name, '--device', f'siemens-{phone.board}', '--flash', flash, '--rw',
               '--serial', '--sim', 'none', '--trace-io', 'PMIC,RTC', '--trace-time'])
    need(phone, STARTED, 0, 'FW89 did not start', 120)
    phone.release_end(0)
    command(phone, 'test-cfg trace=1 noanim=1 lang=en', rb'test-cfg: OK' + NL)


def wait_armed(phone, alarm):
    """Until the last alarm the UI armed is ALARM."""
    deadline, last = emu.PhoneDeadline(phone.name, 20), None
    while not deadline.expired():
        for last in re.finditer(ARMED, phone.log()):
            pass
        if last and int(last[1]) == alarm:
            return
        time.sleep(0.1)
    raise Failed(f'{alarm} not armed, but {last and last[1]}')


def start_by_alarm(phone, alarm):
    """The RTC's alarm fires with the UI paused, so nothing answers it; reset then, the phone finds it
    fired, as after a start by it."""
    set_time(phone, alarm - 600)
    wait_armed(phone, alarm)
    command(phone, 'ui-pause', rb'ui-pause: OK' + NL)
    set_time(phone, alarm - 1)
    # The emulated RTC raises the alarm when the counter leaves its second.
    emu.phone_sleep(phone.name, 3)
    start = len(phone.log())
    emu.monitor(phone.name, 'system_reset')
    m = need(phone, rb'powerd: start mode=(\w+) reason=(\w+)[^\r\n]*' + NL, start, 'no start', 120)
    print(f'start: {m[0].decode().strip()}', flush=True)
    if m[2] != b'alarm':
        raise Failed('not a start by the alarm')
    return start


def rtc_at_off(phone):
    """The ALARM register's last value before the PMIC's POWEROFF."""
    if emu_running(phone.name, 60):
        raise Failed('the emulator still runs after the switch-off')
    alarm = None
    for _, ch, op, reg, val in phone.trace()[-1]:
        if ch == 'RTC' and op == 'WRITE' and reg == RTC_ALARM:
            alarm = val
        if ch == 'PMIC' and op == 'WRITE' and reg == PMIC_POWER and val & POWEROFF:
            return alarm
    raise Failed('no POWEROFF in the trace')


def rings(phone, start):
    if b'mode=alarm ' not in phone.log()[start:]:
        raise Failed('not in alarm mode')
    need(phone, STARTED, start, 'no UI')
    command(phone, 'test-cfg trace=1 noanim=1 lang=en', rb'test-cfg: OK' + NL)
    need(phone, rb'ui: shown \S*\+alarm keys', start, 'the alarm is not shown', 30)
    need(phone, rb'audio: external amplifier op \d+ 1 ', start, 'the alarm is not heard', 30)


def off(phone, start, want, what):
    need(phone, rb'power: off', start, f'{what}: not switched off', 30)
    got = rtc_at_off(phone)
    print(f'{what}: ALARM {got} at POWEROFF, expected {want}', flush=True)
    if got != want:
        raise Failed(f'{what}: ALARM {got} at POWEROFF, expected {want}')


def set_alarm(phone):
    """A daily alarm by keys, at the 7:00 a new one has; returns its time in the RTC."""
    set_time(phone, TUESDAY_0650)
    start = len(phone.log())
    command(phone, 'app-open alarm', rb'app-open: OK' + NL)
    need(phone, rb'ui: shown alarm/alarm keys', start, 'the Alarm app did not open')
    press(phone, 'center', rb'alarm/edit')
    press(phone, 'down', rb'alarm/edit')
    press(phone, 'center', rb'alarm/repeat')
    for _ in range(7):  # Monday to Sunday
        press(phone, 'center', rb'alarm/repeat')
        press(phone, 'down', rb'alarm/repeat')
    press(phone, 'soft_right', rb'alarm/edit')
    start = len(phone.log())
    press(phone, 'soft_left', rb'alarm/alarm\S*')
    m = need(phone, ARMED, start, 'the alarm was not armed')
    if m[2] != b'0' or not TUESDAY_0650 < int(m[1]) < TUESDAY_0650 + DAY:
        raise Failed(f'armed {m[1]!r}: {m[2]!r}')
    if phone.board == 'e71':  # no switcher key: END opens the switcher, and leaves it for the idle screen
        press(phone, 'end', rb'switcher\S*')
    press(phone, 'end', rb'home')
    print(f'off: alarm at {int(m[1])}', flush=True)
    return int(m[1])


def case_off(phone, alarm):
    start = len(phone.log())
    press(phone, 'end', rb'home\+sheet')
    phone.key('center', 120)
    off(phone, start, alarm, 'off')


def case_no(phone, alarm):
    start = start_by_alarm(phone, alarm)
    rings(phone, start)
    line = command(phone, 'powerd status', rb'powerd: status [^\r\n]*' + NL)
    if 'mode=alarm' not in line:
        raise Failed(f'not in alarm mode: {line}')
    phone.shot('alarm-rings')
    press(phone, 'soft_right', rb'\S*\+alarmask')
    phone.shot('alarm-ask')
    if re.search(rb'telephony: start', phone.log()[start:]):
        raise Failed('the telephony started in alarm mode')
    phone.key('soft_right', 120)
    off(phone, start, alarm + DAY, 'no')


def switched_on(phone, start, what):
    need(phone, rb'powerd: switch on' + NL, start, f'{what}: not switched on')
    need(phone, STARTED, start, f'{what}: the start did not go on', 120)
    need(phone, rb'ui: shown home keys', start, f'{what}: no idle screen', 60)
    line = command(phone, 'powerd status', rb'powerd: status [^\r\n]*' + NL)
    print(f'{what}: {line.strip().splitlines()[-1]}', flush=True)
    if 'mode=normal' not in line:
        raise Failed(f'{what}: not in normal mode')


def case_yes(phone, alarm):
    start = start_by_alarm(phone, alarm)
    rings(phone, start)
    press(phone, 'soft_right', rb'\S*\+alarmask')
    phone.key('soft_left', 120)
    switched_on(phone, start, 'yes')


def case_end(phone, alarm):
    start = start_by_alarm(phone, alarm)
    rings(phone, start)
    phone.release_end(start)
    phone.key('end', 120)
    switched_on(phone, start, 'end')
    if b'+alarmask' in phone.log()[start:]:
        raise Failed('end: the question was shown')


def case_snooze(phone, alarm):
    start = start_by_alarm(phone, alarm)
    rings(phone, start)
    m = re.search(r'now=(\d+)', command(phone, 'time', rb'time: now=[^\r\n]*' + NL))
    phone.key('down', 120)
    need(phone, rb'power: off', start, 'snooze: not switched off', 30)
    got = rtc_at_off(phone)
    print(f'snooze: ALARM {got} at POWEROFF, snoozed after {m[1]}', flush=True)
    if not 0 <= got - 540 - int(m[1]) <= 30:
        raise Failed('snooze: not armed for 9 minutes later')


def case_alone(phone, alarm):
    start = start_by_alarm(phone, alarm)
    rings(phone, start)
    need(phone, rb'powerd: alarm over' + NL, start, 'alone: rings for more than a minute', 75)
    off(phone, start, alarm + DAY, 'alone')


def case_empty(phone, alarm):
    # powerd's estimate comes from the PMIC's readings, which follow the emulated battery.
    empty = int(need(phone, rb'powerd: empty voltage idle=(\d+)', 0, 'no empty voltage')[1])
    emu.monitor(phone.name, f'qom-set {BATTERY} voltage {empty - 60}')
    start = start_by_alarm(phone, alarm)
    need(phone, rb'power: off', start, 'empty: not switched off', 120)
    if emu_running(phone.name, 60):
        raise Failed('empty: the emulator still runs after the switch-off')
    log = phone.log()[start:]
    if re.search(rb'ui: ring \d', log):
        raise Failed('empty: it rang')
    armed = [v for _, ch, op, reg, v in phone.trace()[-1]
             if ch == 'RTC' and op == 'WRITE' and reg == RTC_ALARM]
    print(f'empty: off, ALARM writes {armed}', flush=True)
    if armed and armed[-1] < MARKS:
        raise Failed('empty: an alarm is left armed')


def zone(phone, minutes):
    line = command(phone, 'sys', rb'sys: OK' + NL)
    if f'timezone_min={minutes} ' not in line:
        raise Failed(f'the UTC offset is not {minutes}: {line}')


def choose_berlin(phone):
    """Settings > Date and time > Time zone, whatever zone the base fullflash had."""
    line = command(phone, 'sys', rb'sys: OK' + NL)
    region = int(re.search(r'time_region=(\d+)', line)[1])
    now = int(re.search(r'timezone_min=(-?\d+)', line)[1])
    names = [line.split()[1] for line in zones.REGIONS.split('\n') if line]
    # The list is sorted by the standard offsets; the focus is on the region, or on the first with the
    # present offset.
    order = sorted(range(1, len(names) + 1), key=lambda r: zones.region(names[r - 1])[0])
    at = datetime.fromtimestamp(TUESDAY_0650, timezone.utc)
    offset = {r: at.astimezone(ZoneInfo(names[r - 1])).utcoffset() for r in order}
    focus = next(n for n, r in enumerate(order)
                 if (r == region if region else offset[r] == timedelta(minutes=now)))
    start = len(phone.log())
    command(phone, 'app-open settings', rb'app-open: OK' + NL)
    need(phone, rb'ui: shown settings/settings keys', start, 'Settings did not open')
    for _ in range(4):  # From Bluetooth, wrap past Reset, SIM and network, Language.
        press(phone, 'up', rb'settings/settings')
    press(phone, 'center', rb'settings/date-time')
    for _ in range(4):
        press(phone, 'down', rb'settings/date-time')
    press(phone, 'center', rb'settings/time-zone')
    steps = order.index(BERLIN) - focus
    for _ in range(abs(steps)):
        press(phone, 'down' if steps > 0 else 'up', rb'settings/time-zone')
    press(phone, 'center', rb'settings/date-time\S*')
    line = command(phone, 'sys', rb'sys: OK' + NL)
    if f'time_region={BERLIN}' not in line:
        raise Failed(f'the region is not Berlin: {line}')
    press(phone, 'end', rb'home')


def utc_offset(phone):
    line = command(phone, 'sys', rb'sys: OK' + NL)
    return int(re.search(r'timezone_min=(-?\d+)', line)[1]) * 60


def case_summer(phone, alarm):
    spring = 1806195600  # 2027-03-28 01:00 UTC
    set_time(phone, TUESDAY_0650)
    # The alarm's local time, on that day in Berlin's summer time.
    alarm = spring - spring % DAY + (alarm + utc_offset(phone)) % DAY - 7200
    choose_berlin(phone)
    set_time(phone, spring - 8 * 3600)
    zone(phone, 60)
    wait_armed(phone, alarm)
    set_time(phone, spring - 20)
    wait_armed(phone, alarm)
    start = len(phone.log())
    need(phone, rb'clock: zone 120 by its region' + NL, start, 'summer time did not begin', 60)
    zone(phone, 120)
    set_time(phone, spring - 3600)
    need(phone, rb'clock: zone 60 by its region' + NL, start, 'winter time did not come back', 90)
    # Over the change without the UI, then a start.
    command(phone, 'ui-pause', rb'ui-pause: OK' + NL)
    set_time(phone, spring + 600)
    start = len(phone.log())
    emu.monitor(phone.name, 'system_reset')
    need(phone, STARTED, start, 'no start', 120)
    phone.release_end(start)
    command(phone, 'test-cfg trace=1 noanim=1 lang=en', rb'test-cfg: OK' + NL)
    zone(phone, 120)
    start = len(phone.log())
    press(phone, 'end', rb'home\+sheet')
    phone.key('center', 120)
    off(phone, start, alarm, 'summer')


def shell(phone, text):
    start = len(phone.log())
    run(EMU + ['serial', phone.name, '--send', text + r'\r'])
    command(phone, 'time', rb'time: now=[^\r\n]*' + NL)
    if re.search(rb'nsh: ', phone.log()[start:]):
        raise Failed(f'{text}: {phone.log()[start:]!r}')


def case_stock(phone, _):
    # The stock's file (doc/hw/alarm-stock.md, fact 8), and nothing of FW89's.
    lines = ['000025:T:alarm_time=27000', '000021:T:days_in_use=1111111', '000019:T:snooze_time=300',
             '000015:T:auto_snooze=1', '000016:T:alarm_active=1']
    for i, line in enumerate(lines):
        shell(phone, f'echo {line} {">>" if i else ">"} {STOCK_FILE}')
    set_time(phone, TUESDAY_0650)
    command(phone, 'ui-pause', rb'ui-pause: OK' + NL)
    shell(phone, 'rm /data/fw89var/settings/system')
    if b"ui: the stock's alarm taken over" in phone.log():  # the base's own
        shell(phone, 'rm /data/fw89var/apps/alarm.list')
    start = len(phone.log())
    emu.monitor(phone.name, 'system_reset')
    m = need(phone, rb"clock: the stock's time zone (\d+), ([\w ]+), taken over: 0" + NL, start, 'no time zone', 120)
    print(f'stock: {m[0].decode().strip()}', flush=True)
    need(phone, rb"ui: the stock's alarm taken over: 0" + NL, start, 'no alarm', 120)
    need(phone, STARTED, start, 'no start', 120)
    offset = utc_offset(phone)
    local = TUESDAY_0650 + offset
    at = local - local % DAY + 27000 - offset
    wait_armed(phone, at if at > TUESDAY_0650 + 60 else at + DAY)


CASES = [case_off, case_no, case_yes, case_end, case_snooze, case_alone, case_empty,
         case_summer, case_stock]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name (default: alarm-start-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--shots', default=str(ROOT / 'tmp/alarm-start-shots'), help='screenshot folder')
    p.add_argument('--case', action='append', help='only these (off is needed for the alarm)')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'alarm_start_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    name = a.name or f'alarm-start-{a.board}'
    work = out / f'alarm-start-{name}'
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir()
    flash = work / 'flash.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json',
         '--base', Path(base).resolve(), '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    data_image.install_default_packages(a.board, flash, out / 'gen/flashmap.json')
    # The same with the stock's volumes, which build-flash erases.
    kept = work / 'stock.bin'
    fmap = json.loads((out / 'gen/flashmap.json').read_text())['flash']
    at = next(r for r in fmap['region'] if r['name'] == 'fw')['start'] - fmap['base']
    image = (out / f'fw89-{a.board}.img').read_bytes()
    whole = bytearray(Path(base).read_bytes())
    whole[at:at + len(image)] = image
    kept.write_bytes(whole)
    data_image.install_default_packages(a.board, kept, out / 'gen/flashmap.json')
    failures, alarm = [], None
    for case in CASES:
        what = case.__name__.removeprefix('case_')
        if a.case and what not in a.case and (what != 'off' or a.case == ['stock']):
            continue
        phone = Phone(name, a.board, Path(a.shots))
        try:
            boot(phone, kept if case is case_stock else flash)
            if alarm is None and case is not case_stock:
                alarm = set_alarm(phone)
            case(phone, alarm)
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
            shutil.copyfile(phone.dir / 'flash.bin', flash)  # with the alarm
    shutil.rmtree(work, ignore_errors=True)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: alarm-start')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
