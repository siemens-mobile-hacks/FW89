#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise BRF6150 H4 in both directions, using the guest clock."""

import argparse
import os
import re
import sys
import tempfile
from pathlib import Path

from uidemo import EMU, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
from bt_peer import peer  # noqa: E402


def sweep(phone, rates):
    if not phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 90):
        raise RuntimeError(f'UI did not start, see {phone.log}')

    def command(text):
        start = phone.size()
        if not emu_ok('serial', phone.name, '--send', f'fw89 bt {text}\r',
                      '--expect', r'bt: (OK|FAIL[^\r\n]*)\r?\n', '--timeout', 30):
            raise RuntimeError(f'no answer for {text}')
        reply = phone.log.read_bytes()[start:]
        if b'bt: OK' not in reply or b'bt: FAIL' in reply:
            raise RuntimeError(reply.decode(errors='replace'))
        return reply

    for baud in rates:
        reply = command(f'bench {baud}')
        match = re.search(rb'benchmark baud=(\d+) bytes=(\d+) ms=(\d+)', reply)
        if not match or int(match[1]) != baud or int(match[2]) != 15872 or not int(match[3]):
            raise RuntimeError(reply.decode(errors='replace'))
        print(f'bluetooth: {baud} baud, {int(match[2])} verified bytes in {int(match[3])} ms',
              flush=True)
        command('off')
    if b'baud=1625000' not in command('on'):
        raise RuntimeError('default startup did not reach 1625000')
    command('off')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', default='el71')
    parser.add_argument('--name', default='bt-speed')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--rates', nargs='+', type=int, default=[115200, 921600])
    args = parser.parse_args()
    board = args.board
    fw = [sys.executable, ROOT / 'tools/fw89.py']
    if not args.no_build:
        run(fw + ['build', '--board', board, '--debug'])
    with tempfile.TemporaryDirectory(prefix='bt-speed-') as tmp:
        flash = Path(tmp) / 'flash.bin'
        run(fw + ['flash', '--board', board, '--debug', '--base',
                  os.environ['FW89_FULLFLASH_' + board.upper()], '--out', flash])
        with peer(Path(tmp) / 'net') as (path, _):
            run(EMU + ['start', args.name, '--device', 'siemens-' + board, '--flash', flash,
                       '--serial', '--gsm', 'off', '--bt-socket', path])
            try:
                sweep(Phone(args.name, board), args.rates)
            finally:
                emu_ok('stop', args.name)
    print('PASS Bluetooth H4 speed', board)


if __name__ == '__main__':
    main()
