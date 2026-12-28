#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S66 NuttX RAM diagnostic, using the BSP loader on a disposable emulator flash."""

import argparse
import filecmp
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageDraw

from key_log import QEMU_KEYS

from nuttx_nsh import Console, EMU, PROMPT, ROOT, WINDOW_S, check_nsh, wadog_intervals
from ramboot_test import boot
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

PULSE = os.environ.get('FW89_S66_PULSE') == '1'
BUILD = ROOT / 'build' / ('s66-ram-pulse' if PULSE else 's66-ram-nsh')
RAM = 0xA8000000
SIZE = 8 << 20
GUARD = 256


def require(condition, message):
    if not condition:
        raise ValueError(message)


def command(con, line):
    start = len(con.text())
    require(con.command(line), f'no prompt after {line!r}')
    return con.text()[start:]


def check_memory(con):
    free = command(con, 'free')
    m = re.search(r'^\s*(\d+)\s+\d+\s+(\d+)\s+\d+\s+(\d+)\s+\d+\s+\d+\s+Umem', free, re.M)
    require(m, f'no heap statistics: {free!r}')
    total, avail, largest = map(int, m.groups())
    require((7 << 20) < largest <= avail <= total < SIZE, f'unexpected heap: {free!r}')
    print(f'heap: total {total} free {avail} largest {largest}', flush=True)
    ps = command(con, 'ps')
    for name in ('Idle_Task', 'nsh_main'):
        row = next((s.split() for s in ps.splitlines() if s.rstrip().endswith(name)), None)
        require(row and len(row) > 4 and row[0].isdigit(), f'missing {name}: {ps!r}')
        stack = command(con, f'cat /proc/{row[0]}/stack')
        values = dict(re.findall(r'Stack(Base|Size|Used):\s*(\w+)', stack))
        require(len(values) == 3, f'incomplete stack: {stack!r}')
        base, size, used = (int(values[key], 0) for key in ('Base', 'Size', 'Used'))
        require(RAM <= base < base + size <= RAM + SIZE and 0 < used <= size - GUARD,
                f'{name} stack outside SDRAM or guard touched: {stack!r}')
        print(f'stack: {name} used {used}/{size} at {base:#x}', flush=True)


def check_display(con, name, path):
    m = re.search(r's66: LR38826 1 pattern 1 in (\d+) us light 1', con.text())
    require(m and int(m[1]) > 0, 'display or light diagnostic failed')
    shot = path / 'pattern.png'
    subprocess.run([*EMU, 'shot', name, shot], check=True)
    # Reviewed golden, generated here so it needs no binary fixture.
    expected = Image.new('RGB', (132, 176), 'white')
    bars = ['#ff0000', '#00ff00', '#0000ff', '#ffff00', '#ff00ff', '#00ffff']
    draw = ImageDraw.Draw(expected)
    for i, color in enumerate(bars):
        draw.rectangle((max(1, i * 22), 1, min(130, i * 22 + 21), 174), fill=color)
    draw.rectangle((1, 1, 15, 15), fill='black')
    with Image.open(shot) as frame:
        require(frame.size == expected.size and frame.convert('RGB').tobytes() == expected.tobytes(),
                f'LR38826 pixel mismatch, see {shot}')
    print(f'pattern: LR38826 132x176 edge and color check passed in {m[1]} us', flush=True)


def check_keys(con, name):
    table = (BUILD / 'gen/board.c').read_text()
    keys = re.findall(r'\{FW89_KEY_(\w+),', table) + ['END_CALL']
    require(len(set(keys)) == len(keys) == 24, 'unexpected S66 matrix')
    start = len(con.text())
    for key in keys:
        subprocess.run([*EMU, 'key', name, QEMU_KEYS[key] + ':1100'], check=True)
        deadline = emu.PhoneDeadline(con.name, 12)
        while f'sgold: {key} release' not in con.text()[start:]:
            require(not deadline.expired(), f'missing {key} release')
            time.sleep(0.1)
    events = re.findall(r'sgold: (\w+) (press|long|repeat|release)', con.text()[start:])
    expected = [(key, action) for key in keys for action in ('press', 'long', 'release')]
    require([event for event in events if event[1] != 'repeat'] == expected,
            f'wrong key events: {events}')
    repeats = {key for key, action in events if action == 'repeat'}
    require(repeats == set(keys) - {'END_CALL'}, f'wrong repeat keys: {repeats}')
    print('keys: 24 S66 keys, press, long, release and repeat policy passed', flush=True)


def without_start_image(trace):
    """The trace after the PMIC's start image (doc/hw/sgold-board-facts.md fact 42), which has to come
    first, after the chip's identity and turn-off reason are read: 07, the radio's supplies with VRF3 as
    the phone has it (doc/hw/gsm-l1-sgold.md "Supplies"), and 40-5C."""
    lines = [line for line in trace.splitlines() if '[PMIC]' in line]
    if len(lines) > 1 and 'READ[1] 00: ' in lines[0] and 'READ[1] 05: ' in lines[1]:
        lines = lines[2:]
    require(len(lines) > 1 and 'READ[1] 07: 09' in lines[0] and 'WRITE[1] 07: 09' in lines[1],
            f'no PMIC start image: {lines[:2]}')
    radio = re.findall(r'WRITE\[1\] (\w\w: \w\w)', '\n'.join(lines[2:4]))
    require(radio in (['0B: 11', '08: 00'], ['0B: 01', '08: 20']), f'radio supplies in the PMIC start image: {radio}')
    at = 4
    while at < len(lines) and re.search(r'WRITE\[1\] [45]\w: ', lines[at]):
        at += 1
    require(at == 33, f'{at - 4} audio registers in the PMIC start image')
    return '\n'.join(lines[at:])


def check_light(trace):
    ids = re.findall(r'\[PMIC\] +READ\[1\] 00: (\w+)', trace)
    pulse = without_start_image(trace)
    writes = re.findall(r'\[PMIC\] WRITE\[1\] (\w+): (\w+)', pulse)
    require(ids and all(v == 'FC' for v in ids), f'unexpected PMIC identification: {ids}')
    dark = [('0C', '06'), ('12', '00'), ('13', '00'), ('14', '00')]
    if PULSE:
        require(writes == dark + [('14', '20'), ('07', '0D'), ('12', '40'), ('13', '40'),
                                  ('12', '00'), ('13', '00'), ('07', '09')],
                f'unexpected pulse writes: {writes}')
        levels = re.findall(r'\[PMIC\] +READ\[1\] 07: (\w+)', pulse)
        require(levels == ['09', '09', '09', '0D', '0D', '09'], f'unexpected supply levels: {levels}')
        times = re.findall(r'\[\s*([0-9.]+)\] \[PMIC\] WRITE\[1\] 07:', pulse)
        require(len(times) == 2 and 2.98 < float(times[1]) - float(times[0]) < 3.1,
                f'invalid boost duration: {times}')
        return
    check_s66_ram_light(trace)


def check_s66_ram_light(trace, wake=False, master=0x20, level=0x40, start_image=True):
    """start_image False: the trace is without it already."""
    if start_image:
        trace = without_start_image(trace)
    writes = re.findall(r'\[PMIC\] WRITE\[1\] (\w+): (\w+)', trace)
    on = [('0C', '06'), ('12', '00'), ('13', '00'), ('14', '00'),
          ('14', f'{master:02X}'), ('07', '0D'), ('12', f'{level:02X}'), ('13', f'{level:02X}')]
    off = [('12', '00'), ('13', '00'), ('07', '09')]
    cycles, tail = divmod(len(writes), len(on + off))
    require(cycles >= 1 and tail == (len(on) if wake else 0), 'missing idle transition')
    require(writes == (on + off) * cycles + (on if wake else []), f'wrong PMIC writes {writes}')
    levels = re.findall(r'\[PMIC\] +READ\[1\] 07: (\w+)', trace)
    # Each write of the supply reads it first: USB has a bit of its own there.
    require(levels == ['09', '09', '09', '0D', '0D', '09'] * cycles +
            (['09', '09', '09', '0D'] if wake else []),
            f'wrong supply readbacks {levels}')


def run(name, flash):
    con = Console(name)
    path = con.log.parent
    failures = []
    subprocess.run([*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash,
                    '--serial', '--rw', '--sim', 'none', '--trace-io', 'GPIO,PMIC', '--trace-time',
                    '--wait-serial'], check=True)
    try:
        boot(name, BUILD / 'nuttx-nsh.bin', 115200, PROMPT, 180, failures)
        require(not failures, '; '.join(failures))
        log = con.text()
        if PULSE:
            require('light: pulse active=1 restored=1' in log, 'pulse or cleanup failed')
        else:
            require('light: on 07=0d 12=40 13=40 14=20' in log, 'missing verified light enable')
        for expected in ('imgcheck: a ok,', 'imgcheck: b ok,',
                         'board=s66 hwid=333 cpu=26 os=nuttx ram-boot (diagnostic, no flash writer)',
                         'chip 1a00 rev 05, flash cs0 0089:880d 32M cs2 none cs3 none',
                         'bootcore BC65 0200', 'FIQ selftest OK'):
            require(expected in log, f'missing {expected!r}')
        # Let the one-off tick diagnostic arrive before matching multi-line NSH replies.
        subprocess.run([*EMU, 'wait', name, '--serial', r'100 ticks in \d+ GPTU0 interrupts',
                        '--timeout', '30'],
                       check=True)
        log = con.text()
        hz = re.search(r'tick: GPTU0 (\d+) Hz against the STM', log)
        irqs = re.search(r'tick: 100 ticks in (\d+) GPTU0 interrupts', log)
        require(hz and abs(int(hz[1]) - 26000000) <= 520000, 'unexpected GPTU0 frequency')
        require(irqs and abs(int(irqs[1]) - 100) <= 3, 'expected about 100 IRQs per 100 ticks')
        print(f'tick: {hz[1]} Hz, {irqs[1]} interrupts for 100 ticks')
        mounts = [line.strip() for line in command(con, 'mount').splitlines() if ' type ' in line]
        require(mounts == ['/proc type procfs'], f'unexpected mounted filesystem: {mounts}')
        check_memory(con)
        check_display(con, name, path)
        check_keys(con, name)
        start, _ = con.uptime()
        require(start is not None, 'missing start uptime')
        # Use the existing scheduler checks, with no wall-clock comparison under parallel load.
        check_nsh(con, argparse.Namespace(uptime=0, ostest=True, ostest_timeout=900, idle=0),
                  failures)
        require(not failures, '; '.join(failures))
        for check in ('signal handler', 'POSIX timer', 'barrier', 'scheduler lock'):
            require(f'user_main: {check} test' in con.text(), f'ostest did not run {check}')
        finish, _ = con.uptime()
        require(finish is not None, 'missing end uptime')
        require(finish - start >= 60, 'less than 60 s scheduled uptime')
        check_memory(con)
    finally:
        subprocess.run([*EMU, 'stop', name], check=True)
    require(filecmp.cmp(flash, path / 'flash.bin', shallow=False), 'NOR changed')
    log = con.text()
    require(log.count('board=s66 hwid=') == 1 and not re.search(
        r'PANIC|Assertion failed|Data abort|Prefetch abort|WARN scu', log), 'reset or fault')
    trace = (path / 'trace.log').read_text(errors='replace')
    check_light(trace)
    intervals = wadog_intervals(trace)
    require(intervals and sum(intervals) >= finish - start - 2 and
            min(intervals) >= WINDOW_S[0] and max(intervals) <= WINDOW_S[1],
            f'invalid PM_WADOG timing: {intervals[:5]}')
    print(f'PASS s66: NSH, ostest, {finish - start:.2f} guest s, '
          f'PM_WADOG max {max(intervals):.3f} s, NOR unchanged')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        subprocess.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', args.board,
                        '--config', 'nsh', '--ram'], check=True)
    config = (BUILD / 'nuttx-nsh/nuttx/.config').read_text().splitlines()
    for key in ('CONFIG_STACK_COLORATION=y', f'CONFIG_STACKCHECK_MARGIN={GUARD}',
                f'CONFIG_RAM_SIZE={SIZE}', 'CONFIG_PMB887X_SGOLD_DIAG=y'):
        require(key in config, f'missing {key}')
    symbols = subprocess.check_output(['arm-none-eabi-nm', '--defined-only',
                                       BUILD / 'nuttx-nsh.elf'], text=True)
    require(' up_stack_overflow' in symbols, 'no stack overflow handler')
    require(' hal_cfi_' not in symbols, 'NOR driver linked into the diagnostic')
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='sgold-nsh-') as directory:
        flash = Path(directory) / 'flash.bin'
        shutil.copyfile(os.environ['FW89_FULLFLASH_S66'], flash)
        run(args.name, flash)


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as e:
        sys.exit(f'FAIL s66: {e}')
