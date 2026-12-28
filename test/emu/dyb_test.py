#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Boot the image on an S75's or C81's flash with the stock volumes and every Spansion sector protected, then
uninstall and install a package: each sector of the apps area and of EXIT, the crash log, is
unprotected only around its own write, and the kept regions are never written."""
import argparse
import json
import os
from pathlib import Path
import re
import sys

import data_image
from board_detect_test import log_of, wait
from ramboot_test import DYB_WRITE, amd_sector, dyb_sectors
from uidemo import EMU, ROOT, emu_ok, run


WRITE = re.compile(r'(?:program word [0-9A-F]+ to|write to buffer at page|erase sector) ([0-9A-F]{8})')


def check_trace(lines, fm, expected, apps_end):
    """The flash's own account of its protection bits and writes: the writes to the apps area (to
    APPS_END, the phone's own word) and to EXIT."""
    base = fm['flash']['base']
    regions = {r['name']: range(r['start'] - base, r['start'] - base + r['size'])
               for r in fm['flash']['region']}
    kept = [regions[r['name']] for r in fm['flash']['region'] if r['kind'] == 'kept']
    apps = next(regions[r['name']] for r in fm['flash']['region'] if r['kind'] == 'apps')
    apps = range(apps.start, apps_end - base)
    guarded = {'apps': apps, 'EXIT': regions['EXIT']}
    actual, writes, opened = [], dict.fromkeys(guarded, 0), None
    for line in lines:
        if '[FLASH' not in line:
            continue
        m = DYB_WRITE.search(line.rstrip())
        if m:
            sector, clear = int(m[3], 16), m[4] == 'unprotected'
            area = next((n for n, r in guarded.items() if sector in r), None)
            if sector != amd_sector(sector):
                sys.exit(f'FAIL: {line.strip()}: no sector starts there')
            if area:
                if opened != (None if clear else sector):
                    sys.exit(f'FAIL: {line.strip()} with {opened} open')
                opened = sector if clear else None
                writes[area] += clear
            elif clear and opened is None:
                actual.append(sector)
            else:
                sys.exit(f'FAIL: {line.strip()}')
        elif re.search(r'PPB|lock register|DYB [0-9A-F]{8}|invalid DYB| ignored', line):
            sys.exit(f'FAIL: {line.strip()}')
        elif m := WRITE.search(line):
            at = int(m[1], 16)
            if any(at in r for r in kept):
                sys.exit(f'FAIL: {line.strip()} in a kept region')
            for r in guarded.values():
                if at in r and amd_sector(at) != opened:
                    sys.exit(f'FAIL: {line.strip()} with {opened} open')
    if set(actual) != expected or len(actual) != len(expected):
        sys.exit(f'FAIL: {len(actual)} DYB clears, unexpected {set(actual) - expected}, '
                 f'missing {expected - set(actual)}')
    if opened is not None or not all(writes.values()):
        sys.exit(f'FAIL: writes {writes}, {opened} left unprotected')
    return actual, writes


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=['s75', 'c81'], required=True)
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    a.name = a.name or f'dyb-{a.board}'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    out = ROOT / f'build/{a.board}-debug'
    fm = json.loads((out / 'gen/flashmap.json').read_text())
    ffs = [(v['name'], v['start'] - fm['flash']['base'], v['size']) for v in fm['stock_ffs']]
    expected = set(dyb_sectors(ffs))
    # The installed image starts at 0008. Preserve the stock FFS instead of formatting it.
    flash = out / f'{a.name}-stock.bin'
    image = (out / f'fw89-{a.board}.img').read_bytes()
    data = bytearray(Path(os.environ[f'FW89_FULLFLASH_{a.board.upper()}']).read_bytes())
    data[0x80000:0x80000 + len(image)] = image
    flash.write_bytes(data)
    data_image.install_default_packages(a.board, flash, out / 'gen/flashmap.json')
    run(EMU + ['start', a.name, '--device', f'siemens-{a.board}+spansion-dyb', '--flash', flash,
               '--serial', '--trace', 'FLASH*'])
    try:
        if not wait(a.name, re.compile(rb'fw89_main: ui 0'), 100):
            sys.exit('FAIL: the UI did not start')
        for command, pattern in [('fw89 logs flush', r'logs: flush 0'),
                                 ('cat /data/fw89var/logs/dmesg.log', rf'FW89 \S+ board={a.board}'),
                                 ('cp /app/bin/calculator.elf /data/calculator.elf; echo rc=$?',
                                  r'rc=0'),
                                 ('fw89 terminal mirror', r'terminal: OK'),
                                 ('fw89 terminal type uninstall calculator',
                                  r'terminal\| calculator uninstalled'),
                                 ('fw89 terminal type install /data/calculator.elf',
                                  r'terminal\| calculator installed')]:
            if not emu_ok('serial', a.name, '--send', command + r'\r',
                          '--expect', pattern, '--timeout', 60):
                sys.exit(f'FAIL: {command}')
    finally:
        emu_ok('stop', a.name)
    log = log_of(a.name)
    text = log.read_text(errors='replace')
    if 'left unprotected' in text or 'block locked' in text:
        sys.exit('FAIL: apps area protection')
    if 'READ-WRITE' not in text or 'read-only' in text or 'read only' in text:
        sys.exit('FAIL: stock mount modes')
    for name, start, size in ffs:
        count = sum(start <= addr < start + size for addr in expected)
        if f'data: {name} cleared and verified {count} DYBs' not in text:
            sys.exit(f'FAIL: {name} expected {count} verified sectors')
    area = re.search(r'data: apps area up to 0x([0-9a-f]+)', text)
    if not area:
        sys.exit('FAIL: the phone names no apps area')
    with log.with_name('trace.log').open(errors='replace') as trace:
        actual, writes = check_trace(trace, fm, expected, int(area[1], 16))
    print(f'PASS: {len(actual)} stock sectors, writable mounts, dmesg.log read back, a package '
          f'reinstalled in {writes["apps"]} writes, {writes["EXIT"]} to the crash log, each sector '
          f'protected again')


if __name__ == '__main__':
    main()
