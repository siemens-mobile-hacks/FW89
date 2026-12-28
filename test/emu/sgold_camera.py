#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The Camera on SGOLD phones as far as the emulator goes, which models neither the bridges' camera side
nor a sensor (doc/emu-gaps/2026-12-27-sgold-bridges-without-camera.md). The debug image on a disposable
copy of each phone's stock:

  s66    a phone whose sensors don't answer: the app says so and closes, the bridge serves the screen
         again; a video of the test pattern decodes on the host, in both sizes and formats
  cx65   the narrow bridge's registers read back what was written, so a "sensor" is found that never
         gives a picture: no hang and no crash in the view, a photo and leaving
  sp65   no camera: the menu's Camera key does nothing

--gsm: the same while registered on the emulator's own cell. The phone must stay registered, layer 1 must miss
no frame, and the free memory with the Camera open is printed.

Pictures are tested on the host (test_sgold_camera) and by tools/re/sgold_camera_compare.py.

  test/emu/sgold_camera.py --board s66 --name N [--no-build] [--only s66,cx65] [--gsm]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from sgold_recorder import read_file
from sgold_shell import Console, EMU, FAULT, ROOT, default_apps, fullflash, monitor, require, run, wait

sys.path[:0] = [str(ROOT), str(ROOT / 'tools/emu')]
import emu  # noqa: E402
from tools.sgold.full import package  # noqa: E402

VIDEOS = [('0', 'mp4', 176, 144), ('1', 'mp4', 128, 96), ('0', 'avi', 176, 144)]


class Phone:
    def __init__(self, name, phone, flash, gsm):
        self.name, self.con = name, Console(name)
        run(*EMU, 'start', name, '--device', f'siemens-{phone}', '--flash', flash, '--rw', '--serial',
            *([] if gsm else ['--sim', 'none', '--gsm', 'off']))
        wait(self.con, r'input: END released', timeout=100)
        if gsm:
            wait(self.con, r'telephony: registered \d+-\d+ signal [1-9]', timeout=300)
        self.command('test-cfg trace=1 noanim=1', 'test-cfg: OK')

    def command(self, line, answer, timeout=30):
        start = len(self.con.text())
        run(*EMU, 'serial', self.name, '--send', f'fw89 {line}\\r')
        return wait(self.con, answer, start, timeout)

    def key(self, key, pattern, timeout=30):
        start = len(self.con.text())
        monitor(self.name, f'sendkey {key} 100')
        return wait(self.con, pattern, start, timeout)

    def menu(self):
        """The first key may only light the screen."""
        start = len(self.con.text())
        for _ in range(3):
            monitor(self.name, 'sendkey kp_enter 100')
            emu.phone_sleep(self.name, 1.5)
            if re.search(r'ui: shown menu', self.con.text()[start:]):
                return
        raise ValueError('no menu')


def stayed(phone):
    m = phone.command('telephony report', r'telephony: timing late_frame=(\d+) late_mid=(\d+) late_commit=(\d+)')
    text = phone.con.text()
    require(m[1] == '0', m[0])
    require(re.findall(r'telephony: (registered|searching|limited|no service|off)\b', text)[-1] == 'registered',
            'no longer registered')
    print(f'camera {phone.name}: {m[0]}', flush=True)


def videos(phone, work, gsm):
    out = []
    for size, kind, w, h in VIDEOS:
        m = phone.command(f'camera-record 3 {size} test 1 {kind}',
                          r'camera-record: (/data/\S+) (\d+) pictures[\s\S]*?camera-record: (PASS|FAIL) \S+', 120)
        require(m[3] == 'PASS' and int(m[2]) > 1, m[0])
        out.append((m[1], w, h))
    if gsm:
        stayed(phone)
    run(*EMU, 'stop', phone.name)
    for path, w, h in out:
        (work / 'file').unlink(missing_ok=True)
        data = read_file(work, ROOT / 'build/run' / phone.name / 'flash.bin', path.removeprefix('/data/'))
        file = work / Path(path).name
        file.write_bytes(data)
        got = subprocess.check_output(['ffprobe', '-v', 'error', '-count_frames', '-select_streams', 'v', '-show_entries',
                                       'stream=width,height,nb_read_frames', '-of', 'csv=p=0', file], text=True)
        size = [int(x) for x in got.strip().split(',')]
        require(size[:2] == [w, h] and size[2] > 1, f'{path}: {got}')
    return f'{len(out)} videos decode'


def exercise(name, case, base, image, tmp, gsm):
    work = tmp / case
    work.mkdir()
    flash = work / 'flash.bin'
    package(case, base.read_bytes(), image, flash)
    default_apps(flash)
    try:
        phone = Phone(name, case, flash, gsm)
        con = phone.con
        phone.menu()
        start = len(con.text())
        if case == 'sp65':
            monitor(name, 'sendkey 4 100')
            emu.phone_sleep(name, 3)
            require(not re.search(r'camera', con.text()[start:]), 'the Camera opened without a camera')
            result = 'no Camera in the menu'
        elif case == 's66':
            phone.key('4', r'ui: shown camera/\S*')
            wait(con, r'camera: none of the 2 sensors of this phone answers', start, 60)
            phone.key('f2', r'ui: shown menu', 60)
            result = 'no sensor: said so and closed, ' + videos(phone, work, gsm)
        else:
            phone.key('4', r'camera: viewfinder ready', 60)
            if gsm:
                emu.phone_sleep(name, 10)
                print(f'camera {case} open: ' + phone.command('heap', r'heap used=[^\r\n]*')[0], flush=True)
            phone.key('kp_enter', r'camera: saving failed', 60)
            phone.key('f2', r'ui: shown menu', 60)
            wait(con, r'camera: off, ', start, 30)
            result = 'no pictures: photo refused, closed'
            if gsm:
                stayed(phone)
        require(not re.search(FAULT, con.text()), 'fault')
    finally:
        subprocess.run([*EMU, 'stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
    return f'camera {case} {result}'


def main():
    cases = ('s66', 'cx65', 'sp65')
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('--board', choices=['s66'], required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--gsm', action='store_true')
    p.add_argument('--only', help='comma-separated phones')
    a = p.parse_args()
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
    dumps = {c: fullflash(c) for c in (a.only.split(',') if a.only else cases)}
    cases = [c for c, dump in dumps.items() if dump]
    if not cases:
        print('skipped: no fullflash')
        sys.exit(77)
    failures = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp, ThreadPoolExecutor() as pool:
        def one(case):
            try:
                return exercise(f'{a.name}-{case}', case, dumps[case], image, Path(tmp), a.gsm)
            except (OSError, ValueError, subprocess.CalledProcessError) as exc:
                failures.append(case)
                return f'camera {case} FAILED {exc}'
        for line in pool.map(one, cases):
            print(line, flush=True)
    require(not failures, f'{len(failures)} of {len(cases)}: {" ".join(failures)}')
    print(f'PASS {len(cases)} phones')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
