#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The S66 FFmpeg benchmark kit in the emulator (D111): the release image with ffmpeg.elf,
ffmpeg-hot.elf, ffbench.elf and Video (its engine) preinstalled in the apps area (fw89.py flash
--package). A 2 s QCIF clip goes into /data/Videos/ffbench in the flash copy
(sieffsimg; the emulated S66 has no card); the main menu's Apps opens the installed ffbench app, which decodes the clip
with both packages and ends with "ffbench: done rc=0": the store relinked nothing, the video
service resolved both packages, and both decode the same frames. The emulator's times are not
the phone's. Serial log: build/check/sgold-ffbench/serial.log.

  test/emu/sgold_ffbench.py --board s66 [--name NAME] [--no-build]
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

from sgold_full import PARTS, SECTOR, Console, EMU, blocks, build_mksieffs, require, run, wait
from sgold_shell import ROOT, monitor
import emu  # noqa: E402  (on the path through sgold_full)


def put(flash, tmp, clip):
    """The clip into the stock /data (FFS) of the flash copy, as sgold_full.ffs reads it."""
    runs = next(part[4] for part in PARTS if part[0] == 'FFS')
    offsets = list(blocks(*runs))
    table = tmp / 'map'
    table.write_text(''.join(f'{b:x}\n' for b in offsets))
    env = {k: v for k, v in os.environ.items() if not k.startswith('SIEFFSIMG_')}
    env['SIEFFSIMG_MAP'] = str(table)
    base = [build_mksieffs(), flash, '0', str(SECTOR), str(len(offsets)), 'SGOLD', 'FFS', '1024']
    # SGOLD edits go to a new image (SIEFFSIMG_SGOLD_OUT), which then is the flash.
    for cmd in (['mkdir', '/Videos'], ['mkdir', '/Videos/ffbench'],
                ['put', '/Videos/ffbench/qcif.mp4', clip]):
        edited = tmp / 'edited.bin'
        env['SIEFFSIMG_SGOLD_OUT'] = str(edited)
        r = subprocess.run([str(x) for x in base + cmd], env=env, capture_output=True, text=True)
        if cmd[0] == 'mkdir' and '-> -4' in r.stderr:  # the stock has /Videos already
            continue
        require(r.returncode == 0, f'sieffsimg {cmd}: {r.stderr[-300:]}')
        edited.replace(flash)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=['s66'], default='s66')
    p.add_argument('--name', default='sgold-ffbench')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    out = ROOT / 'build/check/sgold-ffbench'
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT / 'tmp') as tmp:
        tmp = Path(tmp)
        pkgs = tmp / 'pkg'
        run(sys.executable, 'tools/sdk/ffmpeg_package.py', 'build/sgold-132x176', pkgs)
        clips = tmp / 'Videos'
        (clips / 'ffbench').mkdir(parents=True)
        run('ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=15:duration=2',
            '-c:v', 'mpeg4', '-pix_fmt', 'yuv420p', clips / 'ffbench/qcif.mp4')
        flash = tmp / 'flash.bin'
        run(sys.executable, 'tools/fw89.py', 'flash', '--board', 's66', '--out', flash, '--no-default-packages',
            *[a for n in ('ffmpeg', 'ffmpeg-hot', 'ffbench') for a in ('--package', pkgs / f'{n}.elf')],
            '--package', ROOT / 'build/sgold-132x176/packages/video.pkg89')
        put(flash, tmp, clips / 'ffbench/qcif.mp4')
        con = Console(a.name)
        run(*EMU, 'start', a.name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
            '--sim', 'none')
        try:
            wait(con, 'fw89_main: ui 0', timeout=90)
            wait(con, 'input: END released', timeout=60)
            store = wait(con, r'store: (\d+) modules', timeout=30)
            require(store.group(1) == '6', f'store: {store.group(0)}')

            def press(key):
                before = len(con.text())
                monitor(a.name, f'sendkey {key} 100')
                wait(con, r'sgold: \w+ release', before)
                time.sleep(.3)
            start = len(con.text())
            emu.phone_sleep(a.name, 3)
            press('down')      # on the home screen: lights the screen if powerd turned it off
            press('f4')        # End: home, whatever the first key did
            press('kp_enter')  # the main menu
            press('7')         # Apps
            emu.phone_sleep(a.name, 3)  # the stock's Java programs join the list
            subprocess.run([*EMU, 'shot', a.name, out / 'apps.png'], check=True, stdout=subprocess.DEVNULL)
            press('down')      # past CocktailManager and EmergencyPhonebook
            press('down')
            press('kp_enter')  # ffbench
            done = wait(con, r'ffbench: done rc=(-?\d+)', start, timeout=900)
            for line in con.text()[start:].splitlines():
                if line.startswith('ffbench:'):
                    print(line, flush=True)
            require(done.group(1) == '0', f'ffbench ended with rc={done.group(1)}')
            require(re.search(r'ffbench: qcif\.mp4: \d+ / \d+ ms', con.text()), 'no summary line')
        finally:
            run(*EMU, 'stop', a.name)
            if con.log.exists():
                shutil.copyfile(con.log, out / 'serial.log')
    print('PASS S66 ffbench', flush=True)


if __name__ == '__main__':
    try:
        main()
    except (subprocess.CalledProcessError, ValueError) as e:
        print(f'FAIL {e}', flush=True)
        sys.exit(1)
