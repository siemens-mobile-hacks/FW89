#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The kit's file of every default package, installed by the phone itself, in the emulator.

A phone without packages, telephony on, installs one .pkg89 of all default ones (tools/kit.py's
FW89-<rev>_<PHONES>_Apps.pkg89) from /data, and again over itself. Every package must be installed
and no step may lack memory: the largest package decides what the job needs.

    test/emu/apps_file_test.py --board el71|s75|s68|c81 [--no-build] [--name N]

Needs FW89_FULLFLASH_<BOARD> and the image's default packages.
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'test/emu'), str(ROOT / 'tools')]
import image_files  # noqa: E402
from uidemo import Phone, boot_screen_gone, emu_ok, run  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
IMAGES = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176', 's68': 'sgold2-132x176', 'c81': 'sgold2-132x176'}
INSTALL_S = 900  # of the phone's clock


def install(phone, path, packages):
    """Why the phone doesn't install every one of PACKAGES from the file PATH, or None."""
    start = phone.size()
    if not emu_ok('serial', phone.name, '--send', rf'fw89 terminal type install {path}\r',
                  '--expect', 'terminal: OK', '--timeout', 30):
        return 'the terminal does not take the line'
    end = phone.wait(re.compile(rb'terminal\| (?!installing|>)[^\r\n]*\r?\n'), start, INSTALL_S)
    log = phone.log.read_bytes()[start:end.end() if end else None].decode(errors='replace')
    done = dict(re.findall(r'store: package (\S+) \((-?\d+)\)', log))
    missing = [p for p in packages if done.get(p) != '0']
    if missing or not end:
        return f'{", ".join(missing)}: {end.group(0).decode().strip() if end else "no end"}'
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--board', required=True, choices=IMAGES)
    ap.add_argument('--name')
    ap.add_argument('--no-build', action='store_true')
    a = ap.parse_args()
    name = a.name or f'apps-file-{a.board}'
    if not a.no_build:
        subprocess.run([sys.executable, 'tools/fw89.py', 'build', '--board', a.board, '--debug'],
                       cwd=ROOT, check=True)
    files = image_files.default_packages(ROOT / f'build/{IMAGES[a.board]}-debug/packages')
    packages = [Path(f).stem for f in files]
    problems = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        data, flash = Path(tmp) / 'data', Path(tmp) / 'flash.bin'
        data.mkdir()
        subprocess.run([sys.executable, 'tools/sdk/fw89pkg.py', 'collect', '-o', data / 'apps.pkg89',
                        '--name', 'fw89-apps', '--version', '1.0', *files], cwd=ROOT, check=True)
        subprocess.run([sys.executable, 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                        '--data-dir', data, '--no-samples', '--no-default-packages', '--out', flash],
                       cwd=ROOT, check=True)
        run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', str(flash), '--serial',
                   '--rw'])
        try:
            phone = Phone(name, a.board)
            if not emu_ok('serial', name, '--expect', 'input: END released', '--timeout', 150):
                sys.exit(f'FAIL {a.board}: apps-file: no boot')
            boot_screen_gone(name)
            emu_ok('serial', name, '--send', r'fw89 terminal mirror\r', '--expect', 'terminal: OK',
                   '--timeout', 30)
            for what in ('installed', 'installed over themselves'):
                why = install(phone, '/data/apps.pkg89', packages)
                print(f'{"FAIL" if why else "ok"} {a.board}: apps-file: {len(packages)} packages {what}'
                      f'{f" ({why})" if why else ""}', flush=True)
                if why:
                    problems.append(what)
                    break
        finally:
            emu_ok('stop', name)
    print(f'{"FAIL" if problems else "PASS"} {a.board}: apps-file')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
