#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Toggle Bluetooth from Settings and check discovery in both directions.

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

from bt_sleep_test import SCCU_PCT, residency
from sccu_sleep_test import Console
from uidemo import EMU, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
from bluemoon_peer import SGOLD, make_flash, start_args  # noqa: E402
from bt_nap import BODY  # noqa: E402
from bt_peer import inquire, peer  # noqa: E402
import emu  # noqa: E402


UPDATE = False  # --update-goldens


def check_screen(phone, state, label=None):
    # Ignore the clock and signal. Inspect every row, including the local and
    # remote addresses, the peer name, the selected action and the softkeys.
    out = phone.log.parent / f'bluetooth-{label or state}.png'
    if phone.board != 'el71' or state in ('found', 'on', 'rejected'):
        if state == 'found':
            assert phone.wait(re.compile(rb'bluetooth: inquiry found 1'), 0, 45)
        radio = 'off' if state == 'off' else 'ready'
        if state == 'found' and not label:
            radio = 'scanning'
        link = {'rejected': 'error', 'connected': 'connected'}.get(state, 'disconnected')
        target = f'bt: state {radio} error 0 link {link} '.encode()
        deadline = emu.PhoneDeadline(phone.name, 45)
        while not deadline.expired():
            start = phone.size()
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', 'bt: state ', '--timeout', 15)
            if target in phone.log.read_bytes()[start:]:
                break
            emu.phone_sleep(phone.name, .5)
        else:
            raise RuntimeError(f'expected {state}')
        emu.phone_sleep(phone.name, 1)
        assert emu_ok('shot', phone.name, out)
        with Image.open(out) as screen:
            assert screen.size == ((240, 320) if phone.board in ('el71', 'e71') else (132, 176))
        return
    # The connected screen now shows the peer name and two addresses.
    # Keep Disconnect pixel-exact, excluding the scrollbar.
    region = (0, 77, 230, 126) if state == 'connected' else (0, 0, 240, 300)
    saved = ROOT / f'test/emu/el71/goldens/bluetooth-{state}.png'
    if UPDATE:
        emu.phone_sleep(phone.name, 5)
        assert emu_ok('shot', phone.name, out)
        with Image.open(out) as screen:
            screen.crop((0, 20, 240, 320)).convert('RGB').save(saved)
        return
    with Image.open(saved) as golden:
        expected = golden.crop(region).tobytes()
    deadline = emu.PhoneDeadline(phone.name, 45)
    while True:
        if not emu_ok('shot', phone.name, out):
            raise RuntimeError('screenshot failed')
        with Image.open(out) as screen:
            x, y, right, bottom = region
            actual = screen.crop((x, y + 20, right, bottom + 20)).convert('RGB')
            if screen.size == (240, 320) and actual.tobytes() == expected:
                return
        if deadline.expired():
            raise RuntimeError(f'expected {state}, see {out}')
        time.sleep(.25)


def network(phone, connected):
    if connected:
        assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                      '--expect', 'bt: local=192.168.44.2 peer=- gateway=192.168.44.1')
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
    """Settings stops it in the background, for 2 s at most."""
    for _ in range(3):
        start = phone.size()
        if not emu_ok('serial', phone.name, '--send', r'nsh ps\rfw89 net status\r',
                      '--expect', 'net: OK', '--timeout', 15):
            raise RuntimeError('task list failed')
        lines = phone.log.read_bytes()[start:]
        if b'PID' in lines and b'dropbear' not in lines:
            return
        emu_ok('wait', phone.name, '--seconds', 1)
    raise RuntimeError('expected SSH server to stop')


def browse(phone):
    start = phone.size()
    if not emu_ok('serial', phone.name, '--send', r'fw89 app-open agave http://fw89.test/\r',
                  '--expect', 'app-open: OK', '--timeout', 15):
        raise RuntimeError('could not start Agave')
    result = phone.wait(re.compile(rb'agave: (?:response|failed) (?!0 )[^\r\n]+\r?\n'), start, 60)
    if not result or f'response 200 bytes={len(BODY)}' != result.group().decode()[7:].strip():
        raise RuntimeError(f'PAN HTTP request failed: {result and result.group()}')
    print('bluetooth:', result.group().decode().strip())
    if not phone.wait(re.compile(rb'agave: paint '), result.end()):
        raise RuntimeError('Agave did not paint the page')


def services(phone):
    """The time server and the app store ask over the PAN. The peer's clock is a day ahead, and it
    refuses the store's connection."""
    def do(*steps):
        for step in steps:
            if err := phone.command(step) if step.startswith('app-open') else phone.key(step):
                raise RuntimeError(err)

    start = phone.size()
    do('app-open settings page:time', 'up', 'center')
    if not phone.wait(re.compile(rb'clock: set by the time server, moved -?\d+ ms: 0'), start, 40):
        raise RuntimeError('no time from the network')
    do('end', 'app-open market', 'center')
    if not phone.wait(re.compile(rb'fetch: timeline dns \d+ [^\r\n]*\(err -111\)'), start, 60):
        raise RuntimeError('the app store asked nobody')
    do('end', 'app-open settings page:bluetooth', 'down')
    print('PASS time server and app store over the PAN')


def idle_link(phone):
    """The screen dark and the PAN connected but quiet: the phone sleeps, and the link still works."""
    c = Console(phone.name)
    start = phone.size()
    assert c.send('fw89 radio off', 'radio: off 0')
    if err := phone.command('test-cfg hold=0'):
        raise RuntimeError(err)
    assert c.send('fw89 powerd set backlight 5', 'powerd: set')
    if not phone.wait(re.compile(rb'powerd: screen off'), start, 60):
        raise RuntimeError('the screen stayed on')
    pct = residency(c, 'connected')
    if pct is None or pct < SCCU_PCT:
        raise RuntimeError(f'sccu {pct} % with an idle link')
    if b'bluetooth: sniff status=' not in phone.log.read_bytes():
        raise RuntimeError('no sniff mode asked for')
    if err := phone.command('test-cfg hold=1'):
        raise RuntimeError(err)
    assert c.send('fw89 powerd set backlight 60', 'powerd: set')
    network(phone, True)
    browse(phone)
    print('PASS sleep on an idle link, and the link after it')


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
        if expected and phone.path != expected:
            raise RuntimeError(f'expected {expected}, saw {phone.path}')

    # Settings is last in the debug menu, Bluetooth is first in Settings.
    keys('center', 'hash', 'center')
    check_screen(phone, 'off')
    only_peer = {(addr, 'FW89-peer')}
    both = only_peer | {('00:aa:01:01:00:42', f'FW89 {phone.board.upper()}')}

    def visible(expected):
        seen = set(inquire(path))
        print(f'bluetooth: visible {sorted(seen)}')
        if seen != expected:
            raise RuntimeError(f'expected {sorted(expected)}, saw {sorted(seen)}')

    visible(only_peer)
    keys('center')
    check_screen(phone, 'on')
    keys('down', 'down', 'center', expected='settings/bt-device')
    assert emu_ok('shot', phone.name, phone.log.parent / 'my-device.png')
    keys('center', '2', expected=None)
    assert emu_ok('shot', phone.name, phone.log.parent / 'rename.png')
    keys('center', expected='settings/bt-device')
    emu.phone_sleep(phone.name, 1)
    changed = set(inquire(path))
    assert only_peer < changed and changed != both and len(changed) == 2, changed
    both = changed
    print('PASS rename over HCI')
    keys('soft_right', 'up', 'center')
    check_screen(phone, 'found')
    visible(both)

    def pair(pin):
        start = phone.size()
        keys('center', expected=None)
        assert emu_ok('shot', phone.name, phone.log.parent / 'pair.png')
        keys('soft_left', expected=None)
        assert phone.wait(re.compile(rb'ui: shown bt-incoming'), start)
        keys(*pin, 'center', expected=None)
        return start

    keys('down')
    pair('3509')
    check_screen(phone, 'rejected')
    network(phone, False)
    start = phone.size()
    keys('soft_left', expected=None)
    assert phone.wait(re.compile(rb'ui: shown bt-incoming'), start)
    keys(*'1234', 'center', expected=None)
    assert phone.wait(re.compile(rb'ui: shown settings/bt-device'), start)
    keys('down', 'center', 'down', 'down', 'down', 'center', expected='settings/bt-device')
    assert emu_ok('shot', phone.name, phone.log.parent / 'tether.png')
    keys('center', expected=None)
    check_screen(phone, 'connected')
    network(phone, True)
    keys('down', 'down', 'down', 'center', expected='settings/bt-ssh')
    start = phone.size()
    keys('center', expected='settings/bt-ssh')
    check_ssh(phone, start)
    keys('center', 'soft_right')
    check_ssh_stopped(phone)
    keys('up', 'up', 'up')
    browse(phone)
    if phone.board not in SGOLD:  # they have no deep sleep (doc/sgold-parity.md)
        idle_link(phone)
    services(phone)
    keys('end', expected='home')
    # The menu remembers Settings. Returning to it keeps Disconnect selected.
    keys('center', 'center')
    keys('center')
    check_screen(phone, 'found', 'disconnected')
    network(phone, False)
    keys('down', 'down', 'center', expected='settings/bt-device')
    assert emu_ok('shot', phone.name, phone.log.parent / 'saved-device.png')
    keys('down', 'down', 'center', expected='settings/bt-device')
    assert emu_ok('shot', phone.name, phone.log.parent / 'auto-off.png')
    keys('up', 'up', 'center', expected=None)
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
    global UPDATE
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['el71', 's75', 'c81', 's66'], default='el71')
    parser.add_argument('--name', default='bluetooth-el71')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--flash', type=Path, help='prebuilt debug emulator flash')
    parser.add_argument('--update-goldens', action='store_true',
                        help='save the screens as the EL71 goldens instead of comparing them')
    args = parser.parse_args()
    UPDATE = args.update_goldens
    with tempfile.TemporaryDirectory(prefix='fw89-bt-') as tmp:
        flash = args.flash
        if not flash:
            base = os.environ.get('FW89_FULLFLASH_' + args.board.upper())
            if not base:
                parser.error(f'set FW89_FULLFLASH_{args.board.upper()} or pass --flash')
            if not args.no_build:
                run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', args.board])
            flash = Path(tmp) / 'flash.bin'
            make_flash(args.board, base, flash, apps=['agave.pkg89', 'ssh.pkg89'])
        with peer(Path(tmp) / 'network', nap_pin='1234') as (path, addr):
            with start_args(args.board, args.name, path, tmp) as radio:
                run(EMU + ['start', args.name, '--device', 'siemens-' + args.board, '--flash', flash.resolve(),
                           '--serial', '--accessory', 'none', '--gsm', 'off', *radio])
                try:
                    walk(Phone(args.name, args.board), path, addr)
                finally:
                    emu_ok('stop', args.name)
    print(f'PASS {args.board.upper()} Bluetooth discovery, PIN rejection and retry, PAN DNS/HTTP, disconnect and power-off')


if __name__ == '__main__':
    try:
        main()
    except (OSError, EOFError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL bluetooth: {exc}')
