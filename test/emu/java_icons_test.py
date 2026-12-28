#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Apps shows each MIDlet suite's own icon (apps/apps/icon.c, doc/java.md "The programs on the phone"):
the debug image with test/java's jars in /data/Java and ten game-sized jars made here (400
classes of random bytes, then a 64x64 icon named by MIDlet-1; no .jad).

First the icons are kept (sdk/src/jar_icons.c): ten more programs at the top of the list and one on
the main menu are shown, again, and after a restart. Only the first time may a jar be read ("apps:
N icons read from their jars", "ui: N Java icons read"), so from then on the first frame has them:
nothing else brings an icon later. A jar that is replaced gets its new icon, and those of deleted
programs leave the file.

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
import struct
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'tools/java'))
sys.path.insert(0, str(ROOT / 'tools/emu'))
import build_midlets  # noqa: E402
import emu  # noqa: E402
import files_test  # noqa: E402
import screen  # noqa: E402
import uidemo  # noqa: E402

WALK = Path(__file__).resolve().parent / 'java-icons.walk'
GAMES = 10
ICON_MS_MAX = 500
KEPT = 10  # programs whose file names sort before FW89's apps
JAVA = '/data/Java'
CFG = 'test-cfg trace=1 noanim=1 hold=1 clock=14:41 date=2026-12-07 lang=en theme=dark'
STATUS = 'ui-status batt=100 charging=0'
KEPT_LINE = re.compile(rb'jars: icons kept: (\d+), (\d+) bytes, (\d+) ms \((-?\d+)\)')
READ_LINE = re.compile(rb'(?:apps: (\d+) icons read from their jars|ui: (\d+) Java icons read)\r?\n')
SHOWN = rb'ui: shown %s keys \d+\r?\n'


def game_jar(path, n):
    rnd = random.Random(n)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('META-INF/MANIFEST.MF', build_midlets.manifest(
            {'MIDlet-Name': f'Game {n}', 'MIDlet-1': f'Game {n}, /i.png, a.Main'}))
        for k in range(400):
            z.writestr(f'a/b/C{k}.class', rnd.randbytes(256) + bytes(256))
        z.writestr('i.png', build_midlets.icon_png('tile', 64, 64))


def small_jar(path, title, icon):
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('META-INF/MANIFEST.MF', build_midlets.manifest(
            {'MIDlet-Name': title, 'MIDlet-1': f'{title}, /i.png, a.Main'}))
        z.writestr('i.png', icon)


def menu_layout(path, place, target, name):
    """The main menu with one place changed (ui/sdk/target_file.c)."""
    body = bytes([place]) + target.encode() + b'\0' + name.encode() + b'\0'
    h = 2166136261
    for c in body:
        h = (h ^ c) * 16777619 & 0xffffffff
    path.parent.mkdir(parents=True)
    path.write_bytes(b'FWT1' + struct.pack('<I', h) + body)


class Run(files_test.Run):
    WALK = WALK

    def look(self, what, reads):
        """The main menu, then Apps, with the icons read from jars in each: (menu's shot, Apps' shot)
        or None. READS: how many each may and must read, None for any but none."""
        shots = []
        for key, path, want in ('center', 'menu', reads[0]), ('7', 'apps/apps', reads[1]):
            mark = self.phone.size()
            self.phone.key(key)
            if not self.phone.wait(re.compile(SHOWN % path.encode()), mark, 60):
                return self.fail(what, f'no {path}')
            if path != 'menu' and 'apps: OK wait' not in (
                    self.cmd('apps wait', r'apps: \w+ wait\n', 30) or ''):
                return self.fail(what, 'Apps goes on reading')
            emu.phone_sleep(self.name, 2)
            got = self.read = sum(int(m[1] or m[2]) for m in READ_LINE.finditer(self.phone.log.read_bytes()[mark:]))
            print(f'java_icons_test: {what}: {path}: {got} icons read from jars', flush=True)
            if got != want and not (want is None and got):
                self.fail(what, f'{path}: {got} icons read from jars, want {want}')
            out = self.rundir / f'kept-{what.replace(" ", "-")}-{path.partition("/")[0]}.png'
            uidemo.emu_ok('shot', self.name, out)
            shots.append(screen.load_rgb(out))
        for _ in range(2):  # Back closes Apps, and what it has in memory goes
            self.phone.key('soft_right')
        emu.phone_sleep(self.name, 1)
        return shots

    def same(self, what, shots, want):
        for name, a, b in zip(('menu', 'Apps'), shots or (), want or ()):
            if not screen.below_status(a, b).ok:
                self.fail(what, f'{name} looks different')

    def written(self, what, mark, n):
        """The file of the icons has n of them, soon."""
        deadline = emu.PhoneDeadline(self.name, 30)
        while True:
            lines = list(KEPT_LINE.finditer(self.phone.log.read_bytes()[mark:]))
            if lines and int(lines[-1][1]) == n and not int(lines[-1][4]):
                print(f'java_icons_test: {what}: {lines[-1][0].decode()}', flush=True)
                return True
            if deadline.expired():
                return self.fail(what, f'the file of icons: {[m[0].decode() for m in lines]}, want {n}')
            emu.phone_sleep(self.name, 0.5)

    def kept(self):
        for c in CFG, STATUS:
            self.phone.command(c)
        mark = self.phone.size()
        first = self.look('first', (1, None))
        icons = 1 + self.read  # the main menu's
        if not first or not self.written('first', mark, icons):
            return
        mark = self.phone.size()
        again = self.look('again', (0, 0))
        if again:  # the menu's cursor is on the tile that was opened
            self.same('again', [first[0], again[1]], first)
        if not self.restart():
            return
        for c in CFG, STATUS:
            self.phone.command(c)
        self.same('restart', self.look('restart', (0, 0)), first)
        if KEPT_LINE.search(self.phone.log.read_bytes()[mark:]):
            self.fail('restart', 'the file was written though nothing changed')
        # Another jar at the same path: its own icon, not the one kept.
        mark = self.phone.size()
        for c in f'rm {JAVA}/0kept-1.jar', f'mv /data/other.jar {JAVA}/0kept-1.jar':
            self.cmd(f'fs {c}', r'fs: (rm|mv|FAIL) [^\n]*\n')
        emu.phone_sleep(self.name, 5)
        new = self.look('replaced', (0, 1))
        if new and screen.below_status(new[1], first[1]).ok:
            self.fail('replaced', 'Apps shows the old icon')
        self.written('replaced', mark, icons)
        self.same('replaced again', self.look('replaced again', (0, 0)), new)
        # Deleted programs leave only the icon of the main menu.
        mark = self.phone.size()
        for n in range(KEPT):
            self.cmd(f'fs rm {JAVA}/0kept-{n}.jar', r'fs: (rm|FAIL) [^\n]*\n')
        self.written('deleted', mark, 1)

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
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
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
    for n in range(KEPT):
        kind = ('tile', 'ring', 'wide')[n % 3]
        side = 16 if kind == 'ring' else 40 + n
        small_jar(data / f'0kept-{n}.jar', f'Kept {n}', build_midlets.icon_png(kind, side, side))
    small_jar(work / 'data/other.jar', 'Kept 1', build_midlets.icon_png('tile', 32, 32))
    menu_layout(work / 'data/fw89var/apps/mainmenu.layout', 3, f'java:{JAVA}/icon-jad.jar', 'Icon')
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
            run.kept()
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
