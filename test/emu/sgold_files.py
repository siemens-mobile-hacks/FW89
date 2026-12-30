#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check the SL65 folder views and panel state, and the S66 Files drives: Phone, Cache and Config (the stock FFS, FFS_B and FFS_C on /data,
/cache and /config, fw89_sgold_storage.c), on a disposable copy of the user's S66 fullflash with
the application image packaged in (tools/sgold/full.py, as sgold_full.py). Files opens from the
home screen's right softkey; Config opens and Back returns to it in the list. The screens show
the user's own files and are compared by hash only, below the status bar; --record prints the
hashes and keeps the screenshots in build/run/<name>/ for checking by eye.

  test/emu/sgold_files.py --board s66|sl65 --name N [--no-build] [--record]
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from PIL import Image

from sgold_shell import Console, EMU, FAULT, ROOT, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

# Hashes only. Never publish the control or images of its contents.
SCREENS = {
    'drives': '7c41117a953ce968b4d050fe8b55ed7a18daf78b530f10244720c41fd049ff56',
    'config': '4efbd9821fe1ee53d4f4ac57bfded27359101c692b518127ec2cc5f78143a1f2',
    'drives-config': '712e2f2604f32ccafbf1e02c430d0155f97288356ada4c6515f6aa11fff9dd0b',
}
MOUNTS = re.compile(r'sgold: (/\S+) mounted')


def exercise(name, flash, record, board):
    con = Console(name)
    path = con.log.parent
    recorded = []

    def screen(label):
        out = path / (label + '.png')
        deadline = emu.PhoneDeadline(name, 12)
        while True:
            require(not re.search(FAULT, con.text()), con.text()[-400:])
            subprocess.run([*EMU, 'shot', name, out], check=True, stdout=subprocess.DEVNULL)
            with Image.open(out) as im:
                require(im.size == (132, 176), 'wrong panel dimensions')
                # The drive lists from below Phone, whose free space changes with the logs written, to
                # the name of Apps, whose used space changes with the packages.
                region = im.convert('RGB').crop((0, 16, 132, 176) if label == 'config' else (0, 64, 132, 142))
            digest = hashlib.sha256(region.tobytes()).hexdigest()
            if digest == SCREENS[label]:
                return
            if record and deadline.expired():
                recorded.append(f'{label} {digest}')
                return
            require(not deadline.expired(), f'{label}: got {digest}, see {out}')
            time.sleep(.4)

    def press(key, count=1, ms=100):
        for _ in range(count):
            before = len(con.text())
            monitor(name, f'sendkey {key} {ms}')
            wait(con, r'sgold: \w+ release', before)
            time.sleep(.2)

    run(*EMU, 'start', name, '--device', f'siemens-{board}', '--flash', flash, '--rw', '--serial',
        '--sim', 'none')
    try:
        wait(con, 'input: END released', timeout=120)
        wait(con, 'fw89_main: ui 0', timeout=120)
        mounts = MOUNTS.findall(con.text())
        require(mounts == ['/data', '/cache', '/config'], f'unexpected mounts {mounts}')
        emu.phone_sleep(name, 2)
        press('f2')  # Files
        if board == 'sl65':
            # This device has a square display. Test transitions on the live
            # listing without storing any of the owner's filenames in a golden.
            def body(label):
                emu.phone_sleep(name, 1)
                require(not re.search(FAULT, con.text()), con.text()[-400:])
                shot = path / f'{label}.png'
                run(*EMU, 'shot', name, shot)
                with Image.open(shot) as im:
                    require(im.size == (130, 130), 'wrong SL65 dimensions')
                    region = im.convert('RGB').crop((0, 16, 130, 130))
                    require(len(region.getcolors(130 * 130)) > 3, f'{label}: blank screen')
                    return hashlib.sha256(region.tobytes()).digest()

            drives = body('drives')
            press('kp_enter')
            extended = body('extended')
            press('0', ms=1050)
            press('down')
            press('kp_enter')
            compact = body('compact')
            press('0', ms=1050)
            press('down')
            press('kp_enter')
            gallery = body('gallery')
            press('0')
            marked = body('marked')
            press('1')
            other = body('other')
            require(len({drives, extended, compact, gallery, marked}) == 5,
                    'a view or mark did not change')
            # The second panel opens the same folder in the default extended view.
            require(other == extended, 'second panel did not open an independent list')
            press('1')
            require(body('returned') == marked, 'first panel lost marks or focus')
            press('f2')
            press('0', ms=1050)
            press('down')
            press('kp_enter')
            require(body('list') != gallery, 'view command did not return to list')
            return
        screen('drives')
        press('down', 2)
        press('kp_enter')
        screen('config')
        press('f2')
        screen('drives-config')
    finally:
        run(*EMU, 'stop', name)
    for line in recorded:
        print(f'record {line}')
    require(not recorded, f'screens recorded, check them by eye in {path}')


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--board', choices=['s66', 'sl65'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold')
    base = Path(os.environ['FW89_FULLFLASH_' + args.board.upper()]).read_bytes()
    image = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package(args.board, base, image, flash)
        exercise(args.name, flash, args.record, args.board)
    print('PASS SL65 Files views, marking and panels' if args.board == 'sl65' else
          'PASS S66 Files drives: Phone, Cache and Config; Config opens')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
