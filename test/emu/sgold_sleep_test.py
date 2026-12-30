#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD phone's deep sleep in the emulator (doc/sleep.md "The SGOLD phones", doc/hw/sgold-sleep.md):
the image on disposable copies of three phones' stocks (FW89_FULLFLASH_<PHONE>), one of each order,
without a network, the SCCU, the CGU and the GPIOs traced.

  1. The linked routine takes the stocks' steps (tools/re/stock_sgold_sleep.py --elf).
  2. idle: no accessory, the light off. The log names the phone's routine at the first sleep; over WINDOW s
     at least ASLEEP_PCT % of the time asleep, none given up and none late, only the second routine writes
     CGU_CON1 = 01110001, the PMIC's watchdog served inside the stock's limit, the RTC and the system
     clock alike.
  3. key: a key lights the screen, and no sleep starts while the keypad is lit.
  4. charger: seen at once by a sleeping phone, no sleep while it is in.
  5. sound (the S66): no sleep while a WAV plays.
  6. cable: none with a data cable.
  7. bt (the S66, and the CX75 for the other wake-up time; bt-PHONE with --only for the rest): the phone
     sleeps with Bluetooth on once the played controller does (tools/emu/bluemoon_peer.py); its call wakes
     the phone at once, a command of the phone wakes it, and both sleep again.
  8. stuck (the S66): a sleep whose PLL never locks is reset there; the next start names the step and
     doesn't sleep any more.

  test/emu/sgold_sleep_test.py --board s66 [--only CASE,...] [--name N] [--no-build]

Serial lines (check.sh): "sleep <case> ..." for each, then PASS or FAIL.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import wave

import numpy as np

from sgold_audio import with_files
from sgold_charge import CHARGER
from sgold_shell import (command, Console, EMU, FAULT, ROOT, fullflash, monitor, require, run, trace_now, trace_rest,
                         wait)
sys.path[:0] = [str(ROOT), str(ROOT / 'tools/emu'), str(ROOT / 'tools/re')]
import emu  # noqa: E402
from bluemoon_peer import BlueMoon, event, phone_wire  # noqa: E402
from stock_accessory import device_of  # noqa: E402
from tools.sgold.full import package  # noqa: E402

IMAGE = ROOT / 'build/sgold/fw89-sgold'
# case: (phone, the pin of the straps' bit 5, the routine)
CASES = {'s66': ('s66', None, 'A'), 's65': ('s65', 0, 'B'), 'c75': ('c75', 0, 'C'), 'c75-rf': ('c75', 1, 'C2'),
         'sk65': ('sk65', None, 'A')}
BLUEMOON = {'s66': 'A', 's65': 'B', 'sp65': 'A', 'cx75': 'C', 'm75': 'C', 'sk65': 'A'}
CASES |= {f'bt-{p}': (p, None, order) for p, order in BLUEMOON.items()}
ONLY_ASKED = {'bt-s65', 'bt-sp65', 'bt-m75', 'bt-sk65'}
CALL = event(0x20, 1, 2, 3, 4, 5, 6, 1)  # asks the phone for nothing
WINDOW, ASLEEP_PCT = 60, 60
WADOG_MAX_S = 2.21
CLOCK_SLACK_S = 2
ITCM = 0x01000000
SECOND = 0x01110001
LINE = re.compile(rb'\[\s*([\d.]+)\] \[\w+\]\s+(READ|WRITE)\[\d\] (F46000(?:14|18|2C)|F45000A8|F4300118): ([0-9A-F]{8})')
KEYPAD = re.compile(rb'\[\s*([\d.]+)\] \[PMIC\] WRITE\[\d+\] 13: ([0-9A-F]{2})')  # its sink's PWM
SPEAKER = re.compile(rb'\[\s*([\d.]+)\] \[PMIC\] WRITE\[\d+\] 42: ([0-9A-F]{2})')  # MONO_CONTROL
INFO = re.compile(r'power-info: sleep order=(\S+) sleeps=(\d+) early=(\d+) frames=(\d+) longest=(\d+) slept=(\d+) ms of '
                  r'(\d+) failed=(\d+) late=(\d+) worst=(\d+) us stopped=([^\r\n]*)\r?\n')


class Watched:
    """A running phone, read by its console and its trace (--trace-io SCCU,CGU,GPIO,PMIC --trace-time)."""

    def __init__(self, name):
        self.name, self.con = name, Console(name)

    def ask(self, line, answer, timeout=30):
        return command(self.con, line, answer, timeout)

    def trace(self, since=0.0):
        """([(asked, asleep at, awake at, slept)], CGU_CON1's values, PM_WADOG's edges), and the last time."""
        sleeps, con1, edges, level, last = [], set(), [], None, 0.0
        with open(self.con.log.parent / 'trace.log', 'rb') as f:
            for m in filter(None, map(LINE.match, f)):
                last, write, reg, value = float(m[1]), m[2] == b'WRITE', m[3], int(m[4], 16)
                if last < since:
                    continue
                if reg == b'F4300118' and write:
                    if level is not None and value >> 9 & 1 != level:
                        edges.append(last)
                    level = value >> 9 & 1
                elif reg == b'F45000A8' and write:
                    con1.add(value)
                elif reg == b'F4600014' and write:
                    sleeps.append([value + 1, None, None, None])
                elif sleeps and reg == b'F460002C' and write:
                    for bit, i in (1, 1), (2, 2):
                        if value & bit and sleeps[-1][i] is None:
                            sleeps[-1][i] = last
                elif sleeps and reg == b'F4600018' and not write and sleeps[-1][2]:
                    sleeps[-1][3] = (value & 0x3FFF) + 1
        return [s for s in sleeps if s[1] and s[2]], con1, edges, last

    def now(self):
        return trace_now(self.con)

    def rest(self, seconds):
        trace_rest(self.con, seconds)

    def active(self, register, since):
        """Intervals between a nonzero PMIC write and the next write to that register."""
        with open(self.con.log.parent / 'trace.log', 'rb') as f:
            levels = [(float(m[1]), int(m[2], 16)) for m in filter(None, map(register.match, f))]
        return [(a, b) for (a, level), (b, _) in zip(levels, levels[1:]) if level and a >= since]

    def asleep(self, seconds):
        """(how much of the next SECONDS the phone sleeps in %, its sleeps)."""
        self.rest(5)
        since = self.now()
        self.rest(seconds)
        sleeps, _, _, last = self.trace(since)
        return 100 * sum(s[2] - s[1] for s in sleeps) / (last - since), sleeps

class Phone(Watched):
    def __init__(self, name, case, flash, work, *extra):
        super().__init__(name)
        phone, rf, self.order = CASES[case]
        board = work / f'{name}.toml'
        base, inputs = emu.DERIVED.get(f'siemens-{phone}', (f'siemens-{phone}', {}))
        # The emulator's SK65 has a data cable for good, with which no phone sleeps.
        base = device_of(phone, work) if phone == 'sk65' else emu.emulator_boards() / f'{base}.toml'
        base = os.path.relpath(base, work)
        inputs = {**inputs, **({} if rf is None else {'HW_DET_RF_TYPE': rf})}
        pins = ''.join(['\n[gpio.inputs]\n'] + [f'{k} = {v}\n' for k, v in inputs.items()]) if inputs else ''
        board.write_text(f'[board]\nextends = "{base}"\n{pins}')
        run(*EMU, 'start', name, '--device', str(board), '--flash', flash, '--rw', '--serial', '--sim', 'none',
            '--battery', '4000', *extra)

    def ready(self, start=0):
        wait(self.con, r'fw89_main: ui 0', start, 240)
        self.radio_off()
        self.ask('powerd set backlight 5', r'powerd: set 0')

    def radio_off(self):
        """The cases are the sleep's own: test/emu/sgold_rf_test.py has it between paging blocks."""
        self.ask('radio off', r'radio: off 0')

    def info(self):
        m = self.ask('power-info', INFO.pattern)
        return {'order': m[1], 'stopped': m[11],
                **{k: int(m[i]) for k, i in (('sleeps', 2), ('early', 3), ('failed', 8), ('late', 9), ('worst', 10))}}

    def clocks(self):
        m = self.ask('time', r'time: now=(\d+) rtc=(\d+) state')
        return int(m[1]), int(m[2])

    def stop(self):
        subprocess.run([*EMU, 'stop', self.name], cwd=ROOT, stdout=subprocess.DEVNULL)


def fixture(work, base):
    music = work / 'root/M'
    music.mkdir(parents=True)
    x = np.arange(16000 * 12) * (2 * np.pi * 1320 / 16000)
    with wave.open(str(music / 'W.wav'), 'wb') as out:
        out.setparams((1, 2, 16000, 0, 'NONE', ''))
        out.writeframes((12000 * np.sin(x)).astype('<i2').tobytes())
    return with_files(work, base, music.parent)


def idle(phone):
    con = phone.con
    wait(con, rf'sleep: first deep sleep, order {phone.order},', 0, 120)
    *_, since = phone.trace()
    before = phone.clocks()
    phone.rest(WINDOW)
    after = phone.clocks()
    sleeps, con1, edges, last = phone.trace(since)
    done = phone.info()
    share = 100 * sum(s[2] - s[1] for s in sleeps) / (last - since)
    gap = max(b - a for a, b in zip(edges, edges[1:]))
    drift = (after[0] - before[0]) - (after[1] - before[1])
    print(f'sleep {phone.name}: order {done["order"]}, {share:.1f} % asleep, {len(sleeps)} sleeps of '
          f'{min(s[0] for s in sleeps)} to {max(s[0] for s in sleeps)} frames, awake {done["worst"]} us at most, '
          f'watchdog {gap:.2f} s, clocks {drift} s apart', flush=True)
    require(done['order'] == phone.order and done['stopped'] == 'no', f'{done}')
    require(share >= ASLEEP_PCT, f'asleep for {share:.1f} %')
    require(not done['failed'] and not done['late'], f'{done}')
    require((SECOND in con1) == phone.order.endswith('2'), f'CGU_CON1 {[hex(v) for v in sorted(con1)]}')
    require(gap <= WADOG_MAX_S, f'the watchdog waited {gap:.3f} s')
    require(abs(drift) <= CLOCK_SLACK_S, f'the clocks are {drift} s apart')


def key(phone):
    start, asleep = len(phone.con.text()), phone.trace()[3]
    monitor(phone.name, 'sendkey f4 100')
    wait(phone.con, r'powerd: screen on', start, 10)
    wait(phone.con, r'powerd: screen off', start, 60)
    phone.rest(5)
    check_awake(phone, asleep, KEYPAD, 'the keypad lit', 4)


def check_awake(phone, since, register, activity, minimum):
    sleeps, spans = [s[1] for s in phone.trace(since)[0]], phone.active(register, since)
    during = [f'{t:.3f}' for t in sleeps if any(a < t < b for a, b in spans)]
    require(sum(b - a for a, b in spans) > minimum, f'{activity} for {spans}')
    require(not during, f'sleeps with {activity}: {during} in {spans}')
    require(any(t > spans[-1][1] for t in sleeps), f'no sleep after {activity}')


def charger(phone):
    """Plugged in while the phone sleeps: seen at once, and no sleep until it is out again."""
    start, at = len(phone.con.text()), phone.now()
    monitor(phone.name, f'qom-set {CHARGER} charger true')
    wait(phone.con, r'charger: charger, events', start, 20)
    seen = phone.now() - at
    phone.rest(2)
    since = phone.now()
    phone.rest(8)
    sleeps = phone.trace(since)[0]
    monitor(phone.name, f'qom-set {CHARGER} charger false')
    require(seen < 2, f'the charger seen after {seen:.1f} s')
    require(not sleeps, f'{len(sleeps)} sleeps with a charger in')
    wait(phone.con, r'charger: none, events', start, 20)
    out = phone.now()
    phone.rest(8)
    require(phone.trace(out)[0], 'no sleep after the charger')


def sound(phone):
    # Scanning the trace while the guest runs can take longer than the WAV. Use the
    # amplifier's on/off times to check the whole playback interval in guest time.
    since = phone.now()
    require(phone.ask('audio play /data/M/W.wav', r'audio: play (-?\d+)\r?\n')[1] == '0', 'the WAV does not play')
    phone.rest(23)
    check_awake(phone, since, SPEAKER, 'the speaker on', 11)


def run_case(name, case, flash, work):
    phone = Phone(name, case, flash, work, '--accessory', 'none', '--trace-io', 'SCCU,CGU,GPIO,PMIC', '--trace-time')
    try:
        phone.ready()
        idle(phone)
        key(phone)
        charger(phone)
        if case == 's66':
            sound(phone)
        require(not re.search(FAULT, phone.con.text()), 'fault')
    finally:
        phone.stop()
    return f'order {phone.order}, awake with the keypad lit, with a charger' + (' and with sound' if case == 's66' else '')


def cable(name, case, flash, work):
    phone = Phone(name, case, flash, work, '--trace-io', 'SCCU,GPIO', '--trace-time')
    try:
        phone.ready()
        wait(phone.con, r'powerd: screen off', 0, 60)
        phone.rest(30)
        done = phone.info()
        require(not done['sleeps'] and not done['early'], f'{done}')
    finally:
        phone.stop()
    return 'no sleep with a data cable'


def bluetooth(name, case, flash, work):
    trace = ROOT / 'build/run' / name / 'trace.log'
    with BlueMoon(work / 'usart1', trace) as chip:
        chip.wake_phone = phone_wire(name)
        phone = Phone(name, case, flash, work, '--accessory', 'none', '--trace-io', 'SCCU,CGU,GPIO,PMIC',
                      '--trace-time', '--bt-serial', chip.path)

        def both_asleep(times):
            end = time.monotonic() + 240
            while not (chip.asleep and chip.sleeps >= times):
                require(time.monotonic() < end, f'the controller slept {chip.sleeps} times, not {times}')
                time.sleep(.2)
            share, _ = phone.asleep(20)
            require(share >= ASLEEP_PCT, f'{share:.1f} % asleep with Bluetooth on')
            return share
        try:
            phone.ready()
            phone.ask('bt on', r'bt: state (?:ready|starting) error 0', 60)
            wait(phone.con, r'bluetooth: controller ready', 0, 60)
            wait(phone.con, r'powerd: screen off', 0, 60)
            share = both_asleep(1)
            at = phone.now()
            chip.send(CALL)
            end = time.monotonic() + 60
            while chip.held:
                require(time.monotonic() < end, 'the call did not wake the phone')
                time.sleep(.05)
            woke = phone.now() - at
            both_asleep(2)
            require(phone.ask('bt off', r'bt: state (?:off|stopping) error (-?\d+)', 60)[1] == '0', 'off')
            m = wait(phone.con, r'bt: controller slept=(\d+) called=(\d+) missed=(\d+) woken=(\d+) retries=(\d+) '
                                r'refusals=0\r?\n', 0, 30)
            require(m[2] == '1' and m[3] == '0' and int(m[4]), m[0])
            require(not chip.early, f'{len(chip.early)} packets for a sleeping controller')
            require(not re.search(FAULT, phone.con.text()), 'fault')
        finally:
            phone.stop()
    return f'{share:.1f} % asleep with Bluetooth on, the call answered within {woke:.2f} s'


def stuck_pc():
    """Where a stuck routine stands: the branch to itself, in the ITCM's copy."""
    text = subprocess.run(['arm-none-eabi-objdump', '-d', '--disassemble=sgold_sleep_routine', f'{IMAGE}.elf'],
                          check=True, capture_output=True, text=True).stdout
    at = [int(a, 16) for a in re.findall(r'^\s*([0-9a-f]+):\s+eafffffe', text, re.M)]
    first = int(re.search(r'^([0-9a-f]+) <sgold_sleep_routine>:', text, re.M)[1], 16)
    require(len(at) == 1, 'the routine has no single end')
    return f'{ITCM + at[0] - first:08x}'


def stuck(name, case, flash, work):
    """The emulator's RTC keeps its registers over a reset only, so the stuck phone is reset before its
    PMIC switches it off (test/emu/hang_test.py)."""
    pc = stuck_pc()
    for _ in range(4):
        phone = Phone(name, case, flash, work, '--accessory', 'none', '--trace-io', 'GPIO', '--trace-time')
        try:
            phone.ready()
            require(phone.ask('hang sleep', r'hang: sleep (-?\d+)\r?\n')[1] == '0', 'the image has no hang test')
            start, limit = len(phone.con.text()), emu.PhoneDeadline(name, 90)
            caught = False
            try:
                while not caught and not limit.expired():
                    emu.monitor(name, 'stop')
                    at = re.search(r'R15=([0-9a-f]{8})', emu.monitor(name, 'info registers') or '')
                    caught = bool(at) and at[1] == pc
                    if caught:
                        emu.monitor(name, 'system_reset')
                    emu.monitor(name, 'cont')
                    time.sleep(.2)  # the phone's clock runs only between two looks
            except (OSError, emu.EmuError):
                pass  # its PMIC was faster
            if not caught:
                continue
            m = wait(phone.con, r'logs: the phone went off in deep sleep[^\r\n]*\r?\n', start, 120)
            require('the PLL did not lock' in m[0], m[0])
            wait(phone.con, r'fw89_main: ui 0', start, 240)
            phone.radio_off()
            wait(phone.con, r'sleep: order A, no deep sleep until the next start: the last one did not end', start, 120)
            phone.rest(20)
            done = phone.info()
            require(not done['sleeps'] and done['stopped'] == 'last run hung', f'{done}')
            return 'the step in the next log, no sleep in that run'
        finally:
            phone.stop()
    raise ValueError('the phone did not stop in its sleep, or was off before the reset')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', default='sgold-sleep-test')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--only', help='comma-separated cases')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold')
    run(sys.executable, 'tools/re/stock_sgold_sleep.py', '--elf', f'{IMAGE}.elf')
    ways = {**{c: (bluetooth if c.startswith('bt-') else run_case, c) for c in CASES}, 'cable': (cable, 's66'), 'stuck': (stuck, 's66')}
    dumps = {w: fullflash(CASES[case][0]) for w, (_, case) in ways.items()
             if (w in args.only.split(',') if args.only else w not in ONLY_ASKED)}
    todo = [w for w, dump in dumps.items() if dump]
    if not todo:
        sys.exit(77)
    failures = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp, ThreadPoolExecutor() as pool:
        def one(way):
            how, case = ways[way]
            name, work = f'{args.name}-{way}', Path(tmp, way)
            work.mkdir()
            try:
                base = dumps[way].read_bytes()
                if way == 's66':
                    base = fixture(work, base)
                flash = work / 'flash.bin'
                package(CASES[case][0], base, Path(f'{IMAGE}.img').read_bytes(), flash)
                return f'sleep {way}: {how(name, case, flash, work)}'
            except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
                failures.append(way)
                return f'sleep {way}: FAILED {exc}'
        for line in pool.map(one, todo):
            print(line, flush=True)
    require(not failures, f'{len(failures)} of {len(todo)}: {" ".join(failures)}')
    print(f'PASS {len(todo)} cases')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
