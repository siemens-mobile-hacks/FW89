#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""M3G (JSR-184) in the emulator (doc/java.md "M3G"), on the debug image.

  test/emu/java_m3g.py --board B [--name N] [--no-build] [--shots DIR] [--nojit]

Runs test/java/m3g.jar ("fw89 j2me run m3g") and prints its "M3G: ..." lines. It passes when
every check is ok, each frame's hash is the one in HASHES (frames are drawn into a 128x128
image, so they are the same on every phone) and the run ends. The frames per second are
printed, not judged: the emulator's speed is not the phone's (doc/java.md "Speed").
--shots DIR: screenshots during the two speed runs.
--nojit: with /data/fw89var/java/nojit (the interpreter only, D80).
Exit 77 when the fullflash is not set.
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
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
ANSI = re.compile(r'\x1b\[[0-9;]*m')
HASHES = {
    'immediate': 'ccb7a4c1',
    'world-0': '4ea6e31a',
    'world-750': 'ebe8a792',
    'world-1600': '6a1e617b',
}
CHECKS = ('properties', 'load', 'find', 'duplicate', 'animate', 'pick', 'pick-miss')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--shots', type=Path)
    p.add_argument('--nojit', action='store_true')
    a = p.parse_args()
    board = a.board
    name = a.name or f'java-m3g-{board}'
    var = f'FW89_FULLFLASH_{board.upper()}'
    if not os.environ.get(var):
        print(f'SKIP {board}: java-m3g: {var} is not set')
        return 77

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)

    if not a.no_build and run([PY, 'tools/fw89.py', 'build', '--board', board, '--debug']).returncode:
        sys.exit(f'FAIL {board}: java-m3g: the build failed')
    flash_bin = ROOT / 'build/check' / name / 'flash.bin'
    flash_bin.parent.mkdir(parents=True, exist_ok=True)
    data = Path(tempfile.mkdtemp(prefix='java-m3g-'))
    try:
        (data / 'Java').mkdir()
        (data / 'fw89var' / 'java').mkdir(parents=True)
        for f in ('m3g.jar', 'm3g.jad'):
            shutil.copyfile(ROOT / 'test/java' / f, data / 'Java' / f)
        if a.nojit:
            (data / 'fw89var' / 'java' / 'nojit').touch()
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--debug', '--data-dir', data,
                '--no-samples', '--out', flash_bin]).returncode:
            sys.exit(f'FAIL {board}: java-m3g: the flash failed')
    finally:
        shutil.rmtree(data, ignore_errors=True)

    log = ROOT / 'build/run' / name / 'serial.log'
    run([PY, 'tools/emu/emu.py', 'start', name, '--device', f'siemens-{board}', '--flash',
         flash_bin, '--serial'])
    try:
        def serial(*args):
            return run([PY, 'tools/emu/emu.py', 'serial', name] + list(args)).returncode == 0

        serial('--expect', 'input: END released', '--timeout', '180')
        emu.phone_sleep(name, 3)
        serial('--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
        start = log.stat().st_size
        serial('--send', r'fw89 j2me run m3g\n', '--timeout', '3')
        deadline = emu.PhoneDeadline(name, 600)
        shots = 0
        next_shot = time.time() + 20
        while not deadline.expired():
            text = ANSI.sub('', log.read_bytes()[start:].decode('utf-8', 'replace'))
            if 'M3G: done' in text:
                break
            if a.shots and 'M3G: hash world-1600' in text and time.time() >= next_shot:
                a.shots.mkdir(parents=True, exist_ok=True)
                run([PY, 'tools/emu/emu.py', 'shot', name, a.shots / f'{board}-{shots:02d}.png'])
                shots += 1
                next_shot = time.time() + 3
            time.sleep(0.5)
        text = ANSI.sub('', log.read_bytes()[start:].decode('utf-8', 'replace'))
        for line in text.splitlines():
            if 'M3G:' in line or 'Exception' in line or 'javad:' in line or 'Error' in line:
                print(line.strip())
    finally:
        run([PY, 'tools/emu/emu.py', 'stop', name])
    got = dict(re.findall(r'M3G: hash (\S+) ([0-9a-f]+)', text))
    checks = dict(re.findall(r'M3G: check (\S+) (\S+)', text))
    bad = [c for c in CHECKS if checks.get(c) != 'ok']
    bad += [f'hash {k} {got.get(k)} (want {v})' for k, v in HASHES.items() if got.get(k) != v]
    if 'M3G: done' not in text or 'M3G: failed' in text:
        bad.append('the run did not end well')
    print(f'{"PASS" if not bad else "FAIL"} {board}: java-m3g' + (': ' + ', '.join(bad) if bad else ''))
    return 0 if not bad else 1


if __name__ == '__main__':
    sys.exit(main())
