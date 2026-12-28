#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Install for .jar files in Files (doc/java-games.md, "Installing a game") on the phone as built, with
FW89's own test MIDlets (test/java) on a FAT32 card made here: onto the card, a new version in the
place of the old one with its saved data kept, the card pulled during the copy, and several onto the
phone, one of them broken.

One instance runs test/emu/files-install.walk against test/emu/<board>/goldens/files-install-*.png.
Afterwards the card image is checked on the host: the sources are as they were, the installed files
equal the new version's, no other program is there, and fsck.vfat -n passes.

  test/emu/files_install_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build]
                                 [--update-goldens]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import files_test  # noqa: E402
import uidemo  # noqa: E402
from uidemo import ROOT  # noqa: E402

JAVA = ROOT / 'test/java'
STORES = '/data/fw89var/java/rms'
INSTALLED = 'Java/FW89 RMS'


def write_tree(root):
    hello, rms = (JAVA / 'hello.jar').read_bytes(), (JAVA / 'rms.jar').read_bytes()
    rms_jad = (JAVA / 'rms.jad').read_bytes()
    tree = {
        'Old/rms.jar': rms,
        'Old/rms.jad': rms_jad,
        'New/broken.jar': hello[:len(hello) // 2],
        'New/hello.jar': hello,
        'New/hello.jad': (JAVA / 'hello.jad').read_bytes(),
        'New/rms-2.jar': rms,
        'New/rms-2.jad': rms_jad.replace(b'Version: 1.0', b'Version: 2.0').replace(b'rms.jar', b'rms-2.jar'),
    }
    for rel, data in tree.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        os.utime(p, (files_test.DATE, files_test.DATE))
    return {rel: (len(d), f'{zlib.crc32(d):08X}') for rel, d in tree.items()}


class Run(files_test.Run):
    WALK = Path(__file__).resolve().parent / 'files-install.walk'

    def action(self, where, op, arg):
        if op in ('saved', 'same-saved'):
            got = sum(size for size, _ in (self.tree(STORES) or {}).values())
            before = getattr(self, 'stores', 0)
            print(f'files_install_test: {got} bytes in the record stores')
            self.stores = got
            return got > before or self.fail(where, f'the record stores hold {got}, before {before}')
        if op == 'programs':
            root, n = arg.split()
            line = re.compile(rf'jars: {root} (\d+) programs')
            deadline = files_test.emu.PhoneDeadline(self.name, 30)
            seen = []
            while not deadline.expired():
                seen = line.findall(self.phone.log.read_text(errors='replace'))
                if seen and seen[-1] == n:
                    return True
                files_test.emu.phone_sleep(self.name, 1)
            return self.fail(where, f'{root} has {seen[-1:]} programs, not {n}')
        return super().action(where, op, arg)


def check_card(img, manifest, work):
    failures = []
    files, _ = files_test.card_files(img, work / 'after')
    shutil.rmtree(work / 'after', ignore_errors=True)
    want = {**manifest, f'{INSTALLED}/rms.jar': manifest['New/rms-2.jar'],
            f'{INSTALLED}/rms.jad': manifest['New/rms-2.jad']}
    # What the pulled card kept of the copy has a name that no list shows.
    got = {rel: v for rel, v in files.items() if not rel.endswith('.new')}
    if got != want:
        failures.append(f'card: extra {sorted(set(got) - set(want))}, missing '
                        f'{sorted(set(want) - set(got))}, changed '
                        f'{sorted(r for r in set(got) & set(want) if got[r] != want[r])}')
    part = work / 'part.img'
    with open(img, 'rb') as src, open(part, 'wb') as dst:
        src.seek(files_test.gen.PART_START * files_test.gen.SECTOR)
        shutil.copyfileobj(src, dst, 1 << 20)
    r = subprocess.run(['fsck.vfat', '-n', str(part)], capture_output=True, text=True)
    if r.returncode:
        failures.append(f'card: fsck.vfat -n: {r.stdout.strip().splitlines()[-1:]}')
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=['el71', 's75', 'c81'], required=True)
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: files-install-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help="write the walk's screenshots as the goldens")
    a = p.parse_args()
    name = a.name or f'files-install-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'files_install_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    work = ROOT / 'build' / f'{a.board}-debug' / name
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    flash, card = work / 'flash.bin', work / 'card.img'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--out', flash])
    files_test.write_tree = write_tree
    manifest = files_test.make_card(card)
    run = Run(a, name, manifest)
    try:
        if files_test.start(name, a.board, flash, card):
            run.walk()
        else:
            run.failures.append('no "fw89_main: ui" at boot')
    finally:
        uidemo.emu_ok('stop', name)
    if not run.failures:
        run.failures += check_card(run.rundir / 'sdcard.img', manifest, work)
    (run.rundir / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    for f in run.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: files-install')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
