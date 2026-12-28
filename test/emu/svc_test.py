#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The SVC dispatch test in the emulator: NuttX's own SVC handler, no foreign-SWI hook (D17).

Builds FW89's debug image, makes a flash from the user's fullflash, boots it with the serial
console and runs services/init/src/svc_test.c:
  - switch: "fw89 svc-test switch", 1000 semaphore round trips between two threads; each block
    is NuttX's own svc (SYS_switch_context). Must print "svc-test: switch ... OK";
  - foreign: "fw89 svc-test foreign", an ARM "svc #0x8001" with r0 = 0x1234 as a Siemens ELF
    would issue it. NuttX ignores the immediate and does not know command 0x1234, so the
    expected result is "Syscall from 0x<the address after the svc>" and a panic in
    arm/arm_syscall.c: a foreign SWI stops the phone with a clear message instead of running
    something.
The instance is always stopped.

  test/emu/svc_test.py --board el71|s75 [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

import data_image

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

FOREIGN = re.compile(r'svc-test: foreign svc #0x8001 at 0x([0-9a-f]+) r0=0x1234, return '
                     r'0x([0-9a-f]+)')
SYSCALL_FROM = re.compile(r'Syscall from 0x([0-9a-f]+)')
PANIC = re.compile(r'Assertion failed panic: at file: (arm/arm_syscall\.c:\d+)')


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def serial(name, cmd, expect, timeout=60):
    return emu_ok('serial', name, '--send', cmd + r'\r', '--expect', expect, '--timeout', timeout)


def check(a, base):
    failures = []
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    flash = out / 'flash-test-svc.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base', base,
         '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    name = a.name or f'svc-test-{a.board}'
    log = ROOT / 'build/run' / name / 'serial.log'
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'])
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: ui 0', '--timeout', 90):
            return ['no "fw89_main: ui 0"']
        if b'input: END held at start' in log.read_bytes() and not emu_ok(
                'wait', name, '--serial', r'input: END released', '--timeout', 60):
            return ['no "input: END released"']
        if not serial(name, 'fw89 svc-test switch', r'svc-test: (switch|FAIL)[^\r\n]*\r?\n'):
            failures.append('switch: no answer')
        if not serial(name, 'fw89 svc-test foreign', PANIC.pattern, 30):
            failures.append('foreign: no panic in arm/arm_syscall.c')
    finally:
        emu_ok('stop', name)
    text = log.read_text(errors='replace')
    m = re.search(r'svc-test: switch [^\r\n]*OK', text)
    print(m.group(0) if m else 'switch: no OK line', flush=True)
    if not m:
        failures.append('switch: no "svc-test: switch ... OK"')
    for line in text.splitlines():
        if line.startswith('svc-test: FAIL'):
            failures.append(line.strip())
    m = FOREIGN.search(text)
    if not m:
        failures.append('foreign: no "svc-test: foreign" line')
        return failures
    ret = int(m.group(2), 16)
    rest = text[m.end():]
    s, p = SYSCALL_FROM.search(rest), PANIC.search(rest)
    print(f'foreign: svc #0x8001 at 0x{m.group(1)}, '
          f'{s.group(0) if s else "no Syscall from line"}, '
          f'{"panic at " + p.group(1) if p else "no panic"}', flush=True)
    if not s or int(s.group(1), 16) != ret:
        failures.append(f'foreign: expected "Syscall from 0x{ret:x}"')
    if not p:
        failures.append('foreign: no panic in arm/arm_syscall.c')
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: svc-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'svc_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: svc')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
