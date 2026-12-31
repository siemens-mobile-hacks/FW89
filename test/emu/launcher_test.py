#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Install and preview a package from Files, then make it home and restore the built-in one."""

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'test/emu'), str(ROOT / 'tools')]
from uidemo import EMU, Phone, boot_screen_gone, emu_ok, run, walk  # noqa: E402

IMAGES = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=IMAGES)
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    board = args.board
    name = args.name or f'launcher-{board}'
    if not args.no_build:
        run([sys.executable, 'tools/fw89.py', 'build', '--board', board])
    failures = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        project, data, flash = (Path(tmp) / f for f in ('launcher', 'data', 'flash.bin'))
        shutil.copytree(ROOT / 'sdk/templates/launcher', project,
                        ignore=shutil.ignore_patterns('*.pkg89', 'build'))
        data.mkdir()
        # The user may rename the file. Only the installed manifest identifies the app.
        subprocess.run([sys.executable, 'tools/sdk/fw89pkg.py', 'build', project, '--sdk',
                        ROOT / 'build' / IMAGES[board] / 'sdk', '-o', data / 'launcher.pkg89'],
                       cwd=ROOT, check=True)
        subprocess.run([sys.executable, 'tools/fw89.py', 'flash', '--board', board,
                        '--data-dir', data, '--no-samples', '--out', flash], cwd=ROOT, check=True)
        run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', str(flash),
                   '--serial', '--rw'])
        try:
            if not emu_ok('serial', name, '--expect', 'input: END released', '--timeout', 150):
                sys.exit(f'FAIL {board}: launcher: no boot')
            boot_screen_gone(name)
            phone = Phone(name, board)
            walk(phone, args, Path(tmp), failures, ROOT / 'test/emu/launcher.walk')
        finally:
            emu_ok('stop', name)
    for failure in failures:
        print(f'FAIL {board}: launcher: {failure}')
    if not failures:
        print(f'PASS {board}: launcher install, preview, selection, navigation and recovery')
    return int(bool(failures))


if __name__ == '__main__':
    sys.exit(main())
