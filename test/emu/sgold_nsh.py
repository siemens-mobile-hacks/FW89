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

from nuttx_nsh import Console, EMU, PROMPT, ROOT, WINDOW_S, check_nsh, wadog_intervals
from ramboot_test import boot

BUILD = ROOT / 'build/s66-ram-nsh'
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


def run(name, flash):
    con = Console(name)
    path = con.log.parent
    failures = []
    subprocess.run([*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash,
                    '--serial', '--rw', '--sim', 'none', '--trace-io', 'GPIO', '--trace-time',
                    '--wait-serial'], check=True)
    try:
        boot(name, BUILD / 'nuttx-nsh.bin', 115200, PROMPT, 180, failures)
        require(not failures, '; '.join(failures))
        log = con.text()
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
    intervals = wadog_intervals((path / 'trace.log').read_text(errors='replace'))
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
                f'CONFIG_RAM_SIZE={SIZE}', 'CONFIG_PMB887X_SGOLD_NSH=y'):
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
