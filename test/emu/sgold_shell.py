#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Read-only SGOLD shell, entry through a private flash overlay and the cable loader."""
import argparse
import filecmp
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageDraw

from nuttx_nsh import Console, EMU, ROOT, WINDOW_S, wadog_intervals
from ramboot_test import boot
from sgold_nsh import require

sys.path.insert(0, str(ROOT / 'tools/emu'))
from emu import monitor  # noqa: E402

# Reviewed S66 RGB captures, excluding the variable memory and version labels.
GOLDENS = {
    'idle': '3f262f6acc0c7c18fb1cbe3a0ed9352c75761e30e201709c54865b67d73ec9bf',
    'menu': 'ebf8646616ea31b88a490d3ec4047678d6e3f09edeb6dc0fbaca5452e5c1c54a',
    'bottom': '95ad9973895e9a548a97a71d40dba71bfdae821ba6fb1c56b4af4ce5ae850d5f',
}
FAULT = r'PANIC|Assertion failed|Data abort|Prefetch abort|WARN scu|shell failed|stopped:'
MEM = r'shell: keys (\d+) free (\d+) largest (\d+) stack (\d+)/(\d+)'


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def compare(name, path, screen):
    out = path / f'{screen}.png'
    run(*EMU, 'shot', name, out)
    with Image.open(out) as source:
        require(source.size == (132, 176), f'unexpected display dimensions: {source.size}')
        image = source.convert('RGB')
    draw = ImageDraw.Draw(image)
    draw.rectangle((82, 0, 131, 14), fill='black')
    if screen == 'idle':
        draw.rectangle((0, 50, 131, 68), fill='black')
    if screen == 'menu':
        draw.rectangle((36, 53, 129, 66), fill='black')
    digest = hashlib.sha256(image.tobytes()).hexdigest()
    require(digest == GOLDENS[screen], f'unexpected {screen} pixels: {digest}, see {out}')


def wait(con, pattern, offset=0):
    deadline = time.monotonic() + 20
    while True:
        log = con.text()[offset:]
        require(not re.search(FAULT, log), f'guest fault: {log[-320:]}')
        match = re.search(pattern, log)
        if match:
            return match
        require(time.monotonic() < deadline, f'waiting for {pattern}: {log[-320:]}')
        time.sleep(0.025)


def exercise(name, flash, payload, cycles):
    con = Console(name)
    path = con.log.parent
    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--trace-io', 'GPIO,PMIC', '--trace-time',
        *(['--wait-serial'] if payload else []))
    try:
        if payload:
            failures = []
            boot(name, payload, 921600, 'ui: shown home|' + FAULT, 180, failures)
            require(not failures, '; '.join(failures))
        wait(con, MEM)
        log = con.text()
        cpu = 26 if payload else 104
        require(f'board=s66 hwid=333 cpu={cpu} os=nuttx' in log, 'unexpected board or clock')
        require('chip 1a00 rev 05, flash cs0 0089:880d 32M' in log, 'unexpected flash')
        require('FIQ selftest OK' in log and 'diagnostic, no flash writer' in log, 'wrong build')
        if payload:
            require('imgcheck: a ok' in log and 'imgcheck: b ok' in log, 'missing CRC checks')
        if 'input: END held' in log:
            wait(con, 'input: END released')
        compare(name, path, 'idle')
        count = 0

        def press(key, screen):
            nonlocal count
            start = len(con.text())
            monitor(name, f'sendkey {key} 100')
            count += 1
            wait(con, f'shell: keys {count} free ', start)
            wait(con, f'ui: shown {screen} keys {count}\\b', start)

        for step in range(cycles):
            press('kp_enter', 'menu')
            if step == 0:
                compare(name, path, 'menu')
            press('up', 'menu')
            if step == 0:
                compare(name, path, 'bottom')
            press('down', 'menu')
            press('kp_enter', 'about/info')
            press('f2', 'menu')
            press('f4', 'home')
            if (step + 1) % 10 == 0:
                print(f'navigation: {name} {step + 1}/{cycles}', flush=True)
        press('kp_enter', 'menu')
        press('down', 'menu')
        press('kp_enter', r'menu\+toast')
        wait(con, f'ui: shown menu keys {count}\\b')
        press('f4', 'home')
    finally:
        run(*EMU, 'stop', name)
    require(filecmp.cmp(flash, path / 'flash.bin', shallow=False), 'NOR changed')
    log = con.text()
    require(log.count('board=s66 hwid=') == 1 and not re.search(FAULT, log), 'reset or fault')
    stats = [tuple(map(int, m)) for m in re.findall(MEM, log)]
    require([m[0] for m in stats] == list(range(count + 1)), 'missing memory samples')
    free = min(m[1] for m in stats)
    largest = min(m[2] for m in stats)
    peak = max(m[3] for m in stats)
    require(0 < peak < stats[0][4] - 256 and min(free, largest) > 3 << 20, 'memory budget')
    require(stats[cycles * 6][1] >= stats[6][1] - 1024, 'idle heap drift')
    intervals = wadog_intervals((path / 'trace.log').read_text(errors='replace'))
    require(intervals and min(intervals) >= WINDOW_S[0] and max(intervals) <= WINDOW_S[1],
            f'watchdog gap: {intervals[:5]}')
    print(f'PASS {name}: {cycles} cycles, minimum free {free}, largest {largest}, '
          f'stack {peak}/{stats[0][4]}, NOR unchanged', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', required=True)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--cycles', type=int, default=100)
    parser.add_argument('--only', choices=['flash', 'ram'])
    args = parser.parse_args()
    require(args.cycles > 0, 'expected at least one cycle')
    base = Path(os.environ['FW89_FULLFLASH_S66'])
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='sgold-shell-') as tmp:
        for mode in ('flash', 'ram'):
            if args.only and mode != args.only:
                continue
            cable = mode == 'ram'
            if not args.no_build:
                run(sys.executable, 'tools/fw89.py', 'build', '--board', args.board,
                    *(['--ram'] if cable else []))
            flash = Path(tmp) / f'{mode}.bin'
            if cable:
                shutil.copyfile(base, flash)
                payload = ROOT / 'build/s66-ram/fw89-s66.bin'
            else:
                payload = None
                run(sys.executable, 'tools/sgold/package.py', '--board', args.board, '--base',
                    base, '--image', ROOT / 'build/s66/fw89-s66.img', '--out', flash)
            exercise(args.name + '-' + mode, flash, payload, args.cycles)


if __name__ == '__main__':
    try:
        main()
    except (OSError, subprocess.CalledProcessError, ValueError) as exc:
        sys.exit(f'FAIL s66: {exc}')
