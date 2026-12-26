#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Every hang and every crash leaves its report (doc/logs.md "Crash reports"), in the emulator, on
the debug flash image. For each way "fw89 hang" knows: the phone hangs or crashes, the PMIC switches
it off, and the next start has crash-<n>.log with the thread it was, the registers and the calls,
the table of all threads and the last lines of the log, one of them written less than 30 s before
and in no dmesg.log. Each way starts from the flash the one before left.

  test/emu/hang_test.py --board el71|s75 [--name N] [--no-build] [--spansion] [--ways "loop ..."]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import logs_test as logs  # noqa: E402
from power_test import emu_running, fw89  # noqa: E402

THREAD = r'\n *\d+ +\d+ \S+ +[0-9a-f]{8} [0-9a-f]{8} [0-9a-f]{8} +\d+/\d+ +'
# way: the report's kind, its task (None: any) and what else it says.
WAYS = {
    'loop': (r'hang \(a thread stopped answering\)', 'hang-loop',
             [r'where: hang-loop missed its heartbeat for \d+ ms', r'hang-loop: ready']),
    'block': (r'hang \(a thread stopped answering\)', 'hang-block',
              [r'hang-block waits for the lock at ', r'held by hang-holder pid \d+, sleep, pc ',
               THREAD.replace(r'\S+', r'lock:\d+') + 'hang-block\n']),
    'starve': (r'hang \(the watchdog thread did not run\)', 'hang-starve', [r'\nwatchdog: ready']),
    'masked': (r'hang \(interrupts masked\)', 'hang-masked', []),
    'nested': (r'panic', 'hang-nested', [r'\[a fault in the threads: pc [0-9a-f]{8} ', r'\ndump:']),
    'overflow': (r'panic', 'stack-ovf', [r'\nwhere: stack overflow\n']),
    'badsp': (r'panic', 'hang-badsp', [r'sp dead0000 ', r'sp is on no stack']),
    'irq': (r'panic', None, [r', in an interrupt\n']),
    'busy': (r'panic', 'hang-busy', [THREAD + 'hang-writer\n']),
    'flash': (r'panic', 'hang-flash', [r'Data abort']),
}


def hang(phone, way, failures):
    """Until the phone is off."""
    start = phone.size()
    phone.send('fw89 stack overflow' if way == 'overflow' else f'fw89 hang {way}', r'.')
    for _ in range(80):
        if not emu_running(phone.name):
            break
        logs.emu_ok('wait', phone.name, '--seconds', 0.5)
    else:
        failures.append(f'{way}: the PMIC did not switch the phone off')
    text = phone.text(start)
    line = re.search(r'crash: [^\n]*', text)
    print(f'hang: {way}: {line.group(0) if line else "no crash line on the console"}', flush=True)


def saved(phone, n):
    """crash-<n>.log of the stopped phone, read through sieffs; '' without one."""
    m = re.search(r'data: /data sieffs, (\d+) blocks of (\d+) KiB at (0x[0-9a-f]+)', phone.text(0))
    out = ROOT / 'build/run' / phone.name / 'crash.log'
    out.unlink(missing_ok=True)
    subprocess.run([fw89.build_mksieffs(), ROOT / 'build/run' / phone.name / 'flash.bin',
                    str(int(m[3], 16) - 0xA0000000), str(int(m[2]) * 1024), m[1],
                    fw89.DATA_LAYOUT[phone.board].upper(), 'FFS_0', '2048', 'get',
                    f'/fw89var/logs/crash-{n}.log', out],
                   env={**os.environ, 'SIEFFSIMG_RO': '1'}, capture_output=True)
    return out.read_text(errors='replace') if out.exists() else ''


def check_report(phone, way, n, failures):
    kind, task, wanted = WAYS[way]
    text = saved(phone, n)
    for what in [rf'\nkind: {kind}', rf'\ntask: {task or "[^ ]+"} pid -?\d+', r'\npc [0-9a-f]{8} lr ',
                 r'\nr0  [0-9a-f]{8}', r'\nlast lines:\n' + logs.STAMP, r'\nthreads:\n',
                 *([] if way == 'nested' else [THREAD + 'watchdog\n']),
                 *([] if way == 'badsp' else [r'\nstack [0-9a-f]{8}-[0-9a-f]{8}, \d+ words from sp']),
                 *([] if way in ('badsp', 'nested') else [r'\ncalls: [0-9a-f]{8}']), *wanted]:
        if not re.search(what, text):
            failures.append(f'{way}: crash-{n}.log has no "{what}"')
    if way != 'overflow' and f'mark-{way}' not in text:
        failures.append(f'{way}: the log\'s last line before it is not in crash-{n}.log')
    print(f'hang: {way}: crash-{n}.log {len(text)} bytes: '
          + ', '.join(m.group(1) for m in re.finditer(r'\n((?:kind|task|where): [^\n]*)', text)),
          flush=True)
    keep = ROOT / 'tmp/hang' / f'{phone.name}-{way}.log'
    keep.parent.mkdir(parents=True, exist_ok=True)
    keep.write_text(text)


def check(a, base, name):
    out = ROOT / 'build' / f'{a.board}-debug'
    flash = out / f'flash-{name}.bin'
    if not a.no_build:
        logs.run(logs.FW89 + ['build', '--board', a.board, '--debug'])
    if a.spansion:
        logs.installed(a, base, flash)
    else:
        logs.run(logs.FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--out', flash])
    phone, failures, last, n = logs.Phone(name), [], None, 0
    phone.board = a.board
    try:
        for way in [*a.ways.split(), None]:
            if not logs.boot(a, name, flash):
                return failures + [f'no "{logs.READY}" after {last}']
            copied = last and phone.wait_after(0, rf'logs: crash report \S+/crash-{n + 1}\.log from '
                                               r'EXIT seq \d+: ', 30)
            if way:
                # platform_hang_test() logs "mark-<way>" after this: only the report can have it.
                phone.send('fw89 logs flush', r'logs: flush')
                hang(phone, way, failures)
            else:
                phone.send('fw89 logs flush', r'logs: flush')
            flash = logs.power_cycle(a, name, 1)
            logs.stock_safe(logs.Exit(a.board, flash), way or 'the end', failures)
            if copied:
                n += 1
                check_report(phone, last, n, failures)
            elif last:
                failures.append(f'{last}: no report at the next start')
            last = way
    finally:
        logs.emu_ok('stop', name)
        for f in out.glob(f'flash-{name}*.bin'):
            f.unlink()
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: hang-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--spansion', action='store_true', help='S75: a Spansion flash')
    p.add_argument('--ways', default=' '.join(WAYS))
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'hang_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()), a.name or f'hang-test-{a.board}')
    for f in failures:
        print(f'FAIL {f}')
    if not failures:
        shutil.rmtree(ROOT / 'tmp/hang', ignore_errors=True)
        print(f'PASS hang ({a.board}): {a.ways}')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
