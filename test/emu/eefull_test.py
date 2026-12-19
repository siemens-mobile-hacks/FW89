#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""E71: a sub-range move saved into EEFULL 5436 +0x12 and taken at the next start (D130 amended
2026-12-18, doc/hw/eefull-write.md).

Boots the debug image on a copy of the E71's fullflash with the flash writable, waits for the
radio start's `telephony: l1 subrange start r7=N`, moves the sub-range one step (`fw89 telephony
subrange up`, or down at the range's end) as the camp's watch would, and expects
`telephony: l1 subrange saved eefull 5436 +0x12 = M`. Then, with the emulator stopped, the flash
it wrote: BCORE, EELITE and everything outside EEFULL as before, in EEFULL only one new record and
the old copy's state word changed, and 5436 reading M (tools/eeprom.py). Last, a second boot on
that flash must start the radio at r7=M: the move persisted across a power cycle.

FW89_FULLFLASH_E71=... CHECK_BOARDS=e71 CHECK_TESTS=eefull scripts/check.sh emu
"""

import argparse
import json
import os
import re
import shutil
import sys
import tempfile
from pathlib import Path

from e71_test import prepare
from uidemo import EMU, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools'))
import eeprom  # noqa: E402

START = re.compile(rb'telephony: l1 subrange start r7=(\d+) next=\d+ range=(\d+)-(\d+)')
SAVED = re.compile(rb'telephony: l1 subrange saved eefull 5436 \+0x12 = (\d+)')
FAILED = re.compile(rb'telephony: l1 subrange save of \d+ failed -?\d+')


def regions(out):
    flash = json.loads((out / 'gen/flashmap.json').read_text())['flash']
    by = {r['name']: r for r in flash['region']}
    return {n: (by[n]['start'] - flash['base'], by[n]['size'])
            for n in ('BCORE', 'EELITE', 'EEFULL')}


def start_of(region):
    got = eeprom.read(region, 5436, True)
    if not got or len(got[0]) != 20 or got[1] != 1:
        raise ValueError('EEFULL 5436 unreadable or not version 1, 20 bytes')
    return int.from_bytes(got[0][0x12:0x14], 'little')


def boot(name, flash):
    run(EMU + ['start', name, '--device', 'siemens-e71', '--flash', flash, '--serial', '--rw'])
    p = Phone(name, 'e71')
    if not p.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 90):
        raise ValueError(f'UI did not start, see {p.log}')
    if not p.wait(START, 0, 120):
        raise ValueError(f'no "telephony: l1 subrange start" line, see {p.log}')
    m = START.search(p.log.read_bytes())
    return p, int(m[1]), int(m[2]), int(m[3])


def check_flash(before, after, regs):
    if len(before) != len(after):
        raise ValueError('the flash changed size')
    ee_at, ee_size = regs['EEFULL']
    for name in ('BCORE', 'EELITE'):
        at, size = regs[name]
        if before[at:at + size] != after[at:at + size]:
            raise ValueError(f'{name} changed')
    # FW89's own regions change as it runs (/data, logs): only EEFULL's bytes are judged.
    changed = [i for i in range(ee_size) if before[ee_at + i] != after[ee_at + i]]
    if not changed:
        raise ValueError('EEFULL unchanged')
    # One record (its entry and the data below it, within 0x200 + 32 bytes) and one state word.
    clusters = [[changed[0]]]
    for i in changed[1:]:
        if i - clusters[-1][-1] > 0x240:
            clusters.append([])
        clusters[-1].append(i)
    words = [c for c in clusters if c[-1] - c[0] < 2 and c[0] & ~1 == c[-1] & ~1]
    records = [c for c in clusters if c not in words]
    if len(clusters) != 2 or len(records) != 1 or len(words) != 1:
        spans = ', '.join(f'0x{c[0]:x}-0x{c[-1]:x}' for c in clusters)
        raise ValueError(f'EEFULL changed outside one record and one state word: {spans}')
    lo, rest = records[0], words[0]
    for i in changed:
        if before[ee_at + i] & after[ee_at + i] != after[ee_at + i]:
            raise ValueError(f'EEFULL +0x{i:x}: a bit went from 0 to 1 (an erase?)')
    return len(lo), len(rest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', default='e71', choices=['e71'])
    parser.add_argument('--name', default='eefull')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--base', type=Path, default=os.getenv('FW89_FULLFLASH_E71'))
    a = parser.parse_args()
    if not a.base:
        parser.error('set FW89_FULLFLASH_E71 or --base')
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', 'e71', '--debug'])
    out = ROOT / 'build/e71-debug'
    regs = regions(out)
    run_dir = ROOT / 'build/run' / a.name
    with tempfile.TemporaryDirectory(prefix='eefull-', dir=ROOT / 'build') as tmp:
        dest = Path(tmp) / 'flash.bin'
        prepare(a.base.resolve(), out, dest)
        before = dest.read_bytes()
        at, size = regs['EEFULL']
        was = start_of(before[at:at + size])
        try:
            p, r7, low, high = boot(a.name, dest)
            if r7 != was:
                raise ValueError(f'radio started at r7={r7}, EEFULL 5436 says {was}')
            up = r7 < high
            want = r7 + 1 if up else r7 - 1
            if not emu_ok('serial', a.name, '--send',
                          f'fw89 telephony subrange {"up" if up else "down"}\\r',
                          '--expect', 'telephony: subrange 0', '--timeout', 30):
                raise ValueError(f'fw89 telephony subrange refused, see {p.log}')
            if not p.wait(SAVED, 0, 60):
                why = FAILED.search(p.log.read_bytes())
                raise ValueError(f'no save line ({why[0].decode() if why else "no failure line"})')
            saved = int(SAVED.search(p.log.read_bytes())[1])
            if saved != want:
                raise ValueError(f'saved {saved}, moved to {want}')
            print(f'e71: sub-range {r7} -> {want} saved into EEFULL 5436 (range {low}-{high})')
        finally:
            emu_ok('stop', a.name)
        written = Path(tmp) / 'written.bin'
        shutil.copyfile(run_dir / 'flash.bin', written)
        if dest.with_suffix('.bin.esn').exists():
            shutil.copyfile(dest.with_suffix('.bin.esn'), written.with_suffix('.bin.esn'))
        after = written.read_bytes()
        record, word = check_flash(before, after, regs)
        now = start_of(after[at:at + size])
        if now != want:
            raise ValueError(f'EEFULL 5436 +0x12 reads {now} in the written flash, not {want}')
        print(f'e71: flash: BCORE, EELITE kept; EEFULL {record} bytes of one record and {word} of '
              'the old state word changed, 5436 reads the new value')
        try:
            p, r7, _, _ = boot(a.name, written)
            if r7 != want:
                raise ValueError(f'second start at r7={r7}, not the saved {want}')
            if FAILED.search(p.log.read_bytes()):
                raise ValueError('a save failed on the second start')
            print(f'e71: second start takes r7={r7} from EEFULL 5436')
        finally:
            emu_ok('stop', a.name)
    shutil.rmtree(run_dir, ignore_errors=True)
    print('PASS eefull')


if __name__ == '__main__':
    try:
        main()
    except ValueError as exc:
        sys.exit(f'FAIL eefull: {exc}')
