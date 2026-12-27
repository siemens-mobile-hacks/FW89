#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD phone's starts in the emulator (doc/powerd.md "Start, boot screen, charge-only and alarm
mode"; doc/hw/sgold-s66-power.md "The start"). The debug image on a disposable copy of the phone's
stock (FW89_FULLFLASH_<PHONE>), with the emulator's own charger, battery and RTC:

  info       fw89 power-info, power audit and powerd status answer; faked values are taken
  charge     a switch-off with the charger in: a restart into charge-only mode, no DSP and no SIM
  switch-on  END held there: the rest of the start, the idle screen
  charger    a start by the charger alone: charge-only mode again; the charger out: switched off
  alarm      a start by the RTC's alarm: it rings, without the SIM; "No" switches off
  low        a start on an empty battery without a charger: off again before the UI
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from sgold_charge import BATTERY, CHARGER, PHONES
from sgold_flash import DEVICES
from sgold_shell import Console, EMU, FAULT, ROOT, default_apps, monitor, phone_menu_key, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package, stock_map  # noqa: E402
import stock_volumes  # noqa: E402  (on the path through full)
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
from boardgen import SGOLD_MAPS  # noqa: E402
from r65_stock import R65_BATTERY  # noqa: E402

OFF = re.compile(r'\[PMIC\] WRITE\[1\] 0E: 14')
UI = r'fw89_main: ui 0'
CHARGING = r'ui: shown \S*\+charging'
REST = r'fw89_main: (dsp|audiod|mediad)|sim: '
TUESDAY_0650 = 1796712600  # 2026-12-08 06:50 UTC
DAY = 86400
SECTOR = 0x20000


class Run:
    def __init__(self, name, flash, phone, shots, full):
        self.con, self.name, self.phone, self.shots = Console(name), name, phone, shots
        self.args = ['start', name, '--device', DEVICES.get(phone, 'siemens-' + phone), '--flash', flash, '--rw', '--serial',
                     '--sim', 'none', '--trace-io', 'PMIC', '--trace-time',
                     *(['--battery', '4000'] if full else [])]

    def text(self, start=0):
        return self.con.text()[start:]

    def command(self, line, answer, timeout=30):
        start = len(self.text())
        for last in (False, False, True):
            run(*EMU, 'serial', self.name, '--send', f'\\rfw89 {line}\\r')
            # The accessory detection after a start or a charger's change takes the console's pins.
            deadline = emu.PhoneDeadline(self.name, 5)
            while not (heard := f'fw89 {line}' in self.text(start)) and not deadline.expired():
                time.sleep(.05)
            if heard or last:
                return wait(self.con, answer, start, timeout).group(0)

    def key(self, key, shown=None, ms=100):
        start = len(self.text())
        monitor(self.name, f'sendkey {key} {ms}')
        wait(self.con, r'sgold: \w+ release', start)
        if shown:
            wait(self.con, rf'ui: shown {shown} keys \d+', start)
        emu.phone_sleep(self.name, .3)

    def shot(self, what):
        if self.shots:
            self.shots.mkdir(parents=True, exist_ok=True)
            run(*EMU, 'shot', self.name, self.shots / f'{self.phone}-{what}.png')

    def off(self, how):
        """The PMIC's trace decides: the power goes before the console's last lines are out."""
        deadline = time.monotonic() + 240
        trace = self.con.log.parent / 'trace.log'
        while not OFF.search(trace.read_text(errors='replace')):
            require(time.monotonic() < deadline, f'{how}: no POWER = 14 in the PMIC trace')
            time.sleep(.3)

    def mode(self, start, want):
        m = wait(self.con, r'powerd: start mode=(\w+) reason=(\w+) [^\r\n]*', start, timeout=150)
        require(m.groups() == want, f'{m.group(0)}, expected {want}')
        return m.group(0)

    def traced(self):
        self.command('test-cfg trace=1 noanim=1 lang=en', 'test-cfg: OK')


def check_info(r):
    text = [r.command('power-info', r'power-info: rtc [^\r\n]*[\r\n]')]
    info = r.text()[r.text().rindex('power-info: pmic'):]
    for want in (r'pmic id=0x\w\w type=0 known=1 turnoff=0x\w\w [a-z-]\S* irq=0xff,0xff now=0x\w\w',
                 r'battery mv=3\d\d\d nominal=0 normal=0x\w+ inverted=0x000 calibrated=1',
                 r'calibration found=1 version=0 gain=\d+ offset=-?\d+',
                 r'temperature dk=29\d\d c=2\d\.\d code=\d+ [^\r\n]*status=ok',
                 r'charger=absent state=none start=(key|none)', 'rtc state='):
        m = re.search('power-info: ' + want, info)
        require(m, f'power-info: no {want}: {info[:900]}')
        text.append(m.group(0))
    print('info: ' + text[1], flush=True)
    start = len(r.text())
    r.command('power audit', r'(?:power-audit: battery mv=[\s\S]*?){5}[\r\n]')
    audit = r.text(start)
    require(len(re.findall(r'power-audit: reg 0x\w\w \w+=0x\w\w', audit)) >= 25 and ' FAIL' not in audit,
            f'power audit: {audit[:900]}')
    require(re.search(r'power-audit: pin \d+ PM_CHARGE_UC config=0x\w+ level=0', audit),
            'power audit: no PM_CHARGE_UC')
    print(f'info: audit of {len(re.findall("power-audit: reg", audit))} registers', flush=True)

    def status(what):
        return r.command('powerd status', rf'powerd: status [^\r\n]*{what}[^\r\n]*[\r\n]').strip()

    status(r'mode=normal start=(key|none) [^\r\n]*charger=none')
    r.command('powerd fake-mv 3801', 'powerd: fake-mv 0')
    emu.phone_sleep(r.name, 2)
    status('raw=3801 ')
    r.command('powerd fake-charger charger', 'powerd: fake-charger 0')
    start = len(r.text())
    r.command('powerd fake-temp 3200', 'powerd: fake-temp 0')
    m = wait(r.con, r'powerd: charge state=wait reason=temperature[^\r\n]*[\r\n]', start, timeout=40)
    require(' temp=3200 ' in m.group(0), m.group(0))
    print('info: ' + status('charger=charger'), flush=True)
    for what in ('charger', 'mv', 'temp'):
        r.command(f'powerd fake-{what} off', f'powerd: fake-{what} 0')
    emu.phone_sleep(r.name, 2)
    status('charger=none')


def check_charge(r):
    r.traced()
    monitor(r.name, f'qom-set {CHARGER} charger true')
    wait(r.con, r'powerd: charge state=active', timeout=30)
    r.key(phone_menu_key(r.phone), r'home\+sheet')
    start = len(r.text())
    monitor(r.name, 'sendkey kp_enter 100')
    wait(r.con, r'powerd: supply in, restart into charge-only mode', start, timeout=60)
    wait(r.con, r'powerd: restart worked, reset status \w+, for charge-only mode', start, timeout=90)
    line = r.mode(start, ('charge', 'charger'))
    wait(r.con, r'fw89_main: powerd 1', start, timeout=30)
    wait(r.con, UI, start, timeout=60)
    r.traced()
    wait(r.con, CHARGING, start, timeout=30)
    emu.phone_sleep(r.name, 8)
    r.shot('charging')
    require(not re.search(REST, r.text(start)[r.text(start).index('fw89_main: powerd 1'):]),
            'charge: more started than charge-only mode needs')
    wait(r.con, r'powerd: charge state=active', start, timeout=20)
    print('charge: ' + line, flush=True)

    start = len(r.text())
    r.key('f4', ms=1800)
    for pattern in (r'powerd: switch on', r'fw89_main: dsp 0', r'fw89_main: audiod 0', r'fw89_main: mediad 0',
                    r'ui: shown home keys'):
        wait(r.con, pattern, start, timeout=60)
    print('switch-on: DSP, audiod, mediad, the idle screen', flush=True)


def check_charger(r):
    start = len(r.text())
    monitor(r.name, 'system_reset')
    line = r.mode(start, ('charge', 'charger'))
    wait(r.con, UI, start, timeout=60)
    emu.phone_sleep(r.name, 4)
    start = len(r.text())
    monitor(r.name, f'qom-set {CHARGER} charger false')
    r.off('charger')
    print(f'charger: {line}, then off without it', flush=True)


def check_alarm(r):
    r.traced()
    r.command(f'time set {TUESDAY_0650}', f'time: set {TUESDAY_0650} 0')
    r.command('app-open alarm', r'ui: shown alarm/alarm keys')
    r.key('kp_enter', 'alarm/edit')
    r.key('down', 'alarm/edit')
    r.key('kp_enter', 'alarm/repeat')
    for _ in range(7):
        r.key('kp_enter', 'alarm/repeat')
        r.key('down', 'alarm/repeat')
    r.key('f2', 'alarm/edit')
    start = len(r.text())
    r.key('f1', r'alarm/alarm\S*')
    alarm = int(wait(r.con, r"ui: the RTC's alarm (\d+): 0", start).group(1))
    require(TUESDAY_0650 < alarm < TUESDAY_0650 + DAY, f'armed {alarm}')
    if r.phone == 'sk65':
        r.key('f4', 'switcher')
    r.key('f4', 'home')
    # With the UI paused nothing answers the alarm; the RTC keeps it through the reset, which leaves
    # what a phone started by it finds.
    r.command('ui-pause', 'ui-pause: OK')
    r.command(f'time set {alarm - 1}', f'time: set {alarm - 1} 0')
    emu.phone_sleep(r.name, 3)
    start = len(r.text())
    monitor(r.name, 'system_reset')
    line = r.mode(start, ('alarm', 'alarm'))
    wait(r.con, UI, start, timeout=60)
    r.traced()
    wait(r.con, r'ui: shown \S*\+alarm keys', start, timeout=30)
    wait(r.con, r'fw89_main: audiod 0', start, timeout=30)
    emu.phone_sleep(r.name, 4)
    r.shot('alarm')
    require(not re.search(r'fw89_main: mediad|sim: ', r.text(start)[r.text(start).index('start mode='):]),
            'alarm: more started than the alarm needs')
    r.key('f2', r'\S*\+alarmask')
    monitor(r.name, 'sendkey f2 100')
    r.off('alarm')
    print(f'alarm: {line}, off after "No"', flush=True)


def check_low(r):
    first = int(re.search(r'powerd: S66 battery mv=(\d+)\s', r.text()).group(1))
    monitor(r.name, f'qom-set {BATTERY} voltage {3100 * 3800 // first}')
    start = len(r.text())
    monitor(r.name, 'system_reset')
    median = wait(r.con, r'powerd: low at start, median=(\d+)', start, timeout=150).group(0)
    r.off('low')
    require(not re.search(UI, r.text(start)), 'low: the UI started')
    print(f'low: {median}, off', flush=True)


def s66_map(phone):
    """The S66's flash map: the default apps, the alarm's among them, have their place there."""
    return R65_BATTERY[phone]['eelite'] == R65_BATTERY['s66']['eelite']


def alarm_on_data(flash, phone):
    """The alarm app's package in a fresh FFS: on the other flash map apps are installed from /data."""
    from files_bench import sieffsimg
    runs = SGOLD_MAPS[stock_volumes.map_name(phone, stock_map(flash.read_bytes()))]['FFS']
    offsets = [at for start, end in runs for at in range(start, end, SECTOR)]
    data = bytearray(flash.read_bytes())
    for at in offsets:
        data[at:at + SECTOR] = b'\xff' * SECTOR
    flash.write_bytes(data)
    tree, blocks, out = (flash.with_name(n) for n in ('tree', 'blocks', 'volume.bin'))
    tree.mkdir()
    shutil.copy(ROOT / 'build/sgold-132x176-debug/packages/alarm.elf', tree)
    blocks.write_text(''.join(f'{at:x}\n' for at in offsets))
    env = {k: v for k, v in os.environ.items() if not k.startswith('SIEFFSIMG_')}
    env.update(SIEFFSIMG_MAP=str(blocks), SIEFFSIMG_SGOLD_OUT=str(out))
    subprocess.run([sieffsimg(), flash, '0', str(SECTOR), str(len(offsets)), 'SGOLD', 'FFS', '1024',
                    'format', 'tree', tree], check=True, env=env, stdout=subprocess.DEVNULL)
    os.replace(out, flash)


def install_alarm(r):
    r.command('test-cfg trace=1', 'test-cfg: OK')
    r.command('app-open terminal', r'ui: shown \S+ keys')
    r.command('terminal type install /data/alarm.elf', r'store: alarm installed \(0\)', 60)


def exercise(name, flash, phone, shots):
    for checks in ((check_info, check_charge, check_charger), (check_alarm,), (check_low,)):
        # At the default 3.8 V some phones' calibration is at the low battery's warning.
        r = Run(name, flash, phone, shots, check_alarm in checks)
        run(*EMU, *r.args)
        try:
            wait(r.con, UI, timeout=150)
            wait(r.con, r'input: END released', timeout=120)
            emu.phone_sleep(name, 4)
            for check in checks:
                if check == check_alarm and not s66_map(phone):
                    install_alarm(r)
                check(r)
            require(not re.search(FAULT, r.text()), 'guest fault')
        finally:
            run(*EMU, 'stop', name)
    print(f'PASS {phone.upper()} start modes', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--phone', choices=PHONES, default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--shots', type=Path, help='folder for the charging and alarm screens')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    if not os.environ.get('FW89_FULLFLASH_' + args.phone.upper()):
        print(f'skipped: FW89_FULLFLASH_{args.phone.upper()} not set')
        sys.exit(77)
    base = Path(os.environ['FW89_FULLFLASH_' + args.phone.upper()]).read_bytes()
    image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package(args.phone, base, image, flash)
        if s66_map(args.phone):
            default_apps(flash)
        else:
            alarm_on_data(flash, args.phone)
        exercise(args.name, flash, args.phone, args.shots)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc}')
