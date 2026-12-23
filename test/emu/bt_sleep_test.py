#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The SCCU sleep with Bluetooth on (doc/hw/bluetooth.md, "Controller sleep"), for one board.

GSM off, no accessory, the screen dark:
  1. off: the share of the phone's time in the SCCU sleep with Bluetooth off.
  2. on: the same with Bluetooth ready and idle, at least SCCU_PCT %, not more than SLACK_PCT
     points below "off".
  3. page: another controller connects while the phone sleeps. The phone wakes, reads the
     request whole and answers it; the peer gets its connection.
  4. again: idle after the link ended, the phone sleeps as in 2.
The instance is always stopped.

  test/emu/bt_sleep_test.py --board el71|e71|s75|s68 [--name N] [--no-build] [--measure-only]
                            [--only-off | --only-on]
"""
import argparse
import os
import re
import sys
import tempfile
import threading
import time
from pathlib import Path

from sccu_off_test import sleeping
from sccu_sleep_test import Console, EMU, FW89, ROOT, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
from bt_peer import command, controller, event, peer  # noqa: E402

SOAK_S = 15
SCCU_PCT = 50
SLACK_PCT = 10


def residency(c, label):
    if not c.send('fw89 cpu-info reset', 'cpu-info: reset'):
        return None
    time.sleep(SOAK_S)  # emu.phone_sleep() counts the STM, which stops in the sleep; cpu-info has the time
    info = c.cpu()
    text = c.send('fw89 sleep', r'sleep: os_limit[^\r\n]*\r?\n') or ''
    print('\n'.join(ln for ln in text.splitlines() if ln.startswith('sleep: ')), flush=True)
    if not info:
        return None
    print(f'{label}: sccu={info["pct"]}% of {info["ms"]} ms', flush=True)
    return info['pct']


def page(path, addr, result):
    try:
        with controller(path) as sock:
            sock.settimeout(20)
            command(sock, 0x0405, addr + bytes.fromhex('18cc 01 00 0000 01'))
            while True:
                code, data = event(sock)
                if code == 3:  # Connection Complete
                    result.append(data[0])
                    if data[0] == 0:
                        command(sock, 0x0406, data[1:3] + b'\x13')
                        while event(sock)[0] != 5:  # Disconnection Complete
                            pass
                    return
    except (OSError, ValueError, EOFError) as exc:
        result.append(exc)


def check(a):
    name = a.name or f'bt-sleep-{a.board}'
    base = os.environ[f'FW89_FULLFLASH_{a.board.upper()}']
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    with tempfile.TemporaryDirectory(prefix='bt-sleep-') as tmp:
        flash = Path(tmp) / 'flash.bin'
        run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--no-samples', '--out', flash])
        with peer(Path(tmp) / 'net') as (path, _):
            run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
                       '--accessory', 'none', '--bt-socket', path])
            try:
                return phases(a, Console(name), path)
            finally:
                emu_ok('stop', name)


def phases(a, c, path):
    if not emu_ok('wait', c.name, '--serial', 'fw89_main: ui 0', '--timeout', 120):
        return 'boot'
    if not c.send('fw89 radio off', 'radio: off 0'):
        return 'radio off'
    if not c.send('fw89 powerd set backlight 5', 'powerd: set'):
        return 'backlight'
    if not emu_ok('wait', c.name, '--serial', 'powerd: screen off', '--timeout', 120):
        return 'screen off'
    off = None if a.only_on else residency(c, 'off')
    if a.only_off:
        return None
    text = c.send('fw89 bt on', r'bt: (OK|FAIL)[^\r\n]*\r?\n', 40) or ''
    ready = re.search(r'bdaddr=([0-9A-F:]{17})', text)
    if not ready:
        return f'Bluetooth: {text}'
    on = residency(c, 'on')
    if a.measure_only:
        return None
    if off is None or on is None or on < SCCU_PCT or on < off - SLACK_PCT:
        return f'sccu {off} % without Bluetooth, {on} % with it'

    addr, result = bytes.fromhex(ready[1].replace(':', ''))[::-1], []
    start = c.log.stat().st_size
    if not sleeping(c.name):
        return 'awake before the page'
    caller = threading.Thread(target=page, args=(path, addr, result))
    caller.start()
    caller.join(30)
    log = c.log.read_bytes()[start:]
    if result != [0] or b'not an H4' in log or b'bt: dump' in log:
        return f'page: {result} {log.decode(errors="replace")}'
    print('page: connected')
    for _ in range(40):
        if 'link disconnected' in (c.send('fw89 bt status', r'bt: OK') or ''):
            break
        time.sleep(0.5)
    else:
        return 'the link never ended'
    # The request lit the screen.
    start = c.log.stat().st_size
    for _ in range(60):
        if sleeping(c.name) and b'powerd: screen off' in c.log.read_bytes()[start:]:
            break
        time.sleep(0.5)
    again = residency(c, 'again')
    if again is None or again < SCCU_PCT:
        return f'sccu {again} % after a link'
    return None


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', required=True)
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--measure-only', action='store_true', help='print phases 1 and 2, judge nothing')
    parser.add_argument('--only-off', action='store_true', help='stop after phase 1')
    parser.add_argument('--only-on', action='store_true', help='phase 2 without 1 (with --measure-only)')
    args = parser.parse_args()
    failure = check(args)
    print(f'FAIL {args.board}: {failure}' if failure else f'PASS {args.board}: sleep with Bluetooth on')
    sys.exit(bool(failure))
