#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S75 memory-card boot: FW89 started from a running stock must switch VBOOST off before it
touches the W2182's power pins (doc/hw/w2182.md fact 50).

The flash is a stock S75 v47 with the card-boot patch applied (FW89-hw vkp/NOTES.md); the card
holds the RAM-boot payload as fw89.img. The stock lights the backlight at the idle screen (boost
on), then the patch hands over to FW89. Over the PMIC and GPIO trace:

- the stock enabled the boost before the hand-over (otherwise the order isn't exercised);
- no write to DIF_RESET (GPIO 89), MM_EN (112) or CIF_PD (113) while the boost is on;
- every such write after the first boost-on comes after a LIGHT_CONTROL read with EXTBOOST_EN
  clear, made after the last LIGHT_CONTROL write;
- FW89 started (its banner and `fw89_main: ui`) and never enabled the boost (no W2182 here);
- the patch itself switched the boost off while the stock still ran: LIGHT_CONTROL written with
  EXTBOOST_EN clear at least 20 ms (VBOOST's drain, as FW89 waits) before the patch's first clock
  change (a CGU write from the patch's code), and never enabled again. The jump to FW89 comes
  after that clock change, so the boost is off at the jump too.

Usage: sdboot_test.py --flash PATCHED_V47 [--payload BIN] [--name NAME]
(--flash defaults to $FW89_FULLFLASH_S75_SDBOOT; the payload to build/s75-ram-debug/fw89-s75.bin,
built by `ramboot_test.py --board s75 --payload fw89`.)
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]

PMIC = re.compile(r'^\[\s*([0-9.]+)\]\s+\[PMIC\] +(WRITE|READ)\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')
GPIO_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\] WRITE\[4\] [0-9A-F]+: ([0-9A-F]+) '
                        r'\(GPIO_PIN(\d+)_')
IO_PC = re.compile(r'^\[\s*([0-9.]+)\]\s+\[(\w+)\] +(WRITE|READ)\[\d\] .*\(PC: ([0-9A-F]+),')
LIGHT_CONTROL, LED2 = 0x14, 0x04
POWER_PINS = {89: 'DIF_RESET', 112: 'MM_EN', 113: 'CIF_PD'}
# Where the card-boot patch runs (FW89-hw vkp/NOTES.md): its code in flash, WORK at the top of
# SDRAM, stage3 in SRAM. FW89 later runs code in SRAM too, but only after stage3's clock writes.
PATCH_PCS = ((0xA1500000, 0xA1600000), (0xA8FF0000, 0xA9000000), (0x00080000, 0x00098000))
DRAIN_S = 0.020
BANNER = re.compile(r'FW89 [0-9a-f]{8}(-dirty)? board=s75 ')
TIMEOUT_S = 240


def in_ranges(pc, ranges):
    return any(lo <= pc < hi for lo, hi in ranges)


def check_patch_order(control_writes, first_clock):
    """The patch's own boost-off: the last LIGHT_CONTROL write before its first clock change."""
    if first_clock is None:
        return ['no CGU write from the patch\'s code: the hand-over isn\'t traced'], []
    before = [(t, v) for t, v in control_writes if float(t) < float(first_clock)]
    if not before or before[-1][1] & LED2:
        return [f'the boost is on at the patch\'s first clock change ({first_clock} s)'], []
    off_t = before[-1][0]
    problems = []
    gap = float(first_clock) - float(off_t)
    if gap < DRAIN_S:
        problems.append(f'boost off at {off_t} s, only {gap * 1000:.1f} ms before the patch\'s '
                        f'first clock change ({first_clock} s)')
    for t, v in control_writes:
        if float(t) > float(off_t) and v & LED2:
            problems.append(f'boost enabled again at {t} s after the patch switched it off')
    note = (f'patch: boost off at {off_t} s, first clock change at {first_clock} s '
            f'({gap * 1000:.1f} ms later)')
    return problems, [note]


def check(lines):
    """Returns (problems, notes) for a PMIC+GPIO+CGU trace."""
    problems, notes = [], []
    boost, ever_on, confirmed, first_after = False, None, True, None
    control_writes, first_clock = [], None
    for line in lines:
        m = IO_PC.match(line)
        if (m and first_clock is None and m.group(2) == 'CGU' and m.group(3) == 'WRITE'
                and in_ranges(int(m.group(4), 16), PATCH_PCS)):
            first_clock = m.group(1)
        m = PMIC.match(line)
        if m and int(m.group(3), 16) == LIGHT_CONTROL:
            t, value = m.group(1), int(m.group(4), 16)
            if m.group(2) == 'WRITE':
                control_writes.append((t, value))
                boost = bool(value & LED2)
                if boost and first_after is not None:
                    problems.append(f'boost enabled at {t} s after the hand-over (no W2182 here)')
                confirmed = False
                if boost and ever_on is None:
                    ever_on = t
            elif not value & LED2:
                confirmed = True
            continue
        m = GPIO_WRITE.match(line)
        if m and int(m.group(3)) in POWER_PINS:
            t, pin = m.group(1), int(m.group(3))
            if ever_on is not None and first_after is None:
                first_after = t
            if boost:
                problems.append(f'{POWER_PINS[pin]} (GPIO {pin}) written at {t} s with the boost on')
            elif ever_on is not None:
                if not confirmed:
                    problems.append(f'{POWER_PINS[pin]} (GPIO {pin}) written at {t} s without a '
                                    f'LIGHT_CONTROL read-back showing the boost off')
    if ever_on is None:
        problems.append('the stock never enabled the boost: the order is not exercised')
    else:
        notes.append(f'stock boost on at {ever_on} s; first W2182 power-pin write after it at '
                     f'{first_after} s')
        if first_after is None:
            problems.append('FW89 never touched the W2182 power pins after the hand-over')
        found, more = check_patch_order(control_writes, first_clock)
        problems += found
        notes += more
    return problems, notes


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--flash', default=os.environ.get('FW89_FULLFLASH_S75_SDBOOT'))
    p.add_argument('--payload', default=str(ROOT / 'build/s75-ram-debug/fw89-s75.bin'))
    p.add_argument('--name', default='sdboot-s75')
    a = p.parse_args()
    if not a.flash:
        raise SystemExit('--flash (or $FW89_FULLFLASH_S75_SDBOOT): the patched S75 v47 fullflash')
    rundir = ROOT / 'build/run' / a.name
    card = ROOT / 'build/run' / f'{a.name}-card'
    if card.exists():
        shutil.rmtree(card)
    card.mkdir(parents=True)
    shutil.copyfile(a.payload, card / 'fw89.img')
    subprocess.run(EMU + ['start', a.name, '--device', 'siemens-s75', '--flash', a.flash,
                          '--serial', '--sdcard', str(card), '--trace-io', 'PMIC,GPIO,CGU',
                          '--trace-time'], cwd=ROOT, check=True)
    serial = rundir / 'serial.log'
    try:
        end = time.monotonic() + TIMEOUT_S
        text = ''
        while time.monotonic() < end:
            text = serial.read_text(errors='replace') if serial.exists() else ''
            if 'fw89_main: ui' in text:
                break
            time.sleep(2)
    finally:
        subprocess.run(EMU + ['stop', a.name], cwd=ROOT)
    problems = []
    if not BANNER.search(text):
        problems.append('no FW89 banner: the card boot didn\'t hand over')
    if 'fw89_main: ui' not in text:
        problems.append(f'no "fw89_main: ui" line within {TIMEOUT_S} s')
    trace = (rundir / 'trace.log').read_text(errors='replace').splitlines()
    found, notes = check(trace)
    problems += found
    for n in notes:
        print(n)
    for prob in problems:
        print('FAIL:', prob)
    print('PASS' if not problems else 'FAIL')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
