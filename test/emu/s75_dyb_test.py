#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Boot the installed S75 image with stock volumes and every Spansion sector protected, then
uninstall and install a package: each sector of the apps area is unprotected only around its own
write."""
import argparse
import json
import os
from pathlib import Path
import re
import sys

import data_image
from board_detect_test import log_of, wait
from ramboot_test import DYB_WRITE, s75_dyb_sectors
from uidemo import EMU, ROOT, emu_ok, run


def walk(node):
    if isinstance(node, dict):
        yield node
        node = node.values()
    if isinstance(node, (list, type({}.values()))):
        for child in node:
            yield from walk(child)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=['s75'], required=True)
    p.add_argument('--name', default='s75-dyb')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', 's75', '--debug'])
    out = ROOT / 'build/s75-debug'
    fm = json.loads((out / 'gen/flashmap.json').read_text())
    ffs = [(v['name'], v['start'] - fm['flash']['base'], v['size']) for v in fm['stock_ffs']]
    expected = set(s75_dyb_sectors(ffs))
    # The installed image starts at 0008. Preserve the stock FFS instead of formatting it.
    flash = out / f'{a.name}-stock.bin'
    image = (out / 'fw89-s75.img').read_bytes()
    data = bytearray(Path(os.environ['FW89_FULLFLASH_S75']).read_bytes())
    data[0x80000:0x80000 + len(image)] = image
    flash.write_bytes(data)
    data_image.install_default_packages('s75', flash, out / 'gen/flashmap.json')
    apps = next(p for p in walk(fm) if p.get('kind') == 'apps')
    app_sectors = range(apps['start'] - fm['flash']['base'],
                        apps['start'] - fm['flash']['base'] + apps['size'], 0x20000)
    run(EMU + ['start', a.name, '--device', 'siemens-s75+spansion-dyb', '--flash', flash,
               '--serial', '--trace', 'FLASH*'])
    try:
        if not wait(a.name, re.compile(rb'fw89_main: ui 0'), 100):
            sys.exit('FAIL: S75 did not reach the UI')
        for command, pattern in [('fw89 logs flush', r'logs: flush 0'),
                                 ('cat /data/fw89var/logs/dmesg.log', r'FW89 \S+ board=s75'),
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
    actual, app_writes, opened = [], 0, None
    with log.with_name('trace.log').open(errors='replace') as trace:
        for line in trace:
            if '[FLASH' not in line:
                continue
            m = DYB_WRITE.search(line.rstrip())
            if m:
                sector, clear = int(m[3], 16), m[4] == 'unprotected'
                if sector in app_sectors:
                    if opened != (None if clear else sector):
                        sys.exit(f'FAIL: {line.strip()} with {opened} open')
                    opened = sector if clear else None
                    app_writes += clear
                elif clear and opened is None:
                    actual.append(sector)
                else:
                    sys.exit(f'FAIL: {line.strip()}')
            elif re.search(r'PPB|lock register|DYB [0-9A-F]{8}|invalid DYB| ignored', line):
                sys.exit(f'FAIL: {line.strip()}')
    if set(actual) != expected or len(actual) != len(expected):
        sys.exit(f'FAIL: {len(actual)} DYB clears, unexpected {set(actual) - expected}, '
                 f'missing {expected - set(actual)}')
    if opened is not None or not app_writes:
        sys.exit(f'FAIL: {app_writes} apps area writes, {opened} left unprotected')
    print(f'PASS: {len(actual)} stock sectors, writable mounts, dmesg.log read back, a package '
          f'reinstalled in {app_writes} writes, each sector protected again')


if __name__ == '__main__':
    main()
