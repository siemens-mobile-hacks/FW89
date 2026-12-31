#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The Files app's drives with the phone's own FFS in place: FW89 installed over the stock firmware
(fw89img build-flash --install-out, fw and the erased apps area written at fw's start of a
copy of the fullflash; the data region keeps the stock FFS), as a user's first start after the
install. fw89_data.c then mounts FFS_0, FFS_1 and FFS_2 on /data, /cache and /config, and the
drive list shows Phone, Cache, Config, Apps and Memory card (doc/ui/README.md, "files").

Two starts, each checking the boot's mount lines and then running a walk against
test/emu/<board>/goldens/<walk>-*.png:
  1. as installed: test/emu/files-drives.walk, the drive list, and Cache and Config each open (no
     screenshot of their folders: those are the user's own files);
  2. with FFS_2 damaged (64 bytes of its third block's record index zeroed), which sieffs mounts
     read-only, its root still readable: test/emu/files-drives-ro.walk, Config "Read-only" in the list, and it opens.

With --panels-only, check both panels and all views without a card or screenshots,
using only the first, unmodified filesystem copy.

  test/emu/files_drives_test.py --board el71|s75|s68|c81 [--panels-only] [--base FLASH] [--name N] [--no-build]
                                [--update-goldens]
"""
import argparse
import json
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import uidemo  # noqa: E402
from uidemo import ROOT, FW89IMG  # noqa: E402

HERE = Path(__file__).resolve().parent
MOUNTS = re.compile(rb"data: (?:/data /cache /config the phone's FFS, (READ-WRITE)|"
                    rb"stock FFS: (1 read-only, 2 writable, 0 failed))")
DAMAGED = re.compile(rb'sieffs: FFS_2 object check, \d+ found \(read only\)')


def install_flash(board, base, work, damage_config=False):
    """A copy of base with FW89 installed as a user installs it: the data region untouched, or
    with FFS_2's third block's record index (at the block's end) partly zeroed: damage away from
    the root, which a zeroed first block's index takes with it."""
    out = ROOT / 'build' / board
    flashmap = out / 'gen/flashmap.json'
    install = work / 'install.bin'
    uidemo.run([FW89IMG, 'build-flash', '--flashmap', flashmap, '--base', base,
                '--image', out / f'fw89-{board}.img', '--install-out', install])
    fm = json.loads(flashmap.read_text())
    flash_map = fm['flash']
    fw = next(r for r in flash_map['region'] if r['kind'] == 'fw')['start'] - flash_map['base']
    data = bytearray(Path(base).read_bytes())
    payload = install.read_bytes()
    data[fw:fw + len(payload)] = payload
    if damage_config:
        config = next(v for v in fm['stock_ffs'] if v['mount'] == '/config')
        at = config['start'] - flash_map['base'] + 3 * flash_map['block'] - 0x100
        data[at:at + 64] = bytes(64)
    flash = work / 'flash.bin'
    flash.write_bytes(data)
    install.unlink()
    return flash


def one_start(a, name, flash, walk, damaged):
    failures = []
    uidemo.emu_ok('stop', name)
    try:
        if not uidemo.emu_ok('start', name, '--device', f'siemens-{a.board}', '--flash', flash,
                             '--serial'):
            return ['the emulator did not start']
        if not uidemo.emu_ok('wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 240):
            return ['no "fw89_main: ui" at boot']
        phone = uidemo.Phone(name, a.board)
        log = phone.log.read_bytes()
        m = MOUNTS.search(log)
        if not m:
            failures.append('no line about the stock FFS')
        else:
            print(f'files_drives_test: {walk.stem}: stock FFS {(m[1] or m[2]).decode()}', flush=True)
        if bool(DAMAGED.search(log)) != damaged:
            failures.append(f'FFS_2 {"not " if damaged else ""}mounted read-only')
        if b'END held at start' in log and not uidemo.emu_ok(
                'wait', name, '--serial', 'input: END released', '--timeout', 30):
            failures.append('END not released')
        if not uidemo.boot_screen_gone(name):
            failures.append('the boot screen stayed up, or "Battery low" came up')
        if not failures:
            uidemo.walk(phone, a, ROOT / 'build/run' / name, failures, walk)
            if walk.stem == 'files-panels' and not failures and not uidemo.emu_ok(
                    'serial', name, '--send', 'fw89 fs ls /data/fw89var/apps\\r',
                    '--expect', r'fs: ls files\.prefs \d+', '--timeout', 30):
                failures.append("Files didn't save its settings when it left the front")
    finally:
        uidemo.emu_ok('stop', name)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=['el71', 's75', 'c81', 's68'], required=True)
    p.add_argument('--panels-only', action='store_true', help='run the no-card panel walk')
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: files-drives-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help="write the walk's screenshots as the goldens")
    a = p.parse_args()
    test = 'files-panels' if a.panels_only else 'files-drives'
    name = a.name or f'{test}-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'files_drives_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board])
    work = ROOT / 'build' / a.board / name
    work.mkdir(parents=True, exist_ok=True)
    failures = []
    walks = [(HERE / 'files-drives.walk', False), (HERE / 'files-drives-ro.walk', True)]
    if a.panels_only:
        walks = [(HERE / 'files-panels.walk', False)]
    for walk, damaged in walks:
        flash = install_flash(a.board, base, work, damaged)
        try:
            failures += [f'{walk.stem}: {f}' for f in one_start(a, name, flash, walk, damaged)]
        finally:
            flash.unlink(missing_ok=True)
    work.rmdir()
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: {test}')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
