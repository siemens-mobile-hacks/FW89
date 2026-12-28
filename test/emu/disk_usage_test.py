#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Disk usage (doc/ui/README.md) on the phone: test/emu/disk_usage.walk on a card made here, with
goldens test/emu/<board>/goldens/disk_usage-*.png. Reading and cancelling, browsing, an entry shown
in Files and deleted there, the card pulled while it is shown and while it is read. Then the card
image must lack exactly that file, and fsck.vfat -n passes. The "@" lines are
test/emu/files_test.py's, and:
  @gone DIR NAME   DIR has no NAME

  test/emu/disk_usage_test.py --board el71|s75 [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import files_test
import uidemo
from files_test import ROOT, gen

files_test.TREE = [
    ('Music/Albums/Long.wav', 'wav', 12),
    ('Music/Short.wav', 'wav', 2),
    ('Music/list.txt', 'dat', 2048),
    ('Books/Русские/Книга.fb2', 'dat', 150000),
    ('Books/Big.pdf', 'dat', 100000),
    ('Books/note.txt', 'dat', 100),
    ('top.dat', 'dat', 120000),
    ('Empty/', 'dir', 0),
] + [(f'Many/{i:04}.dat', 'dat', 64) for i in range(900)]
DELETED = ('Music/Short.wav', 'Books/')  # in Files, and here


class Run(files_test.Run):
    WALK = Path(__file__).resolve().parent / 'disk_usage.walk'

    def action(self, where, op, arg):
        if op != 'gone':
            return super().action(where, op, arg)
        folder, name = arg.split()
        out = self.cmd(f'fs ls {folder}', r'fs: (ls done|FAIL[^\n]*)\n') or 'FAIL'
        return 'FAIL' not in out and f'fs: ls {name} ' not in out or \
            self.fail(where, f'{folder}/{name} is still there')


def check_card(img, manifest, work):
    failures = []
    files, _ = files_test.card_files(img, work / 'after')
    want = {r: v for r, v in manifest.items() if not r.startswith(DELETED)}
    if files != want:
        failures.append(f'card: extra {sorted(set(files) - set(want))}, '
                        f'missing {sorted(set(want) - set(files))}')
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        part = Path(tmp) / 'part.img'
        with open(img, 'rb') as src, open(part, 'wb') as dst:
            src.seek(gen.PART_START * gen.SECTOR)
            shutil.copyfileobj(src, dst, 1 << 20)
        r = subprocess.run(['fsck.vfat', '-n', str(part)], capture_output=True, text=True)
        if r.returncode:
            failures.append(f'card: fsck.vfat -n: {r.stdout.strip().splitlines()[-1:]}')
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=['el71', 's75', 'c81'], required=True)
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true')
    a = p.parse_args()
    name = a.name or f'{ROOT.name}-disk-usage-{a.board}'
    base = os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'disk_usage_test: set FW89_FULLFLASH_{a.board.upper()}')
    work = ROOT / f'build/{a.board}-debug/disk-usage-test'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    flash = work / 'flash.bin'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--out', flash])
    manifest = files_test.make_card(work / 'card.img')
    run = Run(a, name, manifest)
    try:
        if not files_test.start(name, a.board, flash, work / 'card.img'):
            run.failures.append('no "fw89_main: ui" at boot')
        elif run.library(2) is None:
            run.failures.append('the library was not read')
        else:
            run.walk()
    finally:
        uidemo.emu_ok('stop', name)
    if not run.failures:
        run.failures += check_card(run.rundir / 'sdcard.img', manifest, work)
    (run.rundir / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    for f in run.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: disk-usage')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
