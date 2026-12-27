#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The stack overflow check (D83, NuttX patch 0008) in the emulator, for one board.

FW89's debug flash, booted with the serial console, then "fw89 stack overflow": a thread named
"stack-ovf" with a 2 KiB stack writes 64 bytes past its bottom and sleeps. The switch away from
it must stop the phone with
  PANIC stack overflow: stack-ovf pid <n> stack <bottom>-<top> sp <sp>
naming that thread, its 2 KiB stack and a stack pointer below its bottom, and the thread must
never print "fw89: stack overflow not caught". The instance is always stopped.

  test/emu/stack_guard_test.py --board el71|s75|s68|c81 [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]

STACK = 2048
PANIC = re.compile(r'PANIC stack overflow: (\S+) pid (\d+) stack ([0-9a-f]{8})-([0-9a-f]{8})'
                   r'(?: sp ([0-9a-f]{8}))?')


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def check(a, base, name):
    flash = ROOT / 'build' / f'{a.board}-debug' / f'flash-{name}.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--out', flash])
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'])
    log = ROOT / 'build/run' / name / 'serial.log'
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: ui 0', '--timeout', 120):
            return ['no "fw89_main: ui 0"']
        start = log.stat().st_size
        if not emu_ok('serial', name, '--send', r'fw89 stack overflow\r', '--expect',
                      r'PANIC stack overflow[^\n]*\n', '--timeout', 60):
            return ['no "PANIC stack overflow" line after "fw89 stack overflow"']
        text = log.read_bytes()[start:].decode(errors='replace')
    finally:
        emu_ok('stop', name)
    m = PANIC.search(text)
    if not m:
        return [f'the panic line has another form: {text.strip()[-200:]!r}']
    who, bottom, top = m.group(1), int(m.group(3), 16), int(m.group(4), 16)
    sp = int(m.group(5), 16) if m.group(5) else None
    print(f'stack-guard: {m.group(0)}', flush=True)
    failures = []
    if who != 'stack-ovf':
        failures.append(f'the panic names {who}, not stack-ovf')
    if not STACK - 64 <= top - bottom <= STACK:
        failures.append(f'the stack is {top - bottom} bytes, not about {STACK}')
    if sp is not None and sp >= top:
        failures.append(f'sp {sp:08x} is not inside or below the stack')
    if 'stack overflow not caught' in text:
        failures.append('the thread ran on after its overflow')
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: stack-guard-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: stack guard: FW89_FULLFLASH_{a.board.upper()} is not set')
        sys.exit(77)
    failures = check(a, str(Path(base).resolve()), a.name or f'stack-guard-{a.board}')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: stack guard')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
