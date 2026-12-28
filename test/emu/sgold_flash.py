#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The flash commands of the SGOLD debug image on one phone, over a copy of its stock with
FW89's own disk (doc/storage.md), which has the room they need:

  flash-refuse   the NOR driver refuses every address outside the volumes (doc/debug-console.md);
  rww            no tick is lost while each program and erase is held for 15 ms;
  rww beside     a file is read, and right, while blocks of another partition are erased.

The CF75 starts with every DYB of its Spansion flash set.

  test/emu/sgold_flash.py --board s66|cf75|sk65|... [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'test/emu')]
from phone_smoke import make_disk  # noqa: E402
from tools.sgold.full import package  # noqa: E402

IMAGE = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
DEVICES = {'cf75': 'siemens-cf75+spansion-dyb'}
COMMANDS = (('flash-refuse', r'flash-refuse: (OK|FAIL)[^\n]*\n', 60),
            ('rww 5', r'(rww: ops [^\n]*(OK|FAIL)|fs: FAIL[^\n]*)\r?\n', 300),
            ('rww beside', r'(rww: beside [^\n]*(OK|FAIL)|fs: FAIL[^\n]*)\r?\n', 300))


def emu(*args):
    r = subprocess.run([sys.executable, ROOT / 'tools/emu/emu.py', *map(str, args)], cwd=ROOT,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return r.stdout


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True)
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true', help='use the existing debug image')
    a = p.parse_args()
    stock = os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not stock:
        print(f'skipped {a.board}: FW89_FULLFLASH_{a.board.upper()} not set')
        return 0
    if not a.no_build:
        subprocess.run([sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug'],
                       cwd=ROOT, check=True)
    name = a.name or f'sgold-flash-{a.board}'
    work = ROOT / 'build/check' / name
    work.mkdir(parents=True, exist_ok=True)
    flash = work / 'flash.bin'
    flash.unlink(missing_ok=True)
    package(a.board, Path(stock).read_bytes(), IMAGE.read_bytes(), flash)
    make_disk(a.board, flash)
    failed = 0
    try:
        print(emu('start', name, '--device', DEVICES.get(a.board, f'siemens-{a.board}'), '--flash',
                  flash, '--serial', '--rw', '--sim', 'none', '--battery', '4150'), end='')
        # The start's own jobs over: they write to /data as well.
        emu('serial', name, '--expect', r'jars: /data', '--timeout', '150')
        # The SK65 loses a command sent while END is still held from the start.
        emu('serial', name, '--expect', 'input: END released', '--timeout', '60')
        log = ROOT / 'build/run' / name / 'serial.log'
        for command, answer, timeout in COMMANDS:
            at = len(log.read_text(errors='replace')) if log.exists() else 0
            emu('serial', name, '--send', f'fw89 {command}\\r', '--expect', answer, '--timeout', timeout)
            text = log.read_text(errors='replace')[at:] if log.exists() else ''
            m = re.search(answer, text)
            line = m[0].strip() if m else f'{command}: no answer'
            ok = bool(m) and m[0].rstrip().endswith('OK') or 'flash-refuse: OK' in line
            print(line if ok else f'FAIL {a.board}: {line}', flush=True)
            failed += not ok
        bad = re.search(r'[^\n]*(PANIC|Assertion failed|sgold: CFI )[^\n]*', log.read_text(errors='replace'))
        if bad:
            print(f'FAIL {a.board}: {bad[0]}')
            failed += 1
    finally:
        emu('stop', name)
        flash.unlink(missing_ok=True)
    print(f'{"FAIL" if failed else "PASS"} {a.board}: the flash commands')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
