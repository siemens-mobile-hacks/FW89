#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""TrueType fonts (--fonts), colour schemes (doc/ui/themes.md) and icon packs (doc/ui/icon-packs.md) in the emulator: a file
opened from a card in Files, installed, in use after a restart and gone after `fw89 sys reset`; with
--icons also packs of the image, chosen in Settings.

test/emu/themes.walk, or icons.walk with --icons, runs against
test/emu/<board>/goldens/themes-*.png or icons-*.png.

  test/emu/themes_test.py --board el71|s75 [--icons|--fonts] [--base FLASH] [--name N] [--no-build]
                          [--update-goldens]
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
import files_test  # noqa: E402
import gen  # noqa: E402
import settings_test  # noqa: E402
import uidemo  # noqa: E402

CARD_MIB = 128  # FAT32 with 1 KiB clusters needs 65525 of them
SCHEME = ROOT / 'test/ui/themes/terra.7cscheme'
ICONS = [ROOT / f'test/ui/icons/{name}.7cicons' for name in ('bars', 'shapes')]


def make_card(out, folder, files):
    size = CARD_MIB << 20
    with open(out, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    subprocess.run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '2', '-i', gen.VOLUME_ID,
                    '-n', gen.LABEL, '--offset', str(gen.PART_START), str(out),
                    str((size - gen.PART_START * gen.SECTOR) // 1024)],
                   check=True, stdout=subprocess.DEVNULL)
    files_test.mtools(['mmd', '-i', gen.part_spec(out), f'::{folder}'])
    files_test.mtools(['mcopy', '-i', gen.part_spec(out), *map(str, files), f'::{folder}/'])


# settings_test.restart() sets the UI up with this line, and theme= would hide what was kept.
settings_test.CFG = settings_test.CFG.replace(' theme=dark', '')
assert 'theme' not in settings_test.CFG


class Run(files_test.Run):
    WALK = Path(__file__).resolve().parent / 'themes.walk'

    def action(self, where, op, arg):
        if op == 'restart':
            failures = []
            settings_test.restart(self.phone, failures, where)
            self.failures += failures
            print('themes_test: restarted', flush=True)
            return not failures
        if op == 'reset':
            out = self.cmd('sys reset', r'sys: (OK|FAIL)[^\n]*\n', 30) or ''
            return 'sys: OK' in out or self.fail(where, 'fw89 sys reset failed')
        return super().action(where, op, arg)


class IconsRun(Run):
    WALK = Path(__file__).resolve().parent / 'icons.walk'


class FontsRun(Run):
    WALK = Path(__file__).resolve().parent / 'fonts.walk'

    def action(self, where, op, arg):
        if op != 'installed':
            return super().action(where, op, arg)
        # The timer can finish without a key release to trigger another screen trace.
        deadline = uidemo.emu.PhoneDeadline(self.name, 45)
        while not deadline.expired():
            state = self.cmd('ui-state', r'ui-state: \S+ keys \d+\n', 10) or ''
            if 'ui-state: files/folder+toast ' in state:
                self.phone.path = 'files/folder+toast'
                return True
            uidemo.emu.phone_sleep(self.name, 0.2)
        return self.fail(where, 'font installation did not return to Files')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--fonts', action='store_true', help='TrueType font import')
    p.add_argument('--icons', action='store_true', help='icon packs, not colour schemes')
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: themes-<board>, '
                   'or icons-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    a = p.parse_args()
    kind = 'fonts' if a.fonts else 'icons' if a.icons else 'themes'
    name = a.name or f'{kind}-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'themes_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    work = ROOT / 'build' / f'{a.board}-debug' / f'{name}-test'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board,
                    '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    flash = work / 'flash.bin'
    data = work / 'data'
    data.mkdir()
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--data-dir', data, '--out', flash])
    card = work / 'card.img'
    if a.fonts:
        make_card(card, 'Fonts', [ROOT / 'assets/fonts/sans-regular.ttf'])
    elif a.icons:
        make_card(card, 'Icons', ICONS)
    else:
        make_card(card, 'Themes', [SCHEME])
    run = (FontsRun if a.fonts else IconsRun if a.icons else Run)(a, name, {})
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
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: {kind}-test')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
