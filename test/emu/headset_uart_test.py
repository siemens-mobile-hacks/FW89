#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A wired headset takes AC_TX and AC_RX away from the UART, as in each stock (doc/hw/accessory.md
facts 14-16), with nothing played, so that nothing polls the connector. The image on the phone's
own fullflash:

  headset   stereo, mono and (not on the S75) the music cable, each plugged in and out: AC_RX and AC_TX
            released in the stock's order, not sooner than 200 ms after the plug; AC_TX back with the
            UART when it goes.
  console   after each, with the data cable in again, the console answers and has no line of its own
            as input; "fw89 audio lines" knows the cable.

Whether a real phone hears itself can't be seen here: the emulator's connector passes levels, not
characters.

  test/emu/headset_uart_test.py --board el71|s75 [--name N] [--no-build]
"""
import argparse
import os
from pathlib import Path
import re
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(Path(__file__).resolve().parent), str(ROOT / 'tools/emu'), str(ROOT / 'tools/re')]
import emu  # noqa: E402
import logs_test as logs  # noqa: E402
import stock_accessory as sa  # noqa: E402

RX, TX = 0xF4300020 + 4 * sa.RX, 0xF4300020 + 4 * sa.TX
RELEASED = [(RX, 0x8100), (TX, 0x100)]
UART_TX = 0x10


def plug(phone, trace, accessory, *, wait_tx=False):
    """The writes to AC_RX and AC_TX after the plug, and when the plug was, on the trace's clock."""
    before = trace.stat().st_size
    logs.run(logs.EMU + ['mon', phone.name, f'qom-set /machine/peripheral/IO_CONNECTOR accessory {accessory}'])
    emu.phone_sleep(phone.name, 1.5)
    # Both release and restore end with AC_TX. Let the trace catch up before the next plug.
    deadline = emu.PhoneDeadline(phone.name, 5)
    with trace.open(errors='replace') as f:
        while True:
            f.seek(before)
            writes = sa.writes_of(f.read().rpartition('\n')[0])
            if not wait_tx or any(a == TX for _, a, _ in writes) or deadline.expired():
                break
            time.sleep(0.1)
    return [w for w in writes if w[1] in (RX, TX)], next((t for t, a, _ in writes if a in sa.EDGE_OF), None)


def check(a, base):
    name, out = a.name, ROOT / 'build' / a.board
    flash, trace = out / f'flash-{name}.bin', ROOT / 'build/run' / name / 'trace.log'
    if not a.no_build:
        logs.run(logs.FW89 + ['build', '--board', a.board])
    logs.run(logs.FW89 + ['flash', '--board', a.board, '--base', base, '--out', flash])
    phone, failures = logs.Phone(name), []
    try:
        logs.run(logs.EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
                             '--rw', '--trace-io', 'GPIO,CAPCOM0,CAPCOM1', '--trace-time'])
        if not logs.emu_ok('wait', name, '--serial', logs.READY, '--timeout', 180):
            return ['no start']
        emu.phone_sleep(name, 10)
        for headset in ['headset-stereo', 'headset-mono', *(['music-cable'] if a.board != 's75' else [])]:
            plug(phone, trace, 'none')
            writes, edge = plug(phone, trace, headset, wait_tx=True)
            if [w[1:] for w in writes[:2]] != RELEASED or len(writes) != 2:
                failures.append(f'{headset}: AC_RX and AC_TX got {[f"{w[1]:X}={w[2]:X}" for w in writes]}')
            elif edge is None or writes[0][0] - edge < sa.SETTLE_S:
                failures.append(f'{headset}: released {writes[0][0] - (edge or 0):.3f} s after the plug')
            else:
                print(f'headset: {headset}: AC_RX and AC_TX released {writes[0][0] - edge:.3f} s after the '
                      'plug', flush=True)
            writes, _ = plug(phone, trace, 'none', wait_tx=True)
            if [w[2] & 0xFF for w in writes if w[1] == TX] != [UART_TX]:
                failures.append(f'{headset} out: AC_TX got {[f"{w[2]:X}" for w in writes if w[1] == TX]}')
            start = phone.size()
            plug(phone, trace, 'data-cable')
            if not phone.send('fw89 audio lines', r'audio: lines rx=1 .*kind=2'):
                failures.append(f'{headset}: the console does not answer afterwards')
            if echo := re.search(r'[^\n]*(?:not found|unknown command)[^\n]*', phone.text(start)):
                failures.append(f'{headset}: the console heard {echo.group(0)!r}')
        if not failures:
            print('console: answers after each', flush=True)
    finally:
        logs.emu_ok('stop', name)
        flash.unlink(missing_ok=True)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 'e71', 's68', 'c81'])
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    a.name = a.name or f'headset-uart-{a.board}'
    base = os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'headset_uart_test: set FW89_FULLFLASH_{a.board.upper()}')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {f}')
    if not failures:
        print(f'PASS headset-uart ({a.board})')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
