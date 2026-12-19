#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FFmpeg as a library package (D111) in the emulator: the benchmark kit's first run.

Builds the debug image unless --no-build, then tools/sdk/ffmpeg_package.py's ffmpeg.elf and
ffmpeg-hot.elf from it, and a 4 s H.264 clip (the host's ffmpeg, a synthetic source). Boots with
them in /data/pkg, installs both from the terminal and runs "fw89 ffbench" on the clip: every
variant (built in, the package in apps flash, its hot code in SDRAM) decodes the same frames,
and the video service uses the package's functions (the resolver finds all of them). The installs
run with the EL71 chip's flash times ("fw89 flash-times", the emulator's flash finishes at once):
no heartbeat may lapse and the terminal shows the install's progress.
Prints the benchmark's lines; the emulator's times are not the phone's (doc/emu-gaps: uncached code costs
the same as cached), so nothing here judges speed. Serial log:
build/check/ffmpeg-package-<board>/serial.log.

  test/emu/ffmpeg_package_test.py --board el71|s75 [--name NAME] [--no-build]
"""
import argparse
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
GEN = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176'}
ANSI = re.compile(r'\x1b\[[0-9;]*m')
BAD = re.compile(r'assert|unclaimed|PANIC|up_assert|wdt: .*(missed|late|ran out)')
# M58PR512LE (EL71): a full write buffer and a block erase, typical (doc/hw/nor-flash.md fact 4).
FLASH_TIMES = r'fw89 flash-times 2048 1024\n'


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=tuple(GEN))
    p.add_argument('--name', help='emulator instance (default: ffmpeg-package-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    board, name = a.board, a.name or f'ffmpeg-package-{a.board}'
    out = ROOT / 'build/check' / f'ffmpeg-package-{board}'
    out.mkdir(parents=True, exist_ok=True)
    log_path = ROOT / 'build/run' / name / 'serial.log'
    failures = []

    def run(cmd):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT).returncode == 0

    def emu(*args):
        return run([PY, 'tools/emu/emu.py', *args])

    def lines():
        if not log_path.exists():
            return []
        return ANSI.sub('', log_path.read_bytes().decode('utf-8', 'replace')).splitlines()

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} ffmpeg-package: {what}', flush=True)
        if not ok:
            failures.append(what)

    def term(line, expect, timeout=60):
        emu('serial', name, '--send', f'fw89 terminal type {line}\\n', '--expect',
            r'terminal: (OK|FAIL)', '--timeout', '10')
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if any(re.search(expect, x) for x in lines()):
                return True
            time.sleep(0.5)
        return False

    if not a.no_build and not run([PY, 'tools/fw89.py', 'build', '--board', board, '--debug']):
        sys.exit(f'FAIL {board}: ffmpeg-package: the build failed')
    data = Path(tempfile.mkdtemp(prefix='ffmpeg-package-'))
    try:
        pkg = data / 'pkg'
        pkg.mkdir()
        if not run([PY, 'tools/sdk/ffmpeg_package.py', ROOT / f'build/{GEN[board]}-debug', pkg]):
            sys.exit(f'FAIL {board}: ffmpeg-package: the packages do not build')
        if not run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                    'testsrc2=size=320x240:rate=15:duration=4', '-c:v', 'libx264', '-profile:v',
                    'baseline', '-pix_fmt', 'yuv420p', pkg / 'clip.mp4']):
            sys.exit(f'FAIL {board}: ffmpeg-package: no clip (is ffmpeg with libx264 installed?)')
        flash = out / 'flash.bin'
        if not run([PY, 'tools/fw89.py', 'flash', '--board', board, '--debug', '--data-dir', data,
                    '--no-samples', '--out', flash]):
            sys.exit(f'FAIL {board}: ffmpeg-package: the flash failed')
        try:
            emu('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial', '--rw')
            ok = emu('serial', name, '--expect', 'input: END released', '--timeout', '150')
            time.sleep(3)
            emu('serial', name, '--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
            check(ok and emu('serial', name, '--send', r'fw89 terminal mirror\n', '--expect',
                             'terminal: OK', '--timeout', '15'), 'boots')
            emu('serial', name, '--send', FLASH_TIMES, '--expect', 'flash-times: program',
                '--timeout', '5')
            for n in ('ffmpeg', 'ffmpeg-hot'):
                check(term(f'install /data/pkg/{n}.elf', rf'terminal\| {n} installed', 600),
                      f'the terminal installs {n}.elf')
                steps = {x for x in lines() if re.search(rf'terminal\| installing {n}: \d+%', x)}
                check(len(steps) >= 3, f'the terminal shows {n}\'s progress ({len(steps)} steps)')
            emu('serial', name, '--send', r'fw89 flash-times 0 0\n', '--timeout', '3')
            emu('serial', name, '--send', r'fw89 ffbench /data/pkg/clip.mp4 3\n', '--expect',
                r'ffbench: done rc=', '--timeout', '900')
            text = lines()
            for x in text:
                if x.startswith(('ffbench', 'built-in', 'apps-')):
                    print(x, flush=True)
            frames = {m.group(1): int(m.group(2)) for x in text
                      if (m := re.match(r'(built-in|apps-flash|apps-hot) busy_median_ms=\d+ .*frames=(\d+)', x))}
            check(set(frames) == {'built-in', 'apps-flash', 'apps-hot'},
                  'ffbench measures all three variants')
            check(len(set(frames.values())) == 1 and 60 in frames.values(),
                  'every variant decodes the same 60 frames')
            check(any('ffbench: done rc=0' in x for x in text), 'ffbench ends without an error')
            bad = [x for x in text if BAD.search(x)]
            check(not bad, 'no assertion or unclaimed fault' + (f' ({bad[0]})' if bad else ''))
        finally:
            emu('stop', name)
            if log_path.exists():
                shutil.copyfile(log_path, out / 'serial.log')
    finally:
        shutil.rmtree(data, ignore_errors=True)
    print(f'{"FAIL" if failures else "PASS"} {board}: ffmpeg-package', flush=True)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
