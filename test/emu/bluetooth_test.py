#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Toggle EL71 Bluetooth from Settings and check discovery in both directions.

CHECK_BOARDS=el71 CHECK_TESTS=bluetooth scripts/check.sh emu
See tools/emu/bt_peer.py for btvirt. No physical Bluetooth interface is used.
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from PIL import Image

from uidemo import EMU, FW89IMG, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
from bt_peer import inquire, peer  # noqa: E402


def check_screen(phone, state, label=None):
    # Ignore the clock and signal. Inspect every row, including the local and
    # remote addresses, the peer name, the selected action and the softkeys.
    out = phone.log.parent / f'bluetooth-{label or state}.png'
    with Image.open(ROOT / f'test/emu/el71/goldens/bluetooth-{state}.png') as golden:
        expected = golden.tobytes()
    deadline = time.monotonic() + 45
    while True:
        if not emu_ok('shot', phone.name, out):
            raise RuntimeError('screenshot failed')
        with Image.open(out) as screen:
            if screen.size == (240, 320) and screen.crop((0, 20, 240, 320)).convert('RGB').tobytes() == expected:
                return
        if time.monotonic() >= deadline:
            raise RuntimeError(f'expected {state}, see {out}')
        time.sleep(.25)


def walk(phone, path, addr):
    if not phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 90):
        raise RuntimeError(f'UI did not start, see {phone.log}')
    if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
            re.compile(rb'input: END released'), 0, 60):
        raise RuntimeError('power key not released')
    if err := phone.command('test-cfg trace=1 hold=1 noanim=1 lang=en theme=dark'):
        raise RuntimeError(err)

    def keys(*sequence):
        for key in sequence:
            if err := phone.key(key):
                raise RuntimeError(err)
        if phone.path != 'settings/bluetooth':
            raise RuntimeError(f'expected Bluetooth settings, saw {phone.path}')

    # Settings is last in the debug menu, Bluetooth is last in Settings.
    keys('center', 'up', 'center', 'up', 'center')
    check_screen(phone, 'off')
    only_peer = {(addr, 'FW89-peer')}
    both = only_peer | {('00:aa:01:01:00:42', 'FW89 EL71')}

    def visible(expected):
        seen = set(inquire(path))
        print(f'bluetooth: visible {sorted(seen)}')
        if seen != expected:
            raise RuntimeError(f'expected {sorted(expected)}, saw {sorted(seen)}')

    visible(only_peer)
    keys('center')
    check_screen(phone, 'on')
    keys('down', 'center')
    check_screen(phone, 'found')
    visible(both)
    keys('up', 'center')
    check_screen(phone, 'off', 'disabled')
    visible(only_peer)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['el71'], default='el71')
    parser.add_argument('--name', default='bluetooth-el71')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--flash', type=Path, help='prebuilt EL71 debug emulator flash')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='fw89-bt-') as tmp:
        flash = args.flash
        if not flash:
            base = os.environ.get('FW89_FULLFLASH_EL71')
            if not base:
                parser.error('set FW89_FULLFLASH_EL71 or pass --flash')
            out = ROOT / 'build/el71-debug'
            if not args.no_build:
                run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', 'el71', '--debug'])
            flash = Path(tmp) / 'flash.bin'
            run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json',
                 '--base', base, '--image', out / 'fw89-el71.img', '--out', flash])
        with peer(Path(tmp) / 'network') as (path, addr):
            run(EMU + ['start', args.name, '--device', 'siemens-el71', '--flash', flash.resolve(),
                       '--serial', '--bt-socket', path])
            try:
                walk(Phone(args.name, args.board), path, addr)
            finally:
                emu_ok('stop', args.name)
    print('PASS EL71 Bluetooth Settings, remote name, reverse discovery and power-off')


if __name__ == '__main__':
    try:
        main()
    except (OSError, EOFError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL bluetooth: {exc}')
