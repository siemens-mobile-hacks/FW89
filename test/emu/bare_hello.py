#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the bare-metal first light (doc/tasks/T1.3-bare-hello.md) in the emulator.

For one board: builds the image (os/bare/build.sh) and a flash from the user's fullflash, boots
it with the serial console and a GPIO trace, and checks
  - the banner "FW89 <git id> board=<b> hwid=<n> cpu=<MHz> sdram=<MiB>" within --banner-timeout
    seconds of wall-clock time, with the board's hardware ID from boards/<b>.toml;
  - "SDRAM OK 16" next, then "HB 1" ... "HB <n>" with nothing else in between (no reset);
  - every PM_WADOG toggle in the GPIO trace inside the window of hal/wdt.h, printing the minimum
    and maximum interval (emulated time);
  - fw89img verify on the flash.
The instance is always stopped. Exit status 0 means every check passed.

  test/emu/bare_hello.py --board el71 [--heartbeats 120] [--base FULLFLASH] [--name NAME]
"""

import argparse
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

PM_WADOG_REG = 'F4300118'
GPIO_DATA = 1 << 9
# hal/include/hal/wdt.h: HAL_PMIC_WDT_MIN_US, HAL_PMIC_WDT_MAX_US
WINDOW_S = (0.45, 2.2)

TRACE_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\]\s+WRITE\[4\]\s+' + PM_WADOG_REG +
                         r':\s+([0-9A-Fa-f]{8})')


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run(cmd, cwd=ROOT, check=True, **kw)


def wadog_intervals(trace):
    """Seconds between PM_WADOG level changes, from the take-over (first write low, then high)."""
    level, changes = None, []
    for line in trace.splitlines():
        m = TRACE_WRITE.match(line)
        if not m:
            continue
        high = bool(int(m.group(2), 16) & GPIO_DATA)
        if level is not None and high != level:
            changes.append(float(m.group(1)))
        level = high
    return [b - a for a, b in zip(changes, changes[1:])]


def check(board, heartbeats, base, name, banner_timeout, build):
    failures = []
    out = ROOT / 'build' / board
    if build:
        run([str(ROOT / 'os/bare/build.sh'), board])
    flashmap = out / 'gen-bare/flashmap.json'
    hwid = json.loads(flashmap.read_text()).get('hardware_id', 0)
    flash = out / 'flash-test-bare.bin'
    run([FW89IMG, 'build-flash', '--flashmap', flashmap, '--base', base,
         '--image', out / 'fw89-bare.img', '--out', flash])

    start = time.monotonic()
    run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
               '--trace-io', 'GPIO', '--trace-time'])
    try:
        banner_ok = subprocess.run(EMU + ['wait', name, '--serial', 'FW89 ', '--timeout',
                                          str(banner_timeout)], cwd=ROOT).returncode == 0
        print(f'banner after {time.monotonic() - start:.1f} s wall clock', flush=True)
        if not banner_ok:
            failures.append(f'no banner within {banner_timeout} s')
        else:
            subprocess.run(EMU + ['wait', name, '--serial', rf'\nHB {heartbeats}\n', '--timeout',
                                  str(heartbeats * 3 + 30)], cwd=ROOT)
    finally:
        subprocess.run(EMU + ['stop', name], cwd=ROOT)

    rundir = ROOT / 'build/run' / name
    lines = [l.rstrip('\r') for l in (rundir / 'serial.log').read_text(errors='replace')
             .splitlines()]
    banner = re.compile(rf'^FW89 [0-9a-f]{{8}}(-dirty)? board={board} hwid={hwid} cpu=208 '
                        r'sdram=16$')
    expected = ['SDRAM OK 16'] + [f'HB {n}' for n in range(1, heartbeats + 1)]
    if not lines or not banner.match(lines[0]):
        failures.append(f'first line is not the banner: {lines[:1]}')
    body = lines[1:1 + len(expected)]
    if body != expected:
        bad = next((i for i, (a, b) in enumerate(zip(body, expected)) if a != b), len(body))
        failures.append(f'line {bad + 2}: expected {expected[bad]!r}, got '
                        f'{body[bad] if bad < len(body) else "end of log"!r}')
    if sum(1 for l in lines if l.startswith('FW89 ')) > 1:
        failures.append('more than one banner (reset)')

    intervals = wadog_intervals((rundir / 'trace.log').read_text(errors='replace'))
    if not intervals:
        failures.append('no PM_WADOG toggles in the GPIO trace')
    else:
        lo, hi = min(intervals), max(intervals)
        print(f'PM_WADOG: {len(intervals)} toggles, interval min {lo * 1000:.1f} ms, '
              f'max {hi * 1000:.1f} ms', flush=True)
        if lo < WINDOW_S[0] or hi > WINDOW_S[1]:
            failures.append(f'PM_WADOG interval outside {WINDOW_S[0]}-{WINDOW_S[1]} s')
        if len(intervals) < heartbeats - 2:
            failures.append(f'only {len(intervals)} toggles for {heartbeats} s')

    if subprocess.run([FW89IMG, 'verify', '--flashmap', flashmap, '--base', base,
                       '--flash', flash], cwd=ROOT).returncode != 0:
        failures.append('fw89img verify failed')
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 's68'])
    p.add_argument('--heartbeats', type=int, default=120)
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: bare-hello-<board>)')
    p.add_argument('--banner-timeout', type=float, default=60)
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'bare_hello: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a.board, a.heartbeats, str(Path(base).resolve()),
                     a.name or f'bare-hello-{a.board}', a.banner_timeout, not a.no_build)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: bare hello, {a.heartbeats} heartbeats')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
