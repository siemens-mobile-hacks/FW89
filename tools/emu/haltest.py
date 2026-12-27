#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run FW89's bare-metal HAL tests (test/hal/) in the emulator (doc/testing.md).

For one board: builds a test image with the selected suites (os/bare/build.sh haltest, as
build/<board>/<name>.img), writes it into a copy of the user's fullflash with fw89img, boots it
with the serial console and a GPIO
trace, waits for the TAP result and stops the instance. The run fails, naming the test, on
  - any "not ok" line;
  - a PANIC line (an exception or hal_panic), a reset (a second "TAP version 13") or no result
    line within --timeout seconds;
  - a plan or result line that doesn't match the tests seen, or the bsp's tap-result.awk
    disagreeing with the verdict;
  - an interval between PM_WADOG toggles in the GPIO trace outside the window of hal/wdt.h, or
    none at all in a run of all the suites (a run of a few may be too short for one);
  - a skipped test that is neither in ALLOWED_SKIPS for the board nor named by --allow-skip.
With --expect-fail, the run passes only if exactly the named tests fail and nothing else does.

  tools/emu/haltest.py --board el71 [--suite boot --suite vic ...] [--base FULLFLASH]
                       [--name NAME] [--timeout S] [--no-build] [--expect-fail 'SUITE: TEST']
                       [--allow-skip 'SUITE: TEST'] [--sdcard DIR|IMG]

--sdcard puts a card in the slot (emu.py start --sdcard; an image is copied first, so the suites
may write to it).

Suites are test/hal/suites/NAME.c (all of them by default, boot first) or test/hal/selftest/NAME.c.
Exit status 0 means the run passed.
"""

import argparse
import os
import re
import subprocess
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')
SUITES = ROOT / 'test/hal/suites'
SELFTEST = ROOT / 'test/hal/selftest'
TAP_RESULT_AWK = ROOT / 'third_party/bsp/unit/tap-result.awk'

PM_WADOG_REG = 'F4300118'
GPIO_DATA = 1 << 9
# hal/include/hal/wdt.h: HAL_PMIC_WDT_MIN_US, HAL_PMIC_WDT_MAX_US
WINDOW_S = (0.45, 2.2)
TRACE_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\]\s+WRITE\[4\]\s+' + PM_WADOG_REG +
                         r':\s+([0-9A-Fa-f]{8})')

TEST_LINE = re.compile(r'^(ok|not ok) (\d+) - (.*?)(?: # SKIP (.*))?$')
PLAN_LINE = re.compile(r'^1\.\.(\d+)$')
RESULT_LINE = re.compile(r'^# result: (PASS|FAIL) \((\d+) failed\)$')
SUITE_LINE = re.compile(r'^# --- (.*) ---$')
END = r'(# result: [A-Z]+ \(\d+ failed\)\n|PANIC [^\n]*\n)'

# The skips the suites make by design, per board. Any other skip fails the run, so that, say,
# test/hal/suites/cfi.c skipping every write test on a data block that isn't blank is seen.
DIF_NO_READ = ('s75', 's68', 'c81')  # the emulator's SSD1286, L2F50333T and PCF8882 have no read
ALLOWED_SKIPS = {
    'gpio: driven levels and edges': ('el71',),
    'mmci: SD card': ('el71', 's75', 's68', 'c81'),  # no card in the slot (not with --sdcard)
    'dif: panel device code': DIF_NO_READ,
    'dif: GRAM read-back': DIF_NO_READ,
    'dif: argb GRAM read-back': DIF_NO_READ,
    'dif: vuy GRAM read-back': DIF_NO_READ,
    'w2182: GPIO set-up read-back': ('s75', 'c81'),  # the emulator has no W2182
    'w2182_diag: W2182 diagnosis': ('el71', 's68'),  # phones with the W2182 only
    'w2182_panel: w2182_panel': ('el71', 's75', 's68', 'c81'),  # the emulator has no W2182
}


@dataclass
class Tap:
    tests: list = field(default_factory=list)  # (number, ok, name, skip reason or None)
    starts: int = 0
    plan: int = None
    result: tuple = None  # (verdict, failed count)
    panic: str = None
    suite: str = None  # the suite running when the log ended or the panic came


def parse_tap(text):
    """Reads the TAP output of test/hal/tap.c from a serial log."""
    tap = Tap()
    for raw in text.replace('\0', '').splitlines():
        line = raw.rstrip('\r')
        if line == 'TAP version 13':
            tap.starts += 1
        elif m := TEST_LINE.match(line):
            tap.tests.append((int(m.group(2)), m.group(1) == 'ok', m.group(3), m.group(4)))
        elif m := SUITE_LINE.match(line):
            tap.suite = m.group(1)
        elif m := PLAN_LINE.match(line):
            tap.plan = int(m.group(1))
        elif m := RESULT_LINE.match(line):
            tap.result = (m.group(1), int(m.group(2)))
        elif line.startswith('PANIC ') and tap.panic is None:
            tap.panic = line[len('PANIC '):]
    return tap


def where(tap):
    last = f", after test {tap.tests[-1][0]} '{tap.tests[-1][2]}'" if tap.tests else ''
    return f'in suite {tap.suite or "(none)"}{last}'


def problems(tap):
    """Everything wrong with a run except the failed tests themselves."""
    out = []
    if tap.starts == 0:
        out.append('no TAP output')
    if tap.starts > 1:
        out.append(f'the phone reset during the run ({tap.starts} starts)')
    if tap.panic is not None:
        out.append(f'PANIC {tap.panic} ({where(tap)})')
    elif tap.result is None:
        out.append(f'no result line ({where(tap)})')
    else:
        failed = sum(1 for t in tap.tests if not t[1])
        if tap.plan != len(tap.tests):
            out.append(f'plan 1..{tap.plan} but {len(tap.tests)} tests')
        if [t[0] for t in tap.tests] != list(range(1, len(tap.tests) + 1)):
            out.append('test numbers are not 1, 2, 3, ...')
        if tap.result != ('FAIL' if failed else 'PASS', failed):
            out.append(f'result line {tap.result} but {failed} tests failed')
    return out


def failed_tests(tap):
    return [f'not ok {n} - {name}' for n, ok, name, _ in tap.tests if not ok]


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


def suite_file(name):
    if name.endswith('.c'):
        return Path(name).resolve()
    for d in (SUITES, SELFTEST):
        if (d / f'{name}.c').exists():
            return d / f'{name}.c'
    raise SystemExit(f'haltest: no suite {name!r} in {SUITES} or {SELFTEST}')


def default_suites():
    names = sorted(p.stem for p in SUITES.glob('*.c'))
    return ['boot'] + [n for n in names if n != 'boot'] if 'boot' in names else names


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], cwd=ROOT, check=True)


def emulate(board, files, base, name, timeout, build, sdcard=None, pmic=None):
    """The image and its flash are named after the instance (build/<board>/NAME.img and
    NAME-flash.bin), so that runs with different suites can go on at the same time."""
    out = ROOT / 'build' / board
    if build:
        run([ROOT / 'os/bare/build.sh', '--name', name, board, 'haltest'] +
            [f.relative_to(ROOT) if f.is_relative_to(ROOT) else f for f in files])
    flash = out / f'{name}-flash.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen-bare/flashmap.json', '--base', base,
         '--image', out / f'{name}.img', '--out', flash])
    start = time.monotonic()
    card = ['--sdcard', str(sdcard)] if sdcard else []
    device = f'siemens-{board}' + (f'+pmic-{pmic}' if pmic else '')
    # --battery 0: the board's own voltage, which the ADC suite expects (board.h, from boardgen).
    run(EMU + ['start', name, '--device', device, '--flash', flash, '--serial', '--battery', '0',
               '--trace-io', 'GPIO', '--trace-time'] + card)
    try:
        subprocess.run(EMU + ['wait', name, '--serial', END, '--timeout', str(timeout)],
                       cwd=ROOT)
    finally:
        subprocess.run(EMU + ['stop', name], cwd=ROOT)
    print(f'run took {time.monotonic() - start:.1f} s wall clock', flush=True)
    rundir = ROOT / 'build/run' / name
    return ((rundir / 'serial.log').read_text(errors='replace'),
            (rundir / 'trace.log').read_text(errors='replace'))


def unexpected_skips(board, tap, allow_skip=(), card=False):
    allowed = {name for name, boards in ALLOWED_SKIPS.items() if board in boards}
    if card:
        allowed.discard('mmci: SD card')
    allowed |= set(allow_skip or ())
    return [f'skipped {n} - {name} # SKIP {reason}' for n, _, name, reason in tap.tests
            if reason is not None and name not in allowed]


def check(board, log, trace, expect_fail, allow_skip=(), card=False, all_suites=False):
    tap = parse_tap(log)
    failures = problems(tap)
    failures += unexpected_skips(board, tap, allow_skip, card)
    failed = failed_tests(tap)
    failed_names = sorted(name for _, ok, name, _ in tap.tests if not ok)
    if expect_fail:
        if failed_names != sorted(expect_fail):
            failures.append(f'expected exactly {sorted(expect_fail)} to fail, got {failed_names}')
    else:
        failures += failed

    if TAP_RESULT_AWK.exists() and tap.result is not None:
        awk = subprocess.run(['awk', '-f', str(TAP_RESULT_AWK)], input=log.replace('\0', ''),
                             text=True, capture_output=True)
        if (awk.returncode == 0) != (tap.result[0] == 'PASS'):
            failures.append(f'tap-result.awk says {"PASS" if awk.returncode == 0 else "FAIL"}, '
                            f'the result line {tap.result[0]}')

    intervals = wadog_intervals(trace)
    if not intervals:
        print('PM_WADOG: fewer than two toggles in the GPIO trace', flush=True)
        if all_suites:  # they run for many watchdog periods
            failures.append('no PM_WADOG interval in the GPIO trace')
    else:
        lo, hi = min(intervals), max(intervals)
        print(f'PM_WADOG: {len(intervals)} toggles, interval min {lo * 1000:.1f} ms, '
              f'max {hi * 1000:.1f} ms', flush=True)
        if lo < WINDOW_S[0] or hi > WINDOW_S[1]:
            failures.append(f'PM_WADOG interval outside {WINDOW_S[0]}-{WINDOW_S[1]} s')

    skipped = sum(1 for t in tap.tests if t[3] is not None)
    summary = f'{len(tap.tests)} tests, {len(failed)} failed, {skipped} skipped'
    return failures, summary


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68', 'c81'])
    p.add_argument('--suite', action='append', help='suite name or .c file (repeatable)')
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: haltest-<board>)')
    p.add_argument('--timeout', type=float, default=120, help='seconds to wait for the result')
    p.add_argument('--no-build', action='store_true',
                   help='use the existing image (build/<board>/<name>.img)')
    p.add_argument('--sdcard', type=Path, help='card directory or image (default: no card)')
    p.add_argument('--pmic', metavar='REV',
                   help="the emulator's PMIC part (tools/emu/emu.py PMIC_REVISIONS; default the "
                        "board's)")
    p.add_argument('--expect-fail', action='append', metavar="'SUITE: TEST'",
                   help='pass only if exactly these tests fail (repeatable)')
    p.add_argument('--allow-skip', action='append', metavar="'SUITE: TEST'",
                   help='a skip of this test passes, besides ALLOWED_SKIPS (repeatable)')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'haltest: set FW89_FULLFLASH_{a.board.upper()} or --base')

    files = [suite_file(s) for s in (a.suite or default_suites())]
    log, trace = emulate(a.board, files, str(Path(base).resolve()),
                         a.name or f'haltest-{a.board}', a.timeout, not a.no_build, a.sdcard,
                         a.pmic)
    print(log.replace('\0', ''), end='' if log.endswith('\n') else '\n')
    failures, summary = check(a.board, log, trace, a.expect_fail, a.allow_skip, bool(a.sdcard),
                              not a.suite)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    verdict = 'PASS' if not failures else 'FAIL'
    expected = f', expected failures {a.expect_fail}' if a.expect_fail else ''
    print(f'{verdict} {a.board}: HAL tests ({", ".join(f.stem for f in files)}): '
          f'{summary}{expected}')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
