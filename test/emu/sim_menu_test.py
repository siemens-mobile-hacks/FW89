#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""SIM Toolkit: reopen the virtual card's Info item and handle a missing card."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
from sim_phone import Phone, Failure, check, emu, device, flash_for, options, parse


def walk(args, flash, sim):
    p = Phone(args.name + '-' + sim, args.board, '1000', flash)
    check(emu, 'start', p.name, '--device', device(args),
          '--flash', flash, '--serial', '--sim', sim, '--gsm', 'cell')
    try:
        p.wake()
        p.await_line('sim: up' if sim == 'virtual' else 'sim: no ATR', timeout=90)
        p.await_line('ui: shown home keys')
        # The emulator releases the power key at five seconds of guest time.
        p.await_line('telephony: summary 5 ', timeout=90)
        if sim == 'virtual':
            # The card got its profile and set its menu up before anyone opened it.
            p.pos = 0
            p.await_line('telephony: SIM menu, 1 items')
            p.pos = p.log.stat().st_size
        check(emu, 'serial', p.name, '--send', r'fw89 app-open simmenu\r', '--expect', 'app-open: OK',
              '--timeout', '20')
        p.pos = p.log.stat().st_size
        p.press('down:180')
        p.await_line('ui: shown simmenu/simmenu keys', timeout=15)
        p.shot(p.log.parent, 'menu-' + sim)
        if sim == 'virtual':
            for attempt in (1, 2):
                p.pos = p.log.stat().st_size
                p.press('kp_enter:180')
                p.await_line('ui: shown simmenu/siminfo keys')
                p.shot(p.log.parent, f'info-{attempt}')
                p.press('f2:180')
                p.await_line('ui: shown simmenu/simmenu keys')
        p.pos = p.log.stat().st_size
        p.press('f4:180')
        if args.board in ('e71', 'sk65'):  # END opens the switcher, and from there the idle screen
            p.await_line('ui: shown switcher keys')
            p.press('f4:180')
        p.await_line('ui: shown home keys')
    finally:
        emu('stop', p.name)


def main():
    parser = options(__doc__, 'sim-menu')
    args = parse(parser)
    try:
        flash = args.flash.resolve() if args.flash else flash_for(args.board, args.name)
        for sim in ('virtual', 'none'):
            walk(args, flash, sim)
    except Failure as error:
        print('FAIL', error)
        return 1
    print('PASS SIM menu, Info twice, Back and missing card', args.board)
    return 0


if __name__ == '__main__':
    sys.exit(main())
