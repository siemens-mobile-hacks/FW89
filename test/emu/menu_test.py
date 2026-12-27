#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The main menu and the idle screen's softkeys the user changes and speed dial with apps and
settings pages (doc/ui/README.md, "Main menu", "Targets", "Shortcuts", "Speed dial") in the
emulator: assigned by keys, there after a restart, opened; an app that is uninstalled and a Java
program that is deleted; Reset settings.

test/emu/menu.walk runs against test/emu/<board>/goldens/menu-*.png. Its "@times NAME" line opens
the menu from the idle screen TIMES times and prints the phone's own times from the key to the
frame (the console's "ui-stats: key" lines).

  test/emu/menu_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import files_test  # noqa: E402
import settings_test  # noqa: E402
import uidemo  # noqa: E402

TIMES = 5


class Run(files_test.Run):
    WALK = Path(__file__).resolve().parent / 'menu.walk'

    def times(self, where, what):
        lines = []
        for _ in range(TIMES):
            start = self.phone.size()
            err = self.phone.key('center')
            m = self.phone.wait(re.compile(rb'ui-stats: key [^\r\n]*\r?\n'), start, 10)
            if err or not m:
                return self.fail(where, err or 'no "ui-stats: key" line for the menu')
            lines.append(m[0].decode(errors='replace').strip())
            if err := self.phone.key('soft_right'):
                return self.fail(where, err)
        for line in lines:
            print(f'menu_test: {what}: {line}', flush=True)
        return True

    def action(self, where, op, arg):
        if op == 'torch':
            pattern = re.compile(rb'ui: torch ' + re.escape(arg.encode()) + rb' 0\r?\n')
            if not self.phone.wait(pattern, self.key_mark, 10):
                return self.fail(where, f'flashlight did not switch {arg}')
            return True
        if op == 'times':
            return self.times(where, arg)
        if op == 'restart':
            failures = []
            settings_test.restart(self.phone, failures, where)
            self.failures += failures
            return not failures
        if op == 'uninstall':
            out = self.cmd(f'terminal type uninstall {arg}', rf'{arg} uninstalled', 60)
            return bool(out) or self.fail(where, f'{arg} was not uninstalled')
        if op == 'reset':
            out = self.cmd('sys reset', r'sys: (OK|FAIL)[^\n]*\n', 30) or ''
            return 'sys: OK' in out or self.fail(where, 'fw89 sys reset failed')
        return super().action(where, op, arg)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: menu-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    a = p.parse_args()
    name = a.name or f'menu-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'menu_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    work = ROOT / 'build' / f'{a.board}-debug' / f'{name}-test'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board,
                    '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    data = work / 'data' / 'Java'
    data.mkdir(parents=True)
    for ext in ('jar', 'jad'):
        shutil.copyfile(ROOT / f'test/java/icon-midlet.{ext}', data / f'icon-midlet.{ext}')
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
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: menu-test')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
