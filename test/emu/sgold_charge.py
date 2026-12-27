#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""SGOLD charging in the emulator's charger (doc/hw/sgold-s66-charging.md). Runs the full
image on a disposable copy of the phone's stock (FW89_FULLFLASH_<PHONE>) with the PMIC and GPIO
traced, and drives the emulator's charger, battery voltage and board temperature:

  1. Start: IRQ_MASK_1 = 0x0A, IRQ_MASK_2 = 0x40, no CHARGE_CONTROL bit 3, GPIO 44 low; the board
     temperature read as the stock reads it (fact 9, about 2978 dK at 25 C), the ADC's offset
     measured (fact 18).
  2. Charger in at 3700 mV: "state=active path=pulsed", CHARGE_CONTROL = 0x00 once (code 5, fact
     4), GPIO 44 pulsing 21 ticks (S66; 22 on the others) high, the duty 55, 60, ... (fact 14),
     the line low until the first low phase is over (fact 15).
  3. 50 C: "state=inhibited reason=temperature", ma=0, GPIO 44 low; back at 25 C it charges again.
  4. 4235 mV (L above 4200): the duty falls 5 a check to full, GPIO 44 low.
  5. 4300 mV (L above 4250): the guard's fault after 11 checks (FW89 runs it in every state, D98;
     after full the readings come every 30 s), "reason=overvoltage".
  6. Charger out: "state=none".

The voltages are the phone's readings: every phone's own calibration gives the emulator's one ADC
other millivolts, so two readings give the emulator's voltage for each.
"""
import argparse
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from sgold_shell import Console, EMU, FAULT, ROOT, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
import emu  # noqa: E402
from r65_stock import R65_CHARGE, R65_CHARGE_ENABLED  # noqa: E402

PMIC = re.compile(r'\[\s*([\d.]+)\] \[PMIC\] (WRITE|READ)\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')
UC = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\]\s+WRITE\[\d\]\s+\S+\s+\S+\s+\(GPIO_PIN44_\w*\):'
                r'.*DATA\((HIGH|LOW)\)', re.M)
CHARGE = r'powerd: charge state=([a-z]+) reason=([a-z-]+) mv=(-?\d+) ma=(\d+) temp=(\S+) ' \
         r'path=([a-z-]+) code=(\d) duty=(-?\d+)'
TICK_S = 60 / 13 / 1000
PHONES = R65_CHARGE_ENABLED
CHARGER = '/machine/peripheral/PMIC'
BATTERY = '/machine/peripheral/BATTERY'
TEMP = '/machine/peripheral/VCXO_TEMP'


def trace(path):
    emu.phone_sleep(path.name, 1)
    p = path / 'trace.log'
    return p.read_text(errors='replace') if p.exists() else ''


def pmic_writes(text, reg):
    return [int(v, 16) for _, rw, r, v in PMIC.findall(text) if rw == 'WRITE' and int(r, 16) == reg]


def uc_edges(text):
    out = []
    for t, level in UC.findall(text):
        if not out or out[-1][1] != level:
            out.append((float(t), level))
    return out


def checks(con, start, n, timeout):
    """The next n charge lines after start."""
    deadline = emu.PhoneDeadline(con.name, timeout)
    while True:
        log = con.text()[start:]
        require(not re.search(FAULT, log), f'guest fault: {log[-320:]}')
        lines = re.findall(CHARGE + r" high", log)
        if len(lines) >= n:
            return lines
        require(not deadline.expired(), f'{len(lines)} charge lines, expected {n}: {log[-400:]}')
        time.sleep(.2)


def until(con, start, what, timeout, pred):
    deadline = emu.PhoneDeadline(con.name, timeout)
    while True:
        log = con.text()[start:]
        require(not re.search(FAULT, log), f'guest fault: {log[-320:]}')
        for line in re.findall(CHARGE + r" high", log):
            if pred(line):
                return line
        require(not deadline.expired(), f'waiting for {what}: {log[-400:]}')
        time.sleep(.2)


def exercise(name, flash, phone):
    con = Console(name)
    path = con.log.parent
    s66_form = R65_CHARGE[phone]['regulator'] == 's66'
    on_ticks = 21 if s66_form else 22

    run(*EMU, 'start', name, '--device', 'siemens-' + phone, '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--trace-io', 'PMIC,GPIO', '--trace-time')
    try:
        m = wait(con, r'powerd: charging on, charger none, temperature (-?\d+) \(', timeout=150)
        dk = int(m.group(1))
        require(2940 <= dk <= 3010, f'board temperature {dk} dK at 25 C')
        text = trace(path)
        require(pmic_writes(text, 0x03) == [0x0A] and pmic_writes(text, 0x04) == [0x40],
                f'masks {pmic_writes(text, 0x03)} {pmic_writes(text, 0x04)}')
        require(all(not v & 0x08 for v in pmic_writes(text, 0x10)), 'CHARGE_CONTROL bit 3 set')
        require([lv for _, lv in uc_edges(text)][-1:] in ([], ['LOW']), 'GPIO 44 high at start')
        print(f'start: masks 0A/40, temperature {dk} dK', flush=True)

        # The offset of the emulator's ADC is 0; the host tests have the others.
        wait(con, r'power: adc offset 0 codes \(\d+, inverted \d+\), 0 taken off', timeout=20)

        # Plugged in.
        mark = len(text)
        start = len(con.text())
        monitor(name, f'qom-set {CHARGER} charger true')
        wait(con, r'charger: charger, events', start, timeout=20)
        lines = checks(con, start, 4, 40)
        active = [x for x in lines if x[0] == 'active']
        require(active and all(x[5] == 'pulsed' and x[6] == '5' for x in active),
                f'plugged: {lines}')
        duties = [int(x[7]) for x in active]
        require(duties[:3] == [55, 60, 65][:len(duties[:3])], f'duties {duties}')
        text = trace(path)
        require(pmic_writes(text[mark:], 0x10) == [0x00],
                f'CHARGE_CONTROL writes {pmic_writes(text[mark:], 0x10)}, expected 00 once')
        edges = uc_edges(text[mark:])
        highs = [b[0] - a[0] for a, b in zip(edges, edges[1:]) if a[1] == 'HIGH']
        lows = [round((b[0] - a[0]) / TICK_S) for a, b in zip(edges, edges[1:]) if a[1] == 'LOW']
        # Duty 55 (fact 15): the stocks' own numbers from charge_compare.py --show.
        require((18 if s66_form else 19) in lows, f'low phases {lows[:12]}')
        write = [float(t) for t, rw, r, _ in PMIC.findall(text[mark:]) if rw == 'WRITE' and r == '10'][0]
        rise = next(t for t, lv in edges if lv == 'HIGH')
        require(rise - write > 15 * TICK_S, f'PM_CHARGE_UC high {rise - write:.4f} s after the current')
        require(len(highs) >= 3, f'{len(highs)} pulses')
        hi = sorted(highs)[len(highs) // 2] / TICK_S
        require(abs(hi - on_ticks) < 0.4, f'pulse {hi:.2f} ticks, expected {on_ticks}')
        print(f'charging: pulsed, CHARGE_CONTROL 00, pulse {hi:.2f} ticks, duties {duties}',
              flush=True)

        # Too hot, then back.
        start = len(con.text())
        monitor(name, f'qom-set {TEMP} temperature 50')
        hot = until(con, start, 'the temperature pause', 30,
                    lambda x: x[0] == 'inhibited' and x[1] == 'temperature')
        require(hot[3] == '0', f'hot: {hot}')
        emu.phone_sleep(name, 2)
        require([lv for _, lv in uc_edges(trace(path))][-1:] == ['LOW'], 'hot: GPIO 44 high')
        start = len(con.text())
        monitor(name, f'qom-set {TEMP} temperature 25')
        until(con, start, 'charging again', 40, lambda x: x[0] == 'active')
        print('temperature: paused at 50 C, charging again at 25 C', flush=True)

        # The phone's millivolts for the emulator's: 3800 (its default) and 4100.
        base = int(active[-1][2])
        start = len(con.text())
        monitor(name, f'qom-set {BATTERY} voltage 4100')
        emu.phone_sleep(name, 6)
        there = int(until(con, start, 'a reading at 4100', 30, lambda x: int(x[2]) > base + 100)[2])

        def battery(mv):
            monitor(name, f'qom-set {BATTERY} voltage {3800 + (mv - base) * 300 // (there - base)}')

        # Full: L above 4200 lowers the duty 5 a check.
        start = len(con.text())
        battery(4235)
        full = until(con, start, 'full', 150, lambda x: x[0] == 'full')
        require(full[3] == '0', f'full: {full}')
        emu.phone_sleep(name, 2)
        require([lv for _, lv in uc_edges(trace(path))][-1:] == ['LOW'], 'full: GPIO 44 high')
        print(f'full: {full[0]} reason={full[1]} mv={full[2]}', flush=True)

        # The guard: L above 4250 for 11 checks.
        start = len(con.text())
        battery(4300)
        t0 = time.monotonic()
        fault = until(con, start, 'the overvoltage fault', 150,
                      lambda x: x[0] == 'fault' and x[1] == 'overvoltage')
        require(fault[3] == '0', f'fault: {fault}')
        print(f'guard: fault after {time.monotonic() - t0:.0f} s', flush=True)

        start = len(con.text())
        monitor(name, f'qom-set {CHARGER} charger false')
        until(con, start, 'charger out', 20, lambda x: x[0] == 'none')
        require(not re.search(FAULT, con.text()), 'fault')
        print(f'PASS {phone.upper()} charging: start, pulsed, temperature pause, full, guard, unplug')
    finally:
        run(*EMU, 'stop', name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--phone', choices=PHONES, default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    if not os.environ.get('FW89_FULLFLASH_' + args.phone.upper()):
        print(f'skipped: FW89_FULLFLASH_{args.phone.upper()} not set')
        sys.exit(77)
    base = Path(os.environ['FW89_FULLFLASH_' + args.phone.upper()]).read_bytes()
    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package(args.phone, base, image, flash)
        exercise(args.name, flash, args.phone)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc}')
