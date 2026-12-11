#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance runs of /data (doc/tasks/T3.1-nor-littlefs.md) in the emulator, for one board.

Builds FW89's debug image (unless --no-build) and runs, each from the flash the previous one left:
  preload    a directory made here, written into the data region (littlefs: tools/mklfs and
             fw89img build-flash --data-image; sieffs: tools/fw89.py flash --data-fs sieffs
             --data-dir); the firmware must mount it without formatting and "fw89 fs check"
             every file;
  persist    "fw89 fs write" a few files, restart from the flash the emulator wrote, check them
             and the pre-loaded files again, remove one, restart, and see it gone;
  overhead   on an erased region: "fw89 fs df" after the format, after 100 files of 64 bytes,
             and after one 1 MiB file (each on a fresh format), printed as "overhead: ..." lines;
  rww        "fw89 rww": littlefs writes with every program and erase held busy longer than a
             tick while the tick runs from the fw partitions; no tick may be lost;
  powercut   --runs times: "fw89 fs stress" rewrites 8 files round-robin and, after each, saves
             the version in a lib/settings namespace (all through lib/safefile: a .tmp renamed
             over the file), the VM is stopped at a random moment (QEMU "stop"; the emulator,
             started with --rw, writes its flash file back in full when the VM stops), and the
             next boot from that flash runs "fw89 fs verify": every file and the settings, taken
             from the .tmp when a cut fell inside NuttX's unlink-then-rename, must hold the last
             version completed before the cut or the one in flight (the settings never the
             defaults once saved), and the file system must mount without formatting;
  verify     fw89img verify on the last flash: the kept regions are untouched, and the apps
             region (D43) is still erased.
  rate       only with --only: on an erased region (a fresh format), "fw89 fs rate" runs the
             stress pattern for --rate-seconds of phone time and prints the updates per second
             in each 5 s window (doc/hw/nor-flash.md, "metadata_max").
--data-fs sieffs runs the same steps on the phones' own file system (tools/fw89.py
--data-fs sieffs, build/<board>-sieffs-debug). Every instance is stopped. Prints
"PASS <board>: nor-data" or FAIL lines.

  test/emu/nor_data.py --board el71|s75 [--runs N] [--seed S] [--name N] [--no-build]
                       [--only STEP[,STEP]] [--rate-seconds S]
"""
import argparse
import json
import os
import random
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')
STEPS = ('preload', 'persist', 'overhead', 'rww', 'powercut', 'verify')
EXTRA_STEPS = ('rate',)
STRESS_FILES = 8


class Failure(Exception):
    pass


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], cwd=ROOT, check=True, **kw)


def emu(*args, check=True):
    r = subprocess.run(EMU + [str(a) for a in args], cwd=ROOT, capture_output=True, text=True)
    if check and r.returncode:
        raise Failure(f'emu.py {args[0]} {args[1]}: {(r.stdout + r.stderr).strip()[-300:]}')
    return r


def stream(seed, n):
    """The bytes "fw89 fs write PATH n seed" writes (services/init/src/data_test.c)."""
    s = (seed * 2654435761 + 0x9E3779B9) & 0xFFFFFFFF
    out = bytearray(n)
    for i in range(n):
        s ^= (s << 13) & 0xFFFFFFFF
        s ^= s >> 17
        s ^= (s << 5) & 0xFFFFFFFF
        out[i] = s & 0xFF
    return bytes(out)


class Board:
    def __init__(self, a, base):
        self.a = a
        self.base = base
        self.out = (ROOT / 'build' / f'{a.board}-sieffs-debug' if a.data_fs == 'sieffs'
                    else ROOT / 'build' / f'{a.board}-debug')
        self.name = a.name or f'nor-data-{a.board}' + ('-sieffs' if a.data_fs == 'sieffs' else '')
        self.run_dir = ROOT / 'build/run' / self.name
        self.work = ROOT / 'build' / (f'nor-data-{a.board}' + ('-sieffs' if a.data_fs == 'sieffs' else ''))
        self.serial_pos = 0
        self.running = False

    # --- instance ---------------------------------------------------------------------------

    def boot(self, flash):
        """Boots a copy of flash and waits for the console; returns the boot's "data:" lines."""
        emu('start', self.name, '--device', f'siemens-{self.a.board}', '--flash', flash,
            '--serial', '--rw')
        self.running = True
        self.serial_pos = 0
        if emu('wait', self.name, '--serial', r'fw89_main: bus OK', '--timeout', 120,
               check=False).returncode:
            raise Failure('no "fw89_main: bus OK"')
        prefixes = ('data:', 'sieffs:') if self.a.data_fs == 'sieffs' else ('data:',)
        return [ln for ln in self.serial().splitlines() if ln.startswith(prefixes)]

    def stop(self, cut=False, keep=True):
        """Stops the instance and returns a copy of its flash (keep), replacing the previous
        copy. cut: freeze the CPU first, mid-operation."""
        if not self.running:
            return None
        if cut:
            emu('mon', self.name, 'stop', check=False)
        emu('stop', self.name, check=False)
        self.running = False
        if not keep:
            return None
        kept = self.work / f'flash-run-{time.monotonic_ns()}.bin'
        shutil.copyfile(self.run_dir / 'flash.bin', kept)
        for old in self.work.glob('flash-run-*.bin'):
            if old != kept:
                old.unlink()
        return kept

    def serial(self):
        return (self.run_dir / 'serial.log').read_text(errors='replace').replace('\r', '')

    def cmd(self, line, done, timeout=120):
        """Sends "fw89 line" and returns the console output up to the line matching done."""
        start = len(self.serial())
        if emu('serial', self.name, '--send', f'fw89 {line}\\r', '--expect',
               rf'(?:{done}|fs: FAIL[^\r\n]*|rww: [^\r\n]*FAIL)\r?\n', '--timeout', timeout,
               check=False).returncode:
            raise Failure(f'"fw89 {line}": no answer in {timeout} s')
        text = self.serial()[start:]
        bad = [ln for ln in text.splitlines() if re.match(r'(fs|rww): .*FAIL', ln)]
        if bad:
            raise Failure(f'"fw89 {line}": {bad[0]}')
        return text

    def check_file(self, path, size, seed):
        out = self.cmd(f'fs check {path} {size} {seed}', r'fs: check \S+ \w+')
        if f'fs: check {path} ok' not in out:
            raise Failure(f'{path}: {re.search(r"fs: check (.*)", out).group(1)}')

    def df(self):
        m = re.search(r'fs: df blocks (\d+) used (\d+) bsize (\d+)', self.cmd('fs df', 'fs: df .*'))
        return int(m.group(2)), int(m.group(1)), int(m.group(3))

    # --- flashes ----------------------------------------------------------------------------

    def flash(self, data_dir=None):
        self.work.mkdir(parents=True, exist_ok=True)
        out = self.work / 'flash-built.bin'
        extra = []
        if self.a.data_fs == 'sieffs':
            run(FW89 + ['flash', '--board', self.a.board, '--data-fs', 'sieffs', '--debug',
                        '--no-samples', '--out', out] + (['--data-dir', data_dir] if data_dir else []))
            return out
        if data_dir:
            img = self.work / 'data.lfs'
            run(FW89 + ['mklfs', '--board', self.a.board, '--debug', '--dir', data_dir,
                        '--out', img])
            extra = ['--data-image', img]
        run([FW89IMG, 'build-flash', '--flashmap', self.out / 'gen/flashmap.json', '--base',
             self.base, '--image', self.out / f'fw89-{self.a.board}.img', '--out', out] + extra,
            stdout=subprocess.DEVNULL)
        return out

    # --- steps ------------------------------------------------------------------------------

    def preload(self, _flash):
        src = self.work / 'preload'
        shutil.rmtree(src, ignore_errors=True)
        (src / 'settings').mkdir(parents=True)
        self.preloaded = [('/data/settings/s%03d' % i, 40 + i * 9, 100 + i) for i in range(20)]
        self.preloaded.append(('/data/media.bin', 200000, 7))
        for path, size, seed in self.preloaded:
            (src / path[len('/data/'):]).write_bytes(stream(seed, size))
        data = self.boot(self.flash(src))
        if any('formatting' in ln for ln in data):
            raise Failure(f'the mklfs image did not mount: {data}')
        for f in self.preloaded:
            self.check_file(*f)
        print(f'preload: {len(self.preloaded)} files from the {self.a.data_fs} image mounted and '
              'checked', flush=True)
        return self.stop()

    def persist(self, flash):
        if not hasattr(self, 'preloaded'):
            self.preloaded = []
        self.boot(flash)
        files = [('/data/p1', 1, 11), ('/data/p2', 4096, 12), ('/data/p3', 300000, 13)]
        for path, size, seed in files:
            self.cmd(f'fs write {path} {size} {seed}', rf'fs: write {path} .*')
        flash = self.stop()
        data = self.boot(flash)
        if any('formatting' in ln for ln in data):
            raise Failure(f'formatted after a restart: {data}')
        for f in files + self.preloaded:
            self.check_file(*f)
        self.cmd('fs rm /data/p2', r'fs: rm .*')
        flash = self.stop()
        self.boot(flash)
        out = self.cmd('fs ls /data', r'fs: ls done')
        names = re.findall(r'fs: ls (\S+) ', out)
        if 'p2' in names or 'p1' not in names or 'p3' not in names:
            raise Failure(f'after rm and restart /data holds {names}')
        print(f'persist: {len(files)} written, restarted, checked; 1 removed, restarted, gone',
              flush=True)
        return self.stop()

    def overhead(self, _flash):
        erased = self.flash()
        lines = []
        for what, cmd in (('empty', None),
                          ('100 files of 64 bytes', ('fs fill /data/s 100 64', r'fs: fill .*')),
                          ('one 1 MiB file', ('fs write /data/big 1048576 3', r'fs: write .*'))):
            data = self.boot(erased)
            if not any('formatting' in ln for ln in data):
                raise Failure(f'an erased region mounted without a format: {data}')
            if cmd:
                self.cmd(*cmd, timeout=300)
            used, total, bsize = self.df()
            lines.append(f'overhead: {what}: {used} of {total} blocks of {bsize >> 10} KiB '
                         f'({used * bsize >> 10} KiB)')
            self.stop(keep=False)
        for ln in lines:
            print(ln, flush=True)
        return None

    def rww(self, flash):
        self.boot(flash)
        out = self.cmd('rww 5', r'rww: .*(OK|FAIL)', timeout=300)
        line = re.search(r'rww: .*', out).group(0)
        print(line, flush=True)
        if not line.endswith('OK'):
            raise Failure(line)
        return self.stop()

    def powercut(self, flash):
        rng = random.Random(self.a.seed)
        # Last completed version per stress file; None: never written.
        last = [None] * STRESS_FILES
        last_settings = None
        self.boot(flash)
        stats = {'new': 0, 'old': 0, 'tmp': 0, 'snew': 0, 'sold': 0, 'stmp': 0}
        for n in range(1, self.a.runs + 1):
            start = len(self.serial())
            emu('serial', self.name, '--send', f'fw89 fs stress {STRESS_FILES}\\r', '--expect',
                r'fs: stress start \d+\r?\n', '--timeout', 60)
            time.sleep(rng.uniform(0.3, 4.0))
            flash = self.stop(cut=True)
            done = [int(i) for i in re.findall(r'fs: stress (\d+)\n', self.serial()[start:])]
            begun = int(re.search(r'fs: stress start (\d+)', self.serial()[start:]).group(1))
            inflight = (done[-1] + 1) if done else begun
            for i in done:
                last[i % STRESS_FILES] = i
            if done:
                last_settings = done[-1]

            data = self.boot(flash)
            if any('formatting' in ln or 'FAIL' in ln for ln in data):
                raise Failure(f'cut {n}: /data did not mount after the cut: {data}')
            out = self.cmd(f'fs verify {STRESS_FILES}', r'fs: verify done .*')
            got, tmp = {}, set()
            for k, v, t in re.findall(r'fs: verify (\d+) (\S+)( tmp)?\n', out):
                got[int(k)] = v
                if t:
                    tmp.add(int(k))
            stats['tmp'] += len(tmp)
            m = re.search(r'fs: verify settings (\S+)( tmp)?\n', out)
            if not m:
                raise Failure(f'cut {n}: no "fs: verify settings" line')
            sv, stmp = m.group(1), bool(m.group(2))
            want = {str(last_settings) if last_settings is not None else 'default',
                    str(inflight)}
            if sv not in want:
                raise Failure(f'cut {n}: settings hold {sv}, expected one of {sorted(want)}')
            snew = sv == str(inflight)
            stats['snew' if snew else 'sold'] += 1
            stats['stmp'] += stmp
            if sv != 'default':
                last_settings = int(sv)
            for k in range(STRESS_FILES):
                want = {str(last[k]) if last[k] is not None else 'missing'}
                if inflight % STRESS_FILES == k:
                    want.add(str(inflight))
                if got.get(k) not in want:
                    raise Failure(f'cut {n}: file {k} holds {got.get(k)}, expected one of '
                                  f'{sorted(want)} (in flight: {inflight})')
                if got[k] != 'missing':
                    last[k] = int(got[k])
            k = inflight % STRESS_FILES
            stats['new' if got[k] == str(inflight) else 'old'] += 1
            print(f'powercut {n}: {len(done)} rewrites, cut during version {inflight}: '
                  f'{"new" if got[k] == str(inflight) else "old"} version kept'
                  f'{" (from its .tmp: the rename was cut)" if k in tmp else ""}; settings '
                  f'{"new" if snew else "old"}{" from their .tmp" if stmp else ""}', flush=True)
        self.cmd('fs df', 'fs: df .*')
        print(f'powercut: {self.a.runs} cuts, every file old or new '
              f'(in-flight file: new {stats["new"]}, old {stats["old"]}; '
              f'{stats["tmp"]} found only as .tmp); settings old or new, never the defaults '
              f'(new {stats["snew"]}, old {stats["sold"]}, {stats["stmp"]} from .tmp)', flush=True)
        return self.stop()

    def rate(self, _flash):
        self.boot(self.flash())
        secs = self.a.rate_seconds
        t0 = time.monotonic()
        out = self.cmd(f'fs rate {secs} {STRESS_FILES}', r'fs: rate done .*', timeout=secs * 20)
        wall = time.monotonic() - t0
        windows = [(int(t), int(n)) for t, n in re.findall(r'fs: rate (\d+) s (\d+)\n', out)]
        total, ms = map(int, re.search(r'fs: rate done (\d+) in (\d+) ms', out).groups())
        per_s = ' '.join(f'{n / 5:g}' for _, n in windows)
        print(f'rate: updates per second in 5 s windows of phone time: {per_s}', flush=True)
        print(f'rate: {total} updates in {ms / 1000:.1f} s of phone time ({wall:.0f} s wall); '
              f'first window {windows[0][1] / 5:g}/s, last {windows[-1][1] / 5:g}/s', flush=True)
        self.stop(keep=False)
        return None

    def verify(self, flash):
        run([FW89IMG, 'verify', '--flashmap', self.out / 'gen/flashmap.json', '--base', self.base,
             '--flash', flash])
        print('verify: fw89img verify passed on the last flash', flush=True)
        fmap = json.loads((self.out / 'gen/flashmap.json').read_text())
        apps = next(r for r in fmap['flash']['region'] if r['kind'] == 'apps')
        with open(flash, 'rb') as f:
            f.seek(apps['start'] - fmap['flash']['base'])
            if f.read(apps['size']).strip(b'\xff'):
                raise Failure('the apps region was written')
        print('verify: the apps region is still erased', flush=True)
        return flash


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: nor-data-<board>)')
    p.add_argument('--data-fs', choices=['littlefs', 'sieffs'], default='littlefs',
                   help='the file system on /data (default: littlefs)')
    p.add_argument('--runs', type=int, default=20, help='power cuts (default 20)')
    p.add_argument('--seed', type=int, help='seed for the cut times (default: random, printed)')
    p.add_argument('--no-build', action='store_true', help='use the existing debug image')
    p.add_argument('--only', help=f'comma-separated steps of {",".join(STEPS + EXTRA_STEPS)}')
    p.add_argument('--rate-seconds', type=int, default=60,
                   help='phone seconds of the rate step (default 60)')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'nor_data: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if a.seed is None:
        a.seed = random.randrange(1 << 30)
    steps = a.only.split(',') if a.only else STEPS
    for s in steps:
        if s not in STEPS + EXTRA_STEPS:
            sys.exit(f'nor_data: unknown step {s}')
    print(f'nor_data: {a.board} {a.data_fs} steps {",".join(steps)} seed {a.seed}', flush=True)

    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'] +
            (['--data-fs', a.data_fs] if a.data_fs != 'littlefs' else []))
    b = Board(a, str(Path(base).resolve()))
    flash = None
    try:
        for s in steps:
            if flash is None and s != 'preload':
                flash = b.flash()
            nxt = getattr(b, s)(flash)
            if nxt is not None:
                flash = nxt
        failure = None
    except Failure as e:
        failure = str(e)
    finally:
        b.stop(keep=False)
    if failure:
        print(f'FAIL {a.board}: {failure}')
        print(f'FAIL {a.board}: nor-data (seed {a.seed})')
        sys.exit(1)
    print(f'PASS {a.board}: nor-data')


if __name__ == '__main__':
    main()
