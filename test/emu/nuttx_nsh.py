#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the NuttX port (doc/debug-console.md) and of FW89's image
(doc/debug-console.md) in the emulator.

For one board and configuration: builds the image (tools/fw89.py build) and a flash from the
user's fullflash, boots it with the serial console and a GPIO trace, and checks
  - the banner "FW89 <git id> board=<b> hwid=<n> cpu=208 os=nuttx" within --banner-timeout
    seconds of wall-clock time, then "FIQ selftest OK" (nsh only);
  - nsh: the NSH prompt; then, as asked,
      --uptime S  /proc/uptime advances within 1% of wall-clock time over S seconds;
      --ostest    ostest runs to "user_main: Exiting" with exit status 0 and no ERROR or FAIL;
  - fw89 (FW89's image, release or --debug): "fw89_main: start board=<b> build=<type>" within
    --main-timeout seconds of the banner, then "fw89_main: bus OK" and "fw89_main: ui 0";
  - --idle S: S more seconds with nothing printed but what the commands asked for; nsh must still
    answer afterwards;
  - one banner only (no reset), and every PM_WADOG toggle in the GPIO trace inside the window of
    hal/wdt.h;
  - fw89img verify on the flash.
The instance is always stopped; the serial log is build/run/<name>/serial.log, copied to --log if
given. Exit status 0 means every check passed.

  test/emu/nuttx_nsh.py --board el71 [--config nsh|fw89] [--debug] [--uptime 60] [--ostest]
                        [--idle 600]
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import data_image

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

PM_WADOG_REG = 'F4300118'
GPIO_DATA = 1 << 9
# hal/include/hal/wdt.h: HAL_PMIC_WDT_MIN_US, HAL_PMIC_WDT_MAX_US
WINDOW_S = (0.45, 2.2)
PROMPT = 'nsh> '
UPTIME = re.compile(r'cat /proc/uptime\r?\n\s*([0-9]+\.[0-9]+)')
OSTEST_FAILURE = re.compile(r'ERROR|FAIL\b|FAILED|nerrors=[1-9]')
ANSI = re.compile(r'\x1b\[[0-9;]*m')
# powerd logs a session's first five battery readings (GAUGE_WINDOW); the last can follow the UI.
STACK_LINE = re.compile(r'telephony: |<[0-9a-f]{4}> |D[A-Z0-9]+ (DEBUG|INFO|NOTICE|ERROR|FATAL) '
                        r'|cpu: run=\S+ .* by=(l1|sim|radio) |powerd: first reading [1-5] ')

TRACE_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\]\s+WRITE\[4\]\s+' + PM_WADOG_REG +
                         r':\s+([0-9A-Fa-f]{8})')


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run(cmd, cwd=ROOT, check=True, **kw)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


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


class Console:
    def __init__(self, name):
        self.name = name
        self.log = ROOT / 'build/run' / name / 'serial.log'

    def text(self):
        return self.log.read_text(errors='replace')

    def command(self, line, expect=PROMPT, timeout=30):
        """Sends a command line; True once `expect` shows up in the output after the send."""
        return emu_ok('serial', self.name, '--send', line + r'\r', '--expect', re.escape(line) +
                      r'[\s\S]*' + expect, '--timeout', timeout)

    def uptime(self):
        """(emulated seconds from /proc/uptime, wall-clock seconds at the send)."""
        wall = time.monotonic()
        if not self.command('cat /proc/uptime'):
            return None, wall
        found = UPTIME.findall(self.text())
        return (float(found[-1]) if found else None), wall


def check_nsh(con, a, failures):
    if not emu_ok('wait', con.name, '--serial', re.escape(PROMPT), '--timeout', 60):
        failures.append('no NSH prompt')
        return
    if 'FIQ selftest OK' not in con.text():
        failures.append('no "FIQ selftest OK"')
    con.command('uptime')

    if a.uptime:
        up0, wall0 = con.uptime()
        time.sleep(a.uptime)
        up1, wall1 = con.uptime()
        if up0 is None or up1 is None:
            failures.append('cat /proc/uptime gave no number')
        else:
            ratio = (up1 - up0) / (wall1 - wall0)
            print(f'uptime: {up1 - up0:.2f} s emulated over {wall1 - wall0:.2f} s wall clock '
                  f'(ratio {ratio:.4f})', flush=True)
            if abs(ratio - 1) > 0.01:
                failures.append(f'uptime off wall clock by {(ratio - 1) * 100:+.2f}%')

    if a.ostest:
        start = len(con.text())
        t0 = time.monotonic()
        if not con.command('ostest', expect=r'user_main: Exiting[\s\S]*' + re.escape(PROMPT),
                           timeout=a.ostest_timeout):
            failures.append(f'ostest did not finish within {a.ostest_timeout} s')
        out = con.text()[start:]
        print(f'ostest: {time.monotonic() - t0:.0f} s wall clock', flush=True)
        if 'ostest_main: Exiting with status 0' not in out:
            failures.append('ostest: no "Exiting with status 0"')
        bad = [l.strip() for l in out.splitlines() if OSTEST_FAILURE.search(l)]
        if bad:
            failures.append(f'ostest: {len(bad)} failure lines, first {bad[0]!r}')

    if a.idle:
        before = len(con.text())
        emu_ok('wait', con.name, '--seconds', a.idle)
        idle_out = con.text()[before:]
        if idle_out.strip():
            failures.append(f'output while idle: {idle_out.strip()[:80]!r}')
        if not con.command('uptime'):
            failures.append('NSH does not answer after the idle run')


def check_fw89(con, a, failures):
    build = 'debug' if a.debug else 'release'
    start = rf'fw89_main: start board={a.board} build={build}\r?\n'
    if not emu_ok('wait', con.name, '--serial', start, '--timeout', a.main_timeout):
        failures.append(f'no "fw89_main: start board={a.board} build={build}" within '
                        f'{a.main_timeout} s')
        return
    if not emu_ok('wait', con.name, '--serial', r'fw89_main: bus (OK|FAIL[^\r\n]*)\r?\n',
                  '--timeout', 10) or 'fw89_main: bus OK' not in con.text():
        failures.append('no "fw89_main: bus OK"')
    if not emu_ok('wait', con.name, '--serial', r'fw89_main: ui -?\d+\r?\n', '--timeout', 30) \
            or 'fw89_main: ui 0' not in con.text():
        failures.append('no "fw89_main: ui 0"')
    # END held at power-on (the emulator's ONLINE start) is logged when it is let go.
    if 'input: END held at start' in con.text() and not emu_ok(
            'wait', con.name, '--serial', r'input: END released\r?\n', '--timeout', 30):
        failures.append('no "input: END released"')
    # hal_log lines go through syslog and can come after later printf lines.
    if 'fw89_main: dsp 0' in con.text() and not emu_ok(
            'wait', con.name, '--serial', r'dsp: booted [^\r\n]*\r?\n', '--timeout', 30):
        failures.append('no "dsp: booted"')
    if a.idle:
        # From the last whole line: the console may be inside one.
        before = con.text().rfind('\n') + 1
        emu_ok('wait', con.name, '--seconds', a.idle)
        # The telephony stack (every FW89 image, D66) logs and reports while the rest is idle:
        # its own lines, "telephony: ..." and Osmocom's "<00xx> file:line ..." or "DMM INFO ...",
        # and the CPU clock changes its layer 1 and SIM ask for ("cpu: ... by=l1").
        # Not the last line while the console is inside it.
        other = [line for line in ANSI.sub('', con.text()[before:]).rpartition('\n')[0].splitlines()
                 if line.strip() and not STACK_LINE.match(line.strip())]
        if other:
            failures.append(f'output while idle: {other[0][:80]!r}')


def check(a, base):
    failures = []
    board, config = a.board, a.config
    out = ROOT / 'build' / (f'{board}-debug' if a.debug else board)
    if config == 'nsh':
        out = out.with_name(out.name + '-nsh')
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', board,
             '--config', config] + (['--debug'] if a.debug else []))
    flashmap = out / 'gen/flashmap.json'
    hwid = json.loads(flashmap.read_text()).get('hardware_id', 0)
    image = out / (f'fw89-{board}.img' if config == 'fw89' else f'nuttx-{config}.img')
    flash = out / f'flash-test-{config}.bin'
    run([FW89IMG, 'build-flash', '--flashmap', flashmap, '--base', base,
         '--image', image, '--out', flash] + data_image.args(board, flashmap))

    con = Console(a.name or f'nuttx-port-{board}-{config}')
    start = time.monotonic()
    run(EMU + ['start', con.name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
               '--trace-io', 'GPIO', '--trace-time'])
    try:
        if not emu_ok('wait', con.name, '--serial', 'FW89 ', '--timeout', a.banner_timeout):
            failures.append(f'no banner within {a.banner_timeout} s')
        else:
            print(f'banner after {time.monotonic() - start:.1f} s wall clock', flush=True)
            (check_nsh if config == 'nsh' else check_fw89)(con, a, failures)
    finally:
        subprocess.run(EMU + ['stop', con.name], cwd=ROOT)

    lines = [l.rstrip('\r') for l in con.text().splitlines()]
    banner = re.compile(rf'^FW89 [0-9a-f]{{8}}(-dirty)? board={board} hwid={hwid} cpu=208 '
                        r'os=nuttx$')
    if 'data: FAIL mount /tmp' in lines:
        failures.append('failed to mount /tmp')
    if not lines or not banner.match(lines[0]):
        failures.append(f'first line is not the banner: {lines[:1]}')
    if sum(1 for l in lines if l.startswith('FW89 ')) > 1:
        failures.append('more than one banner (reset)')
    if a.log:
        shutil.copyfile(con.log, a.log)

    intervals = wadog_intervals((con.log.parent / 'trace.log').read_text(errors='replace'))
    if not intervals:
        failures.append('no PM_WADOG toggles in the GPIO trace')
    else:
        lo, hi = min(intervals), max(intervals)
        print(f'PM_WADOG: {len(intervals)} toggles, interval min {lo * 1000:.1f} ms, '
              f'max {hi * 1000:.1f} ms', flush=True)
        if lo < WINDOW_S[0] or hi > WINDOW_S[1]:
            failures.append(f'PM_WADOG interval outside {WINDOW_S[0]}-{WINDOW_S[1]} s')

    if subprocess.run([FW89IMG, 'verify', '--flashmap', flashmap, '--base', base,
                       '--flash', flash], cwd=ROOT).returncode != 0:
        failures.append('fw89img verify failed')
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--config', default='nsh', choices=['nsh', 'fw89'])
    p.add_argument('--debug', action='store_true', help='the debug build (fw89)')
    p.add_argument('--uptime', type=float, default=0, metavar='S',
                   help='compare /proc/uptime with wall clock over S seconds (nsh)')
    p.add_argument('--ostest', action='store_true', help='run ostest (nsh)')
    p.add_argument('--ostest-timeout', type=float, default=900)
    p.add_argument('--idle', type=float, default=0, metavar='S', help='idle S seconds at the end')
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: nuttx-port-<board>-<config>)')
    p.add_argument('--log', type=Path, help='copy the serial log here')
    p.add_argument('--banner-timeout', type=float, default=60)
    p.add_argument('--main-timeout', type=float, default=30,
                   help='seconds from the banner to "fw89_main: start" (fw89)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'nuttx_nsh: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    what = f'fw89 {"debug" if a.debug else "release"}' if a.config == 'fw89' else 'nuttx nsh'
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: {what}')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
