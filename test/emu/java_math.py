#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The VM's doubles and floats against the host's JDK (doc/java.md "Doubles"), debug image.

Runs test/java/math.jar (MathCLDC: CLDC 1.1's Math, Double and Float, the casts and the
arithmetic bytecodes on edge cases, each pass of it again once the VM's compiler has taken the
methods) twice on the phone: with the compiler (D80) and with /data/fw89var/java/nojit (interpreted
only). Each run must print what the same class prints on the host's JDK 8, bit for bit, except
sine, cosine and tangent, which may differ from the JDK's by one unit in the last place (the
JDK's Math may use the processor's instructions; the VM's are fdlibm's, as StrictMath), and no
pass may differ from the first.

  test/emu/java_math.py --board el71 [--name NAME] [--no-build]
"""

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
JDK = Path(os.environ.get('JDK_DIR', '/usr/lib/jvm/java-8-openjdk-amd64'))
JAR = ROOT / 'test/java/math.jar'
ANSI = re.compile(r'\x1b\[[0-9;]*m')
LINE = re.compile(r'MathCLDC: (\S+) ([0-9a-f]{16})$')
ONE_ULP = ('sin[', 'cos[', 'tan[', 'sin2[', 'cos2[', 'tan2[', 'rotate[')


def results(text):
    values, strings, summary = {}, [], None
    for line in text.splitlines():
        line = ANSI.sub('', line).strip()
        i = line.find('MathCLDC: ')
        if i < 0:
            continue
        line = line[i:]
        m = LINE.match(line)
        if m:
            values[m.group(1)] = int(m.group(2), 16)
        elif ' =' in line:
            strings.append(line)
        elif ' passes, ' in line:
            summary = line
    return values, strings, summary


def ordered(bits):
    """A double's bits as an integer that counts in ulps across zero."""
    v = struct.unpack('<q', struct.pack('<Q', bits))[0]
    return v if v >= 0 else -(v & 0x7fffffffffffffff)


def compare(want, got):
    """What differs between the host's results and the phone's, one line each."""
    wv, ws, _ = want
    gv, gs, summary = got
    bad = []
    if not summary or not re.search(r' 0 differ;', summary):
        bad.append(f'passes: {summary}')
    for name, w in wv.items():
        g = gv.get(name)
        if g is None:
            bad.append(f'{name}: missing')
        elif g != w and not (name.startswith(ONE_ULP) and abs(ordered(g) - ordered(w)) <= 1):
            bad.append(f'{name}: {g:016x}, JDK {w:016x}')
    missing = set(ws) - set(gs)
    for s in ws:
        if s in missing:
            got_s = [x for x in gs if x.split(' =')[0] == s.split(' =')[0]]
            bad.append(f'{s} on the JDK, {got_s[0] if got_s else "missing"} on the phone')
    return bad


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name', help='emulator instance (default: java-math-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    board, name = a.board, a.name or f'java-math-{a.board}'
    work = ROOT / 'build/check' / name
    failures = []

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)

    def serial(*args):
        return run([PY, 'tools/emu/emu.py', 'serial', name] + list(args)).returncode == 0

    def check(ok, what, details=()):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        for d in list(details)[:40]:
            print(f'  {d}', flush=True)
        if not ok:
            failures.append(what)

    java = JDK / 'bin/java'
    if not java.exists():
        print(f'SKIP {board}: java-math: no JDK 8 at {JDK}')
        sys.exit(77)
    host = run([java, '-cp', JAR, 'MathCLDC'], capture_output=True, text=True)
    want = results(host.stdout)
    if host.returncode != 0 or not want[2]:
        sys.exit(f'FAIL {board}: java-math: MathCLDC failed on the host JDK')

    if not a.no_build:
        if run([PY, 'tools/fw89.py', 'build', '--board', board, '--debug']).returncode != 0:
            sys.exit(f'FAIL {board}: java-math: the build failed')
    shutil.rmtree(work, ignore_errors=True)
    data = work / 'data'
    (data / 'Java').mkdir(parents=True)
    # The folder of the nojit switch; javad makes it only for a MIDlet's record stores.
    (data / 'fw89var' / 'java').mkdir(parents=True)
    for f in ('math.jar', 'math.jad'):
        shutil.copyfile(ROOT / 'test/java' / f, data / 'Java' / f)
    flash_bin = work / 'flash.bin'
    if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--debug', '--data-dir', data,
            '--no-samples', '--out', flash_bin]).returncode != 0:
        sys.exit(f'FAIL {board}: java-math: the flash failed (is FW89_FULLFLASH_'
                 f'{board.upper()} set?)')
    log = ROOT / 'build/run' / name / 'serial.log'
    run([PY, 'tools/emu/emu.py', 'start', name, '--device', f'siemens-{board}', '--flash',
         flash_bin, '--serial'])
    try:
        serial('--expect', 'input: END released', '--timeout', '120')
        emu.phone_sleep(name, 3)
        for mode, touch in (('compiler', None), ('interpreter', 'touch')):
            if touch:
                serial('--send', r'fw89 fs touch /data/fw89var/java/nojit\n', '--expect',
                       'fs: touch /data/fw89var/java/nojit ok', '--timeout', '10')
            start = log.stat().st_size
            got = serial('--send', r'fw89 java run math.jar MathCLDC\n',
                         '--expect', r'javad: .* (exited|failed) -?\d+ in \d+ ms|arm_dataabort',
                         '--timeout', '180')
            text = log.read_bytes()[start:].decode('utf-8', 'replace')
            if 'arm_dataabort' in text:
                check(False, f'java-math: {mode}: the phone stopped (a data abort)')
                break
            phone = results(text)
            print(f'java-math: {mode}: {phone[2]}', flush=True)
            bad = compare(want, phone)
            check(got and 'MathCLDC exited 0 in ' in text and not bad,
                  f'java-math: {mode}: {len(phone[0])} values and {len(phone[1])} strings '
                  f'as on the JDK ({len(bad)} differ)', bad)
    finally:
        run([PY, 'tools/emu/emu.py', 'stop', name])
    for f in failures:
        print(f'FAIL {board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {board}: java-math')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
