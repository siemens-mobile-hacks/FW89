#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89's Java VM in the emulator (doc/java.md), on the debug --java image.

Flashes build/<board>-debug-java/ (built by scripts/check.sh, or by itself with
tools/fw89.py build --board BOARD --debug --java) with test/java's jars, boots it and checks:
  - the CLDC program: "fw89 java run hello-cldc.jar HelloCLDC" prints its lines up to
    "HelloCLDC: exit 0", with the free memory after its collections, and javad reports
    "HelloCLDC exited 0";
  - a run that fails in the VM (a main class that does not exist) is reported "failed", and
    the next run works: the same program again;
  - the MIDlet: "fw89 j2me run hello" starts it, its canvas has the screen's size, and the
    phone's screen is test/emu/<board>/goldens/java-hello.png exactly (--update writes it);
    a digit key reaches it (presses 1 on the screen).
The instance is always stopped; the serial log is build/run/<name>/serial.log.

  test/emu/java_test.py --board el71 [--update] [--no-build]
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

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
GOLDENS = ROOT / 'test/emu'
SIZES = {'el71': (240, 320), 's75': (132, 176)}
ANSI = re.compile(r'\x1b\[[0-9;]*m')
CLDC_LINES = ['HelloCLDC: start', 'HelloCLDC: configuration CLDC-1.1', 'HelloCLDC: platform '
              'FW89 (phoneME CLDC HotSpot)', 'HelloCLDC: sqrt 2 = 1.4142135623730951',
              'HelloCLDC: STRING', 'HelloCLDC: exit 0']


def lines(path, start):
    return [line for line in ANSI.sub('', path.read_bytes()[start:].decode('utf-8', 'replace'))
            .splitlines() if line.strip()]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=sorted(SIZES))
    p.add_argument('--name', help='emulator instance (default: java-<board>)')
    p.add_argument('--update', action='store_true', help='write the golden')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    board, name = a.board, a.name or f'java-{a.board}'
    out = ROOT / f'build/{board}-debug-java'
    failures = []

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)

    def serial(*args):
        return run([PY, 'tools/emu/emu.py', 'serial', name] + list(args)).returncode == 0

    def mark():
        return (ROOT / 'build/run' / name / 'serial.log').stat().st_size

    def shot(path):
        return run([PY, 'tools/emu/emu.py', 'shot', name, path]).returncode == 0

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)

    if not a.no_build:
        env = dict(os.environ, FW89_FULLFLASH_EL71=os.environ.get('FW89_FULLFLASH_EL71', ''),
                   FW89_FULLFLASH_S75=os.environ.get('FW89_FULLFLASH_S75', ''))
        if run([PY, 'tools/fw89.py', 'build', '--board', board, '--debug', '--java'],
               env=env).returncode != 0:
            sys.exit(f'FAIL {board}: java: the --java build failed')
    data = Path(tempfile.mkdtemp(prefix='java-data-'))
    try:
        (data / 'java').mkdir()
        for f in (ROOT / 'test/java').iterdir():
            if f.suffix in ('.jar', '.jad'):
                shutil.copyfile(f, data / 'java' / f.name)
        flash = run([PY, 'tools/fw89.py', 'flash', '--board', board, '--debug', '--java',
                     '--data-dir', data, '--no-samples'])
        if flash.returncode != 0:
            sys.exit(f'FAIL {board}: java: the flash failed (is FW89_FULLFLASH_'
                     f'{board.upper()} set?)')
        run([PY, 'tools/emu/emu.py', 'start', name, '--device', f'siemens-{board}', '--flash',
             out / 'flash.bin', '--serial'])
        try:
            serial('--expect', 'input: END released', '--timeout', '120')
            time.sleep(3)
            serial('--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')

            def program(main, want_exit):
                start = mark()
                got = serial('--send', f'fw89 java run hello-cldc.jar {main}' + r'\n',
                             '--expect', r'javad: .* (exited|failed) -?\d+ in \d+ ms',
                             '--timeout', '60')
                log = lines(ROOT / 'build/run' / name / 'serial.log', start)
                return got and log, log

            ok, log = program('HelloCLDC', True)
            check(ok and all(line in log for line in CLDC_LINES) and
                  any(re.fullmatch(r'HelloCLDC: free \d+ after gc, kept 299', l) for l in log) and
                  any('HelloCLDC exited 0 in ' in l for l in log), 'java: CLDC program')
            ok, log = program('NoSuch', False)
            check(ok and any('NoSuch failed' in l for l in log) and
                  any('NoClassDefFoundError' in l for l in log), 'java: a failed run is reported')
            ok, log = program('HelloCLDC', True)
            check(ok and 'HelloCLDC: exit 0' in log and any('HelloCLDC exited 0 in' in l
                                                           for l in log),
                  'java: the run after a failed one')

            start = mark()
            got = serial('--send', r'fw89 j2me run hello' + r'\n', '--expect', 'j2me: started',
                         '--timeout', '30')
            log = lines(ROOT / 'build/run' / name / 'serial.log', start)
            w, h = SIZES[board]
            check(got and any(l.startswith(f'HelloMIDlet: canvas {w}x{h} free') for l in log),
                  'java: MIDlet started')
            time.sleep(2.5)
            golden_dir = GOLDENS / board / 'goldens'
            tmp = ROOT / 'build/check' / f'java-{board}'
            tmp.mkdir(parents=True, exist_ok=True)
            actual = tmp / 'hello.png'
            check(shot(actual), 'java: screenshot')
            if a.update:
                golden_dir.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(actual, golden_dir / 'java-hello.png')
                print(f'wrote {golden_dir / "java-hello.png"}')
            check(run([PY, 'tools/emu/emu.py', 'compare', actual,
                       golden_dir / 'java-hello.png']).returncode == 0,
                  'java: the MIDlet screen is golden/java-hello.png')
            run([PY, 'tools/emu/emu.py', 'key', name, '5'])
            time.sleep(1)
            check(shot(tmp / 'hello-key.png'), 'java: screenshot after the key')
            check(run([PY, 'tools/emu/emu.py', 'compare', tmp / 'hello-key.png',
                       golden_dir / 'java-hello.png']).returncode != 0,
                  'java: the key changed the screen')
        finally:
            run([PY, 'tools/emu/emu.py', 'stop', name])
    finally:
        shutil.rmtree(data, ignore_errors=True)
    for f in failures:
        print(f'FAIL {board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {board}: java')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
