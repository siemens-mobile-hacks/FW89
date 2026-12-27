#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""EEFULL writes on the emulator, each checked in the flash it leaves (doc/hw/eefull-write.md).

E71 (NSG layout): a sub-range move saved into EEFULL 5436 +0x12 and taken at the next start (D130
amended 2026-12-18).

Boots the debug image on a copy of the E71's fullflash with the flash writable, waits for the
radio start's `telephony: l1 subrange start r7=N`, moves the sub-range one step (`fw89 telephony
subrange up`, or down at the range's end) as the camp's watch would, and expects
`telephony: l1 subrange saved eefull 5436 +0x12 = M`. Then, with the emulator stopped, the flash
it wrote: BCORE, EELITE and everything outside EEFULL as before, in EEFULL only one new record and
the old copy's state word changed, and 5436 reading M (tools/eeprom.py). Last, a second boot on
that flash must start the radio at r7=M: the move persisted across a power cycle.

S75 (SG layout, D132 amended 2026-12-19), EL71 and C81 (NSG): once camped, `fw89 telephony afc learn`
has the AFC learning take a sample at its next idle update and write it into EEFULL 5439 +0x34 as
every sample is written; expects `telephony: l1 afc learn saved eefull 5439 +0x34 count=N`. In the
flash: BCORE, EELITE and the rest as before; in EEFULL only 5439's new data (its version byte and
0x5C bytes), its new 16-byte entry and the old entry's state word changed, bits only cleared, the
new entry valid and the old one obsolete (on the EL71 and C81: one record and one state word, as the
E71's); 5439 differs from before only in the 16 bytes at +0x34, its count byte N. A second boot on
that flash must load count N (the camp line's `learn=S/N/F`). Last the stock firmware, on a copy of
the fullflash with that EEFULL: once it runs, its RAM holds 5439 as FW89 wrote it, it has written
records of its own to EEFULL, and 5439 in the flash is still FW89's.

FW89_FULLFLASH_E71=... CHECK_BOARDS=e71 CHECK_TESTS=eefull scripts/check.sh emu
FW89_FULLFLASH_S75=... CHECK_BOARDS="s75 el71 c81" CHECK_TESTS=eefull scripts/check.sh emu
"""

import argparse
import json
import os
import re
import shutil
import sys
import tempfile
from pathlib import Path

import data_image
from e71_test import prepare
from uidemo import EMU, FW89IMG, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools'))
import eeprom  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402

START = re.compile(rb'telephony: l1 subrange start r7=(\d+) next=\d+ range=(\d+)-(\d+)')
SAVED = re.compile(rb'telephony: l1 subrange saved eefull 5436 \+0x12 = (\d+)')
FAILED = re.compile(rb'telephony: l1 subrange save of \d+ failed -?\d+')
CAMP = re.compile(rb'telephony: l1 afc track camp state=0d [^\r\n]* learn=\d+/(\d+)/\d+ ')
LEARN_SAVED = re.compile(rb'telephony: l1 afc learn saved eefull 5439 \+0x34 count=(\d+) fits=\d+')
LEARN_FAILED = re.compile(rb'telephony: l1 afc learn save failed -?\d+')
LEARN_AT, LEARN_LEN, LEARN_SIZE = 0x34, 16, 0x5C
# The SDRAM, and how long the stock runs: past its search and its first EEPROM records.
RAM_AT, RAM_SIZE, STOCK_S = 0xA8000000, 0x1000000, 60
SG_ENTRY = 16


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


def learning(region):
    got = eeprom.find(region, 5439, True)
    if not got or got[1] != 1 or len(got[0]) != LEARN_SIZE:
        raise ValueError('EEFULL 5439 unreadable or not version 1 and 0x5C bytes')
    return got[0], got[2]


def check_flash_sg(before, after, regs):
    """The S75's SG write: 5439's data (after its version byte), its new entry, and the old
    entry's state word; returns the 5439 data written."""
    if len(before) != len(after):
        raise ValueError('the flash changed size')
    for name in ('BCORE', 'EELITE'):
        at, size = regs[name]
        if before[at:at + size] != after[at:at + size]:
            raise ValueError(f'{name} changed')
    at, size = regs['EEFULL']
    old_region, new_region = before[at:at + size], after[at:at + size]
    old, _ = learning(old_region)
    new, data_at = learning(new_region)
    if data_at is None:
        raise ValueError('EEFULL 5439 is not one run in the SG layout')
    diff = [i for i in range(LEARN_SIZE) if old[i] != new[i]]
    if not diff or diff[0] < LEARN_AT or diff[-1] >= LEARN_AT + LEARN_LEN:
        raise ValueError('5439 changed outside +0x34..+0x43 (or not at all)')
    changed = [i for i in range(size) if old_region[i] != new_region[i]]
    for i in changed:
        if old_region[i] & new_region[i] != new_region[i]:
            raise ValueError(f'EEFULL +0x{i:x}: a bit went from 0 to 1 (an erase?)')
    units = {}
    for i in changed:
        if not data_at - 1 <= i < data_at + LEARN_SIZE:
            units.setdefault(i // SG_ENTRY, []).append(i % SG_ENTRY)
    states = [u for u, offs in units.items() if max(offs) < 4]
    entries = [u for u in units if u not in states]
    if len(units) != 2 or len(states) != 1 or len(entries) != 1:
        spans = ', '.join(f'0x{u * SG_ENTRY:x}' for u in sorted(units))
        raise ValueError(f'EEFULL changed outside 5439\'s data, one entry and one state word: '
                         f'{spans}')
    def state(u):
        return int.from_bytes(new_region[u * SG_ENTRY:u * SG_ENTRY + 4], 'little')
    if state(entries[0]) != eeprom.VALID or state(states[0]) != eeprom.OBSOLETE:
        raise ValueError(f'new entry state {state(entries[0]):08x}, old {state(states[0]):08x}')
    return new


def wait_camp(p):
    if not p.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 90):
        raise ValueError(f'UI did not start, see {p.log}')
    if not p.wait(CAMP, 0, 180):
        raise ValueError(f'no "telephony: l1 afc track camp state=0d" line, see {p.log}')
    return int(CAMP.search(p.log.read_bytes())[1])


def check_flash_nsg(before, after, regs):
    """The EL71's and C81's NSG write: one record and one state word (check_flash), 5439 changed only in
    the 16 bytes written; returns the 5439 data written."""
    check_flash(before, after, regs)
    at, size = regs['EEFULL']
    old, new = learning(before[at:at + size])[0], learning(after[at:at + size])[0]
    diff = [i for i in range(LEARN_SIZE) if old[i] != new[i]]
    if not diff or diff[0] < LEARN_AT or diff[-1] >= LEARN_AT + LEARN_LEN:
        raise ValueError('5439 changed outside +0x34..+0x43 (or not at all)')
    return new


def stock_takes(a, written, new, region, run_dir, tmp):
    """The stock started on the fullflash with FW89's EEFULL loads 5439 as FW89 wrote it and goes on
    writing its own records."""
    at, size = region
    flash = Path(tmp) / 'stock.bin'
    data = bytearray(a.base.resolve().read_bytes())
    data[at:at + size] = written[at:at + size]
    flash.write_bytes(data)
    name = f'{a.name}-stock'
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--rw'])
    try:
        emu.phone_sleep(name, STOCK_S)
        dump = Path(tmp) / 'ram.bin'
        emu.monitor(name, f'pmemsave 0x{RAM_AT:x} 0x{RAM_SIZE:x} "{dump}"')
        loaded = dump.read_bytes().count(new)
    finally:
        emu_ok('stop', name)
    after = (run_dir.with_name(name) / 'flash.bin').read_bytes()[at:at + size]
    shutil.rmtree(run_dir.with_name(name), ignore_errors=True)
    if not loaded:
        raise ValueError("the stock's RAM doesn't hold 5439 as FW89 wrote it")
    if after == written[at:at + size]:
        raise ValueError('the stock wrote no record of its own to EEFULL')
    if learning(after)[0] != new:
        raise ValueError("the stock changed FW89's 5439")
    print(f"{a.board}: the stock started on it, loaded FW89's 5439 and wrote its own records after it")


def main_learn(a):
    b = a.board
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', b, '--debug'])
    out = ROOT / f'build/{b}-debug'
    fmap = out / 'gen/flashmap.json'
    regs = regions(out)
    run_dir = ROOT / 'build/run' / a.name
    at, size = regs['EEFULL']
    with tempfile.TemporaryDirectory(prefix='eefull-', dir=ROOT / 'build') as tmp:
        dest = Path(tmp) / 'flash.bin'
        run([FW89IMG, 'build-flash', '--flashmap', fmap, '--base', a.base.resolve(),
             '--image', out / f'fw89-{b}.img', '--out', dest] + data_image.args(b, fmap))
        before = dest.read_bytes()
        was = learning(before[at:at + size])[0]
        try:
            run(EMU + ['start', a.name, '--device', f'siemens-{b}', '--flash', dest, '--serial',
                       '--rw'])
            p = Phone(a.name, b)
            count = wait_camp(p)
            if count != was[LEARN_AT + 1]:
                raise ValueError(f'camp line count {count}, EEFULL 5439 says {was[LEARN_AT + 1]}')
            if not emu_ok('serial', a.name, '--send', 'fw89 telephony afc learn\\r',
                          '--expect', 'telephony: afc learn 0', '--timeout', 30):
                raise ValueError(f'fw89 telephony afc learn refused, see {p.log}')
            if not p.wait(LEARN_SAVED, 0, 60):
                why = LEARN_FAILED.search(p.log.read_bytes())
                raise ValueError(f'no save line ({why[0].decode() if why else "no failure line"})')
            saved = int(LEARN_SAVED.search(p.log.read_bytes())[1])
            print(f'{b}: a learning sample saved into EEFULL 5439 +0x34, count {count} -> {saved}')
        finally:
            emu_ok('stop', a.name)
        written = Path(tmp) / 'written.bin'
        shutil.copyfile(run_dir / 'flash.bin', written)
        check = check_flash_sg if b == 's75' else check_flash_nsg
        now = check(before, written.read_bytes(), regs)
        if now[LEARN_AT + 1] != saved:
            raise ValueError(f'EEFULL 5439 count reads {now[LEARN_AT + 1]}, the log says {saved}')
        print(f'{b}: flash: BCORE, EELITE kept; EEFULL only 5439\'s data, its entry and the old '
              'state word changed, 5439 differs only in +0x34..+0x43')
        try:
            run(EMU + ['start', a.name, '--device', f'siemens-{b}', '--flash', written,
                       '--serial', '--rw'])
            p = Phone(a.name, b)
            count = wait_camp(p)
            if count != saved:
                raise ValueError(f'second start loads count {count}, not the saved {saved}')
            if LEARN_FAILED.search(p.log.read_bytes()):
                raise ValueError('a save failed on the second start')
            print(f'{b}: second start loads count {count} from EEFULL 5439')
        finally:
            emu_ok('stop', a.name)
        stock_takes(a, written.read_bytes(), now, regs['EEFULL'], run_dir, tmp)
    shutil.rmtree(run_dir, ignore_errors=True)
    print('PASS eefull')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', default='e71', choices=['e71', 'el71', 's75', 'c81'])
    parser.add_argument('--name', default=None)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--base', type=Path)
    a = parser.parse_args()
    a.base = a.base or (Path(os.environ[f'FW89_FULLFLASH_{a.board.upper()}'])
                        if os.getenv(f'FW89_FULLFLASH_{a.board.upper()}') else None)
    if not a.base:
        parser.error(f'set FW89_FULLFLASH_{a.board.upper()} or --base')
    a.name = a.name or ('eefull' if a.board == 'e71' else f'eefull-{a.board}')
    if a.board != 'e71':
        return main_learn(a)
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
