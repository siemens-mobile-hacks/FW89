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

from uidemo import EMU, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
from bt_nap import BODY  # noqa: E402
from bt_peer import inquire, peer  # noqa: E402
import emu  # noqa: E402


def check_screen(phone, state, label=None):
    # Ignore the clock and signal. Inspect every row, including the local and
    # remote addresses, the peer name, the selected action and the softkeys.
    out = phone.log.parent / f'bluetooth-{label or state}.png'
    with Image.open(ROOT / f'test/emu/el71/goldens/bluetooth-{state}.png') as golden:
        expected = golden.tobytes()
    deadline = emu.PhoneDeadline(phone.name, 45)
    while True:
        if not emu_ok('shot', phone.name, out):
            raise RuntimeError('screenshot failed')
        with Image.open(out) as screen:
            if screen.size == (240, 320) and screen.crop((0, 20, 240, 320)).convert('RGB').tobytes() == expected:
                return
        if deadline.expired():
            raise RuntimeError(f'expected {state}, see {out}')
        time.sleep(.25)


def network(phone, connected):
    start = phone.size()
    if not emu_ok('serial', phone.name, '--send', r'fw89 net status\r', '--expect', 'net: OK',
                  '--timeout', 15):
        raise RuntimeError('net status failed')
    lines = phone.log.read_bytes()[start:].decode(errors='replace')
    print('bluetooth:', [line for line in lines.splitlines() if line.startswith('net:')])
    if not connected and 'via 192.168.44.1' in lines:
        raise RuntimeError('PAN route still active after disconnect')
    for value in ('net: if bnep0 192.168.44.2/24 RUNNING', 'net: dns 192.168.44.1'):
        if (value in lines) != connected:
            raise RuntimeError(f'unexpected IP configuration for connected={connected}: {value}')


def check_ssh(phone, start):
    if not phone.wait(re.compile(rb'dropbear: listening on port 192\.168\.44\.2:2222\r?\n'), start, 45):
        raise RuntimeError('SSH listener did not start on PAN')
    print('bluetooth: SSH listening on PAN')


def check_ssh_stopped(phone):
    start = phone.size()
    if not emu_ok('serial', phone.name, '--send', r'nsh ps\rfw89 net status\r',
                  '--expect', 'net: OK', '--timeout', 15):
        raise RuntimeError('task list failed')
    lines = phone.log.read_bytes()[start:]
    if b'PID' not in lines or b'dropbear' in lines:
        raise RuntimeError('expected SSH server to stop')


def browse(phone):
    start = phone.size()
    if not emu_ok('serial', phone.name, '--send', r'fw89 browser fetch http://fw89.test/\r',
                  '--expect', 'browser: OK', '--timeout', 15):
        raise RuntimeError('could not start the browser')
    result = phone.wait(re.compile(rb'browser: (?:loaded|failed) [^\r\n]+\r?\n'), start, 60)
    if not result or f'status=200 bytes={len(BODY)} '.encode() not in result.group():
        raise RuntimeError(f'PAN HTTP request failed: {result and result.group()}')
    print('bluetooth:', result.group().decode().strip())
    if not phone.wait(re.compile(rb'ui: shown browser/page keys '), result.end()):
        raise RuntimeError('browser did not show page')
    check_screen(phone, 'page')


def walk(phone, path, addr):
    if not phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 90):
        raise RuntimeError(f'UI did not start, see {phone.log}')
    if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
            re.compile(rb'input: END released'), 0, 60):
        raise RuntimeError('power key not released')
    if err := phone.command('test-cfg trace=1 hold=1 noanim=1 lang=en theme=dark'):
        raise RuntimeError(err)

    def keys(*sequence, expected='settings/bluetooth'):
        for key in sequence:
            if err := phone.key(key):
                raise RuntimeError(err)
        if phone.path != expected:
            raise RuntimeError(f'expected {expected}, saw {phone.path}')

    # Settings is last in the debug menu, Bluetooth is last in Settings.
    keys('center', 'hash', 'up', 'center')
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

    keys('down', 'down', 'center', expected='settings/bt-pin')
    keys(*'3509', 'center')
    check_screen(phone, 'rejected')
    network(phone, False)
    keys('center', expected='settings/bt-pin')
    keys(*'1234', 'center')
    check_screen(phone, 'connected')
    network(phone, True)
    keys('up', 'up', 'center', expected='settings/bt-ssh')
    start = phone.size()
    keys('center', expected='settings/bt-ssh')
    check_ssh(phone, start)
    keys('center', 'soft_right')
    check_ssh_stopped(phone)
    keys('down', 'down')
    browse(phone)
    keys('end', expected='home')
    # The menu remembers Settings. Returning to it keeps Disconnect selected.
    keys('center', 'center')
    keys('center')
    check_screen(phone, 'found', 'disconnected')
    network(phone, False)
    keys('down', 'down', 'center', expected='settings/bt-device')
    assert emu_ok('shot', phone.name, phone.log.parent / 'saved-device.png')
    keys('down', 'center', expected='settings/bt-device')
    assert emu_ok('shot', phone.name, phone.log.parent / 'auto-off.png')
    keys('up', 'center')
    check_screen(phone, 'connected', 'reconnected')
    network(phone, True)
    keys('center')
    check_screen(phone, 'found', 'disconnected-again')
    network(phone, False)
    print('PASS manual PAN reconnect on a saved bond with auto-connect disabled')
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
            if not args.no_build:
                run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', 'el71', '--debug'])
            flash = Path(tmp) / 'flash.bin'
            # fw89.py flash: the browser is a default package (D131).
            run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', 'el71', '--debug',
                 '--base', base, '--out', flash])
        with peer(Path(tmp) / 'network', nap_pin='1234') as (path, addr):
            run(EMU + ['start', args.name, '--device', 'siemens-el71', '--flash', flash.resolve(),
                       '--serial', '--gsm', 'off', '--bt-socket', path])
            try:
                walk(Phone(args.name, args.board), path, addr)
            finally:
                emu_ok('stop', args.name)
    print('PASS EL71 Bluetooth discovery, PIN rejection and retry, PAN DNS/HTTP, disconnect and power-off')


if __name__ == '__main__':
    try:
        main()
    except (OSError, EOFError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL bluetooth: {exc}')
