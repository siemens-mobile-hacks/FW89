#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check App store navigation and the saved address across a restart, offline."""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

from settings_test import restart
from uidemo import Phone, boot_screen_gone, emu_ok

ROOT = Path(__file__).resolve().parents[2]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]


def walk(name, board):
    if not emu_ok('wait', name, '--serial', 'fw89_main: bus OK', '--timeout', 90):
        return 'boot failed'
    phone = Phone(name, board)
    if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
            re.compile(rb'input: END released\r?\n'), 0, timeout=60):
        return 'END not released'
    if not boot_screen_gone(name):
        return 'boot screen stayed up'
    if err := phone.command('test-cfg trace=1 noanim=1 hold=1 lang=en theme=dark'):
        return err

    def steps(*keys):
        for key, path in keys:
            if err := phone.key(key):
                return err
            if phone.path != path:
                return f'{key}: expected {path}, got {phone.path}'
        return None

    def saved(pattern):
        return emu_ok('serial', name, '--send', r'cat /data/fw89var/settings/app-market\r',
                      '--expect', pattern, '--timeout', 15)

    home = 'market/market'
    settings = 'market/market-settings'
    editor = 'market/editor'
    launch = [('center', 'menu'), ('6', home)]
    edit = [('center', settings), ('center', editor)]
    if err := steps(*launch, ('down', home), ('down', home), ('center', 'market/market-search'),
                    ('soft_right', home), ('down', home), ('center', 'market/market-updates'),
                    ('soft_right', home), ('down', home), ('center', 'market/market+dialog'), ('soft_left', editor),
                    ('soft_right', home),
                    ('down', home), *edit, ('2:long', editor), ('center', settings)):
        return err
    if not saved(r'https://fw89\.siepatch\.dev2'):
        return 'the custom address was not saved'

    failures = []
    if not restart(phone, failures, 'store'):
        return failures[0]
    # Append to the address read by the new instance of the app.
    if err := steps(*launch, *[('down', home)] * 5, *edit, ('3:long', editor), ('center', settings)):
        return err
    if not saved(r'https://fw89\.siepatch\.dev23'):
        return 'the Store did not reload the custom address after a restart'
    if err := steps(('down', settings), ('center', settings)):
        return err
    if not saved(r'FWST\x01\x00\x01\x00\x00\x00'):
        return 'the Store did not clear the custom address'
    return steps(('soft_right', home), ('soft_right', 'menu'))


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--board', choices=['el71', 's75', 'c81'], required=True)
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    name = a.name or f'market-{a.board}'
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: no fullflash')
        return 77
    args = ['--board', a.board]
    if not a.no_build:
        subprocess.run(FW89 + ['build', *args], check=True, cwd=ROOT)
    flash = ROOT / 'build' / a.board / f'{name}-market.bin'
    subprocess.run(FW89 + ['flash', *args, '--base', base, '--no-samples', '--out', str(flash)],
                   check=True, cwd=ROOT, stdout=subprocess.DEVNULL)
    if not emu_ok('start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'):
        return 1
    try:
        err = walk(name, a.board)
    finally:
        emu_ok('stop', name)
    print(f'FAIL {a.board}: {err}' if err else f'PASS {a.board}: App store')
    return int(bool(err))


if __name__ == '__main__':
    sys.exit(main())
