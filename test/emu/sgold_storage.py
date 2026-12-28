#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise an SGOLD stock's volumes over OBEX, using only disposable emulator copies."""
import argparse
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from obex_test import names, sieobex
from sgold_full import Console, EMU, FAULT, ROOT, package, require, run, wait
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402
from tools.re import stock_volumes  # noqa: E402
from tools.sgold.full import stock_map  # noqa: E402

VOLUMES = ('Data', 'Cache', 'Config')
RANGES = ((0x260000, 0x2e0000), (0x2e0000, 0x4e0000), (0x4e0000, 0x800000),
          (0x1800000, 0x2000000))
FILE = 'fw89-check.bin'


def check_ram(board, before, after, phase):
    """A RAM boot changes the stock's volumes and nothing else, on every layout."""
    smap = stock_map(before)
    data = [run for volume in stock_volumes.VOLUMES for run in smap[volume]]
    kept = bytearray(after)
    for start, end in data:
        kept[start:end] = before[start:end]
    require(kept == before, 'changed bytes outside the stock\'s volumes')
    if phase != 'removed':
        for volume in stock_volumes.VOLUMES:
            require(any(before[start:end] != after[start:end] for start, end in smap[volume]),
                    f'nothing written to the stock\'s volume {volume}')
    print(f'PASS {board.upper()} RAM boot storage {phase}', flush=True)


def exercise(name, flash, directory, phase, *, pooled=False, ram=None, board='s66'):
    volumes = ('Data',) if pooled else VOLUMES
    con = Console(name)
    before = flash.read_bytes()
    home = directory / 'sieobex'

    def client(*args, **kwargs):
        return sieobex(con, home, *args, **kwargs)

    run(*EMU, 'start', name, '--device', 'siemens-' + board, '--flash', flash, '--rw', '--serial',
        '--sim', 'none', *(['--wait-serial'] if ram else []))
    try:
        if ram:
            from ramboot_test import boot
            errors = []
            boot(name, ram, 921600, 'fw89_main: ui 0|PANIC|Assertion failed', 180, errors)
            require(not errors, str(errors))
            emu.phone_sleep(name, 2)
        else:
            wait(con, 'fw89_main: ui 0')
            wait(con, 'input: END released')
        for volume in volumes:
            require(f'sgold: /{volume.lower()} mounted' in con.text(), f'unmounted {volume}')
        require(len(re.findall(r'sieffs: .* records, 0 repaired$', con.text(), re.M)) == (1 if pooled else 3),
                'unexpected recovery or read-only volume')
        client('connect', con.log.parent / 'serial.pty')
        try:
            for volume in volumes:
                remote = f'/{volume}/{FILE}'
                upload = directory / f'{volume}.bin'
                if phase == 'write':
                    require(FILE not in names(client('ls', '/' + volume)), 'file already present')
                    upload.write_bytes(volume.encode() + bytes(range(256)) * 17)
                    client('push', upload, remote)
                elif phase == 'check':
                    copy = directory / f'{volume}.copy'
                    client('pull', remote, copy)
                    require(copy.read_bytes() == upload.read_bytes(), f'changed {volume} content')
                    client('rm', remote)
                else:
                    require(FILE not in names(client('ls', '/' + volume)), 'file still present')
        finally:
            client('disconnect', ok=None)
        # OBEX mutes serial logs. Stop the emulator after the session has
        # closed to test cold-start persistence without relying on UI sync.
        emu.phone_sleep(name, 2)
        require(not re.search(FAULT + '|sgold: CFI ', con.text()), 'fault in serial log')
    finally:
        run(*EMU, 'stop', name)
    after = (con.log.parent / 'flash.bin').read_bytes()
    require(len(after) == len(before), 'flash size changed')
    if ram:
        check_ram(board, before, after, phase)
        flash.write_bytes(after)
        return
    if pooled:
        from tools.sgold.layout_plan import CHANGED_RANGES, SECTOR, blocks
        require(f'sgold: FW89 disk {pooled} sectors' in con.text(), 'missing disk')
        changed = {at for at in range(0, len(before), SECTOR)
                   if before[at:at + SECTOR] != after[at:at + SECTOR]}
        require(changed.issubset(blocks(*CHANGED_RANGES)), 'changed bytes outside the disk, apps '
                'area and EXIT')
        require(phase == 'removed' or changed, 'missing NOR changes')
        flash.write_bytes(after)
        print(f'PASS S66 pooled storage {phase}', flush=True)
        return
    # Besides the stock volumes: the apps area the store sets up, and EXIT, the crash log (D101).
    for start, end in ((0, 0x200000), (0x220000, 0x260000), (0x800000, 0x1000000)):
        require(before[start:end] == after[start:end], 'changed bytes outside stock storage')
    if phase != 'removed':
        changes = [before[start:end] != after[start:end] for start, end in RANGES]
        require(changes[0] and changes[1] and any(changes[2:]), 'missing NOR changes')
    flash.write_bytes(after)
    print(f'PASS S66 stock storage {phase}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', default='sgold-storage')
    parser.add_argument('--board', default='s66', help='with --ram any SGOLD phone')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--ram', action='store_true', help='cable RAM boot over the stock firmware')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176',
            *(['--ram'] if args.ram else []))
    base = os.environ.get(f'FW89_FULLFLASH_{args.board.upper()}')
    if not base:
        print(f'skipped {args.board}: FW89_FULLFLASH_{args.board.upper()} not set')
        return 77
    base = Path(base).read_bytes()
    if args.ram:
        payload = ROOT / 'build/sgold-132x176-ram/fw89-s66.bin'
        with tempfile.TemporaryDirectory(dir=ROOT / 'tmp') as tmp:
            directory = Path(tmp)
            flash = directory / 'test.bin'
            flash.write_bytes(base)
            for phase in ('write', 'check', 'removed'):
                exercise(args.name, flash, directory, phase, ram=payload, board=args.board)
        return 0
    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'tmp') as tmp:
        directory = Path(tmp)
        flash = directory / 'test.bin'
        package('s66', base, image, flash)
        for phase in ('write', 'check', 'removed'):
            exercise(args.name, flash, directory, phase)
    return 0


if __name__ == '__main__':
    sys.exit(main())
