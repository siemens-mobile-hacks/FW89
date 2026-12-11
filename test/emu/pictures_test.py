#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The picture viewer (apps/pictures, D76) in the emulator, opened from Files: the debug image
and a 128 MiB FAT32 card with test/ui/pictures (make.py) in Pictures/, and in Other/ a JPEG
named "photo" (no extension: Files knows it by its first bytes).

test/emu/pictures.walk runs against test/emu/<board>/goldens/pictures-*.png. Its "@settled"
lines wait until the viewer's decode has ended ("fw89 pictures state" without "busy"), and
"@state TEXT" wants TEXT in that line. An animation counts once its first frame is shown.

  test/emu/pictures_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build]
                            [--update-goldens]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
import files_test  # noqa: E402
import gen  # noqa: E402
import uidemo  # noqa: E402

WALK = Path(__file__).resolve().parent / 'pictures.walk'
PICTURES = ROOT / 'test/ui/pictures'
CARD_MIB = 128  # FAT32 with 1 KiB clusters needs 65525 of them
STATE = r'pictures: [^\n]*\n'


def make_card(out):
    size = CARD_MIB << 20
    with open(out, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    subprocess.run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '2', '-i', gen.VOLUME_ID,
                    '-n', gen.LABEL, '--offset', str(gen.PART_START), str(out),
                    str((size - gen.PART_START * gen.SECTOR) // 1024)],
                   check=True, stdout=subprocess.DEVNULL)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        top = Path(tmp)
        (top / 'Pictures').mkdir()
        (top / 'Other').mkdir()
        for p in sorted(PICTURES.iterdir()):
            if p.suffix != '.py':
                shutil.copyfile(p, top / 'Pictures' / p.name)
        shutil.copyfile(PICTURES / 'landscape.jpg', top / 'Other/photo')
        for p in [top, *top.rglob('*')]:
            os.utime(p, (files_test.DATE, files_test.DATE))
        files_test.mtools(['mcopy', '-s', '-m', '-i', gen.part_spec(out),
                           str(top / 'Pictures'), str(top / 'Other'), '::'])


class Run(files_test.Run):
    WALK = WALK

    def state(self):
        return self.cmd('pictures state', STATE, 15) or ''

    def action(self, where, op, arg):
        if op == 'settled':
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline:
                # An animation's job runs on (" busy") once its first frame is shown.
                line = self.state()
                if line and (' busy' not in line or ' copy 0x0 ' not in line):
                    time.sleep(1)  # the UI's next frame
                    return True
                time.sleep(0.5)
            return self.fail(where, 'the decode did not end within 60 s')
        if op == 'state':
            line = self.state()
            m = re.search(STATE, line)
            got = m.group(0).strip() if m else '(none)'
            print(f'pictures_test: {got}')
            return arg in got or self.fail(where, f'"{got}" lacks "{arg}"')
        return self.fail(where, f'unknown action @{op}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: pictures-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    a = p.parse_args()
    name = a.name or f'pictures-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'pictures_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    work = out / 'pictures-test'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board,
                    '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    flash = work / 'flash.bin'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--out', flash])
    card = work / 'card.img'
    make_card(card)
    run = Run(a, name, {})
    try:
        if not files_test.start(name, a.board, flash, card):
            run.failures.append('no "fw89_main: ui" at boot')
        else:
            run.walk()
    finally:
        uidemo.emu_ok('stop', name)
    (run.rundir / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    for f in run.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: pictures-test')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
