#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Apps shows each MIDlet suite's own icon (apps/apps/icon.c, doc/java.md "The programs on the phone"):
the debug image with test/java's jars in /data/Java and ten game-sized jars made here (400
classes of random bytes, then a 64x64 icon named by MIDlet-1; no .jad).

test/emu/java-icons.walk runs against test/emu/<board>/goldens/java-icons-*.png. Its "@open"
line starts Apps from the console ("fw89 apps wait"), "@icons" waits for the jars and the icons
of the rows on screen (the same), and "@measure" decodes every jar's icon again ("fw89 apps icons")
and prints the phone's times: each must take less than ICON_MS_MAX. The walk then opens a program
and uninstalls one.

  test/emu/java_icons_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build]
                              [--update-goldens]
"""
import argparse
import os
import random
import re
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'tools/java'))
import build_midlets  # noqa: E402
import files_test  # noqa: E402
import uidemo  # noqa: E402

WALK = Path(__file__).resolve().parent / 'java-icons.walk'
GAMES = 10
ICON_MS_MAX = 500


def game_jar(path, n):
    rnd = random.Random(n)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('META-INF/MANIFEST.MF', build_midlets.manifest(
            {'MIDlet-Name': f'Game {n}', 'MIDlet-1': f'Game {n}, /i.png, a.Main'}))
        for k in range(400):
            z.writestr(f'a/b/C{k}.class', rnd.randbytes(256) + bytes(256))
        z.writestr('i.png', build_midlets.icon_png('tile', 64, 64))


class Run(files_test.Run):
    WALK = WALK

    def action(self, where, op, arg):
        if op in ('open', 'icons'):
            start = self.phone.size()
            out = self.cmd('apps wait', r'apps: \w+ wait\n', 30) or ''
            if 'apps: OK wait' not in out:
                return self.fail(where, f'@{op}: {out.strip() or "no answer"}')
            if op == 'open':
                m = self.phone.wait(re.compile(rb'ui: shown apps/apps keys \d+\r?\n'), start, 10)
                if not m:
                    return self.fail(where, 'Apps is not in front')
                self.phone.path = 'apps/apps'
            return True
        if op == 'measure':
            out = self.cmd('apps icons', r'apps: icons \d+ in \d+ ms\n', 120) or ''
            times = re.findall(r'apps: icon (\S+) (-?\d+) (\d+)x(\d+) (\d+) ms\n', out)
            for name, err, w, h, ms in times:
                print(f'java_icons_test: {name} {err} {w}x{h} {ms} ms')
            print(f'java_icons_test: {out.strip().splitlines()[-1] if out else "no answer"}')
            decoded = [t for t in times if t[1] == '0']
            if len(decoded) != 3 + GAMES:
                return self.fail(where, f'{len(decoded)} icons decoded, want {3 + GAMES}')
            slow = [t for t in times if int(t[4]) > ICON_MS_MAX]
            return not slow or self.fail(where, f'slower than {ICON_MS_MAX} ms: {slow}')
        return super().action(where, op, arg)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: java-icons-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    a = p.parse_args()
    name = a.name or f'java-icons-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'java_icons_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    work = ROOT / 'build' / f'{a.board}-debug' / f'{name}-work'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board,
                    '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    data = work / 'data' / 'Java'
    data.mkdir(parents=True)
    for f in (ROOT / 'test/java').iterdir():
        if f.suffix in ('.jar', '.jad'):
            shutil.copyfile(f, data / f.name)
    for n in range(GAMES):
        game_jar(data / f'zz-game-{n}.jar', n)
    flash = work / 'flash.bin'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--data-dir', work / 'data', '--no-samples', '--base', Path(base).resolve(),
                '--out', flash])
    run = Run(a, name, {})
    try:
        uidemo.emu_ok('stop', name)
        if not (uidemo.emu_ok('start', name, '--device', f'siemens-{a.board}', '--flash', flash,
                              '--serial') and
                uidemo.emu_ok('wait', name, '--serial', 'input: END released', '--timeout', 240)):
            run.failures.append('no "input: END released" at boot')
        elif not uidemo.boot_screen_gone(name):
            run.failures.append('the boot screen stayed up, or "Battery low" came up')
        else:
            run.walk()
    finally:
        uidemo.emu_ok('stop', name)
    shutil.rmtree(work, ignore_errors=True)
    for f in run.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: java-icons-test')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
