#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Java speed in the emulator (doc/java.md, "Speed"), on the debug image.

  test/emu/java_bench.py --board B [--name N] [--no-build] [--timing default|memory|icount]
                         [--jar PATH --shot-after S] [--profile N] [--profile-after S] [--flag-file NAME]
                         [--profile-from REGEX] [--profile-until REGEX] [--settle S] [--pcs FILE]

Without --jar: runs test/java/bench.jar ("fw89 j2me run bench") and prints its "Bench: ..."
lines, each test's time by the phone's clock. It passes when the run ends with its total and the
hash of the scene drawn with every primitive is SCENE (the JDK's result for the same Java code,
with test/host/java's natives) and the PNG decoder's checks pass. With --jar: runs that jar (for example the
owner's JBenchmark, which is never committed) and takes a screenshot every 10 s of wall time
up to --shot-after seconds into build/run/<name>/ (bench-NNN.png): a benchmark that shows its
results on the screen is read from the last one; one that prints "Bench: total" (the format of
bench.jar) ends there.

--timing: "default" (the emulator counts ARM9E cycles at the CPU's clock), "memory" (adds the
emulator's memory cost model, PMB887X_MEMORY_TIMING=1: the closer to the phone) or "icount"
(one instruction every 8 ns). Compare builds in the same mode; none is the phone's speed.

--profile N: while the benchmark runs, samples the CPU's PC N times through the QEMU monitor
(every 5 ms of wall time, until --profile-until matches the console) and prints the hottest
symbols of the image's ELF (and the interpreter's bytecode templates). --pcs FILE keeps
the sampled PCs with their counts, to set beside a disassembly. For games, use
--profile-after S to skip the first S wall-clock seconds of loading and initialization.
To sample a single stage use its preceding and closing reports as console markers,
for example --profile-from "Bench: arcs" --profile-until "Bench: png ".
--samples-out FILE also writes the samples, "count address" per line, for the hot-code choice
of tools/sdk/fw89pkg.py hot (sdk/guide.md, "Hot code").
Exit 77 when the fullflash is not set.
"""

import argparse
import bisect
import collections
import os
import re
import shutil
import socket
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
SCENE = '3781214b'
OUTSIDE = '<outside linked code>'


def symbols(elf):
    # Do not assign dynamic code in the VM heap to the last linker veneer.
    sections = subprocess.run(['arm-none-eabi-objdump', '-h', '-w', str(elf)],
                              capture_output=True, text=True, check=True).stdout
    code = []
    for line in sections.splitlines():
        fields = line.split()
        if len(fields) > 7 and 'CODE' in fields[7:]:
            start = int(fields[3], 16)
            code.append((start, start + int(fields[2], 16)))
    out = subprocess.run(['arm-none-eabi-nm', '-n', '-C', str(elf)], capture_output=True,
                         text=True, check=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3 and parts[1] in 'tTwW':
            addr = int(parts[0], 16)
            if any(start <= addr < end for start, end in code):
                addrs.append(addr)
                names.append(parts[2])
    for _, end in code:
        i = bisect.bisect_left(addrs, end)
        addrs.insert(i, end)
        names.insert(i, OUTSIDE)
    return addrs, names


class Monitor:
    """One connection to the QEMU monitor for the whole run: a process per sample (emu.py mon)
    takes a sample every few hundred milliseconds, this one every few."""

    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.settimeout(10)
        self.s.connect(str(path))
        self.read()

    def read(self):
        buf = b''
        while not buf.endswith(b'(qemu) '):
            chunk = self.s.recv(65536)
            if not chunk:
                break
            buf += chunk
        return buf.decode(errors='replace')

    def command(self, line):
        self.s.sendall((line + '\n').encode())
        return self.read()

    def close(self):
        self.s.close()


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 's68'))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--pcs', type=Path, help='write every sampled PC and its count to this file')
    p.add_argument('--timing', choices=('default', 'memory', 'icount'), default='default')
    p.add_argument('--jar', type=Path)
    p.add_argument('--shot-after', type=int, default=240)
    p.add_argument('--profile', type=int, default=0, metavar='N')
    p.add_argument('--samples-out', type=Path, metavar='FILE')
    p.add_argument('--settle', type=float, default=0, metavar='S',
                   help='extra wall-clock seconds to wait after test-cfg before launching Java')
    p.add_argument('--profile-after', type=float, default=0, metavar='S')
    p.add_argument('--profile-from', metavar='REGEX',
                   help='start sampling when the console matches (e.g. "Bench: floats")')
    p.add_argument('--profile-until', metavar='REGEX',
                   help='stop sampling when the console matches (e.g. "Bench: strings")')
    p.add_argument('--flag-file', action='append', default=[], metavar='NAME',
                   help='an empty file NAME in /data/fw89var/java (nojit, jazelle, nojazelle)')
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
        (data / 'Java').mkdir()
        (data / 'fw89var' / 'java').mkdir(parents=True)
        jars = [ROOT / 'test/java/bench.jar', ROOT / 'test/java/bench.jad']
        if a.jar:
            jars = [a.jar] + [j for j in [a.jar.with_suffix('.jad')] if j.exists()]
        for f in jars:
            shutil.copyfile(f, data / 'Java' / f.name)
        for flag in a.flag_file:
            (data / 'fw89var' / 'java' / flag).write_bytes(b'')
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
    mon = None
    try:
        def serial(*args):
            return run([PY, 'tools/emu/emu.py', 'serial', name] + list(args)).returncode == 0

        serial('--expect', 'input: END released', '--timeout', '180')
        emu.phone_sleep(name, 3)
        serial('--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
        if a.settle > 0:
            emu.phone_sleep(name, a.settle)
        start = log.stat().st_size
        target = a.jar.stem if a.jar else 'bench'
        serial('--send', f'fw89 j2me run {target}' + r'\n', '--timeout', '3')
        begin = time.monotonic()
        # --profile holds the monitor, through which the phone's time is read: the host's then.
        deadline = emu.PhoneDeadline(name, a.shot_after if a.jar else 900,
                                     slack=1 if a.profile else emu.HOST_SLACK)
        shot_at = begin + 10
        n = 0
        while not deadline.expired():
            text = ANSI.sub('', log.read_bytes()[start:].decode('utf-8', 'replace'))
            if 'Bench: total' in text or 'Bench: failed' in text:
                break
            if a.jar and time.monotonic() >= shot_at:
                # emu.py shot needs exclusive access to the same monitor.
                if mon is not None:
                    mon.close()
                    mon = None
                run([PY, 'tools/emu/emu.py', 'shot', name, ROOT / 'build/run' / name /
                     f'bench-{n:03d}.png'])
                n += 1
                shot_at += 10
            if a.profile and time.monotonic() >= begin + a.profile_after and \
                    sum(samples.values()) < a.profile and \
                    not (a.profile_until and re.search(a.profile_until, text)):
                if a.profile_from and not re.search(a.profile_from, text):
                    time.sleep(0.005)
                    continue
                if mon is None:
                    mon = Monitor(ROOT / 'build/run' / name / 'mon.sock')
                m = re.search(r'R15=([0-9a-f]{8})', mon.command('info registers'))
                if m:
                    samples[int(m.group(1), 16)] += 1
                time.sleep(0.005)
                continue
            time.sleep(0.5)
        text = ANSI.sub('', log.read_bytes()[start:].decode('utf-8', 'replace'))
        for line in text.splitlines():
            if 'Bench:' in line or 'javad:' in line or 'Exception' in line:
                print(line.strip())
    finally:
        if mon is not None:
            mon.close()
        run([PY, 'tools/emu/emu.py', 'stop', name])
    if samples and a.samples_out:
        a.samples_out.write_text(''.join(f'{c} {pc:#x}\n' for pc, c in sorted(samples.items())))
    if samples and a.pcs:
        a.pcs.write_text(''.join(f'{pc:08x} {c}\n' for pc, c in sorted(samples.items())))
    if samples:
        elf = ROOT / f'build/{board}-debug/fw89-{board}.elf'
        addrs, names = symbols(elf)
        by = collections.Counter()
        for pc, c in samples.items():
            i = bisect.bisect_right(addrs, pc) - 1
            by[names[i] if i >= 0 else OUTSIDE] += c
        total = sum(samples.values())
        print(f'profile: {total} samples')
        groups = collections.Counter()
        for sym, c in by.items():
            if re.match(r'(bc_impl_|interpreter_|shared_|L\d+$)', sym):
                groups['interpreter (generated)'] += c
            elif sym.startswith('JVM') or sym.startswith('_Z'):
                groups['VM runtime (C++)'] += c
            else:
                groups['other'] += c
        for g, c in groups.most_common():
            print(f'profile: {100 * c / total:5.1f}% [{g}]')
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
