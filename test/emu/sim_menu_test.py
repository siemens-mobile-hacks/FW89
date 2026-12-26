#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""SIM Toolkit: reopen the virtual card's Info item and handle a missing card."""
import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'third_party/siegsm/test/emu'))
from gsmnet_pair import Phone, Failure, check, emu, flash_for  # noqa: E402


def walk(args, flash, sim):
    p = Phone(args.name + '-' + sim, args.board, '1000', flash)
    check(emu, 'start', p.name, '--device', 'siemens-' + args.board,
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
        p.press('kp_enter:180')
        p.await_line('ui: shown menu keys')
        p.pos = p.log.stat().st_size
        p.press('kp_multiply:180')  # Other
        p.await_line('ui: shown menu keys', timeout=10)
        p.pos = p.log.stat().st_size
        p.press('down:180')  # past Terminal
        p.await_line('ui: shown menu keys', timeout=10)
        p.press('kp_enter:180')
        if sim == 'none':
            # About moves up when no SIM menu is available.
            p.await_line('ui: shown about/about keys', timeout=15)
        else:
            p.await_line('ui: shown simmenu/simmenu keys', timeout=15)
            p.shot(p.log.parent, 'menu')
            for attempt in (1, 2):
                p.pos = p.log.stat().st_size
                p.press('kp_enter:180')
                p.await_line('ui: shown simmenu/siminfo keys')
                p.shot(p.log.parent, f'info-{attempt}')
                p.press('f2:180')
                p.await_line('ui: shown simmenu/simmenu keys')
        p.pos = p.log.stat().st_size
        p.press('f4:180')
        p.await_line('ui: shown home keys')
    finally:
        emu('stop', p.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 's68'])
    parser.add_argument('--name', default='sim-menu')
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--flash', type=Path)
    source.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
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
