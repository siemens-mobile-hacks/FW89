#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Java speed in the emulator (doc/java.md, "Speed"), on the debug image.

  test/emu/java_bench.py --board B [--name N] [--no-build] [--timing default|memory|icount]
                         [--jar PATH --shot-after S] [--profile N]

Without --jar: runs test/java/bench.jar ("fw89 j2me run bench") and prints its "Bench: ..."
lines, each test's time by the phone's clock. It passes when the run ends with its total and the
hash of the scene drawn with every primitive is SCENE (the JDK's result for the same Java code,
with test/host/java's natives) and the PNG decoder's checks pass. With --jar: runs that jar (for example the
owner's JBenchmark, which is never committed) and takes a screenshot every 10 s of wall time
up to --shot-after seconds into build/run/<name>/ (bench-NNN.png): a benchmark that shows its
results on the screen is read from the last one.

--timing: "default" (the emulator counts ARM9E cycles at the CPU's clock), "memory" (adds the
emulator's memory cost model, PMB887X_MEMORY_TIMING=1: the closer to the phone) or "icount"
(one instruction every 8 ns). Compare builds in the same mode; none is the phone's speed.

--profile N: while the benchmark runs, samples the CPU's PC N times through the QEMU monitor
and prints the hottest symbols of the image's ELF (and the interpreter's bytecode templates).
Exit 77 when the fullflash is not set.
"""

import argparse
import bisect
import collections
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
ANSI = re.compile(r'\x1b\[[0-9;]*m')
SCENE = '3781214b'


def symbols(elf):
    out = subprocess.run(['arm-none-eabi-nm', '-n', '-C', str(elf)], capture_output=True,
                         text=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3 and parts[1] in 'tTwW':
            addrs.append(int(parts[0], 16))
            names.append(parts[2])
    return addrs, names


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 's68'))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--timing', choices=('default', 'memory', 'icount'), default='default')
    p.add_argument('--jar', type=Path)
    p.add_argument('--shot-after', type=int, default=240)
    p.add_argument('--profile', type=int, default=0, metavar='N')
    a = p.parse_args()
    board = a.board
    name = a.name or f'java-bench-{board}'
    var = f'FW89_FULLFLASH_{board.upper()}'
    if not os.environ.get(var):
        print(f'SKIP {board}: java-bench: {var} is not set')
        return 77

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)

    if not a.no_build and run([PY, 'tools/fw89.py', 'build', '--board', board, '--debug']).returncode:
        sys.exit(f'FAIL {board}: java-bench: the build failed')
    flash_bin = ROOT / 'build/check' / name / 'flash.bin'
    flash_bin.parent.mkdir(parents=True, exist_ok=True)
    data = Path(tempfile.mkdtemp(prefix='java-bench-'))
    try:
        (data / 'java').mkdir()
        jars = [ROOT / 'test/java/bench.jar', ROOT / 'test/java/bench.jad']
        if a.jar:
            jars = [a.jar] + [j for j in [a.jar.with_suffix('.jad')] if j.exists()]
        for f in jars:
            shutil.copyfile(f, data / 'java' / f.name)
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--debug', '--data-dir', data,
                '--no-samples', '--out', flash_bin]).returncode:
            sys.exit(f'FAIL {board}: java-bench: the flash failed')
    finally:
        shutil.rmtree(data, ignore_errors=True)

    env = dict(os.environ)
    extra = []
    if a.timing == 'memory':
        env['PMB887X_MEMORY_TIMING'] = '1'
    elif a.timing == 'icount':
        extra = ['--icount', 'shift=3,sleep=off']
    log = ROOT / 'build/run' / name / 'serial.log'
    run([PY, 'tools/emu/emu.py', 'start', name, '--device', f'siemens-{board}', '--flash',
         flash_bin, '--serial'] + extra, env=env)
    samples = collections.Counter()
    try:
        def serial(*args):
            return run([PY, 'tools/emu/emu.py', 'serial', name] + list(args)).returncode == 0

        serial('--expect', 'input: END released', '--timeout', '180')
        time.sleep(3)
        serial('--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
        start = log.stat().st_size
        target = a.jar.stem if a.jar else 'bench'
        serial('--send', f'fw89 j2me run {target}' + r'\n', '--timeout', '3')
        deadline = time.time() + (a.shot_after if a.jar else 900)
        shot_at = time.time() + 10
        n = 0
        while time.time() < deadline:
            text = ANSI.sub('', log.read_bytes()[start:].decode('utf-8', 'replace'))
            if not a.jar and ('Bench: total' in text or 'Bench: failed' in text):
                break
            if a.profile and len(samples) < a.profile * 10 and sum(samples.values()) < a.profile:
                out = subprocess.run([PY, 'tools/emu/emu.py', 'mon', name, 'info registers'],
                                     cwd=ROOT, capture_output=True, text=True).stdout
                m = re.search(r'R15=([0-9a-f]{8})', out)
                if m:
                    samples[int(m.group(1), 16)] += 1
                continue
            if a.jar and time.time() >= shot_at:
                run([PY, 'tools/emu/emu.py', 'shot', name, ROOT / 'build/run' / name /
                     f'bench-{n:03d}.png'])
                n += 1
                shot_at += 10
            time.sleep(0.5)
        text = ANSI.sub('', log.read_bytes()[start:].decode('utf-8', 'replace'))
        for line in text.splitlines():
            if 'Bench:' in line or 'javad:' in line or 'Exception' in line:
                print(line.strip())
    finally:
        run([PY, 'tools/emu/emu.py', 'stop', name])
    if samples:
        elf = ROOT / f'build/{board}-debug/fw89-{board}.elf'
        addrs, names = symbols(elf)
        by = collections.Counter()
        for pc, c in samples.items():
            i = bisect.bisect_right(addrs, pc) - 1
            by[names[i] if i >= 0 else hex(pc)] += c
        total = sum(samples.values())
        print(f'profile: {total} samples')
        for sym, c in by.most_common(40):
            print(f'profile: {100 * c / total:5.1f}% {sym}')
    if a.jar:
        return 0
    scene = re.search(r'Bench: scene ([0-9a-f]+)', text)
    ok = 'Bench: total' in text and scene is not None and scene.group(1) == SCENE and \
        'Bench: png-check ok' in text
    print(f'{"PASS" if ok else "FAIL"} {board}: java-bench: '
          f'scene {scene.group(1) if scene else "missing"} (want {SCENE}), '
          f'png-check {"ok" if "Bench: png-check ok" in text else "failed"}')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
