#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Stock parity of a RAM boot's FFS writes (doc/ramboot.md, "Writing the FFS"; D38 amended
2026-12-11): what FW89 writes to the phone's /data, the stock firmware finds, also after a power
cut in the middle of a write.

For one board, on a copy of the user's fullflash ($FW89_FULLFLASH_<BOARD>; the original is not
written):
  1. FW89's RAM-boot debug payload (build/<board>-ram-debug, as test/emu/ramboot_test.py loads
     it) writes /data/fw89-stock: files of 1,000, 60,000 and 1,500,000 bytes, a directory of three
     files, a file renamed and one deleted; then fills /data/fw89-stock-full with 64 KiB files until
     ENOSPC and removes it (/data's used space comes back); then starts a 2,000,000-byte file and
     the emulator is stopped part-way through it, as a battery pull (QEMU completes the flash
     writes it was given, so the copy holds every write up to that point).
  2. FW89 again on that flash: the volumes mount (the repairs are printed), every finished file
     reads back, one more file is written.
  3. The stock firmware on that flash: it boots to its idle screen and lists and reads
     /Data/fw89-stock over OBEX (test/emu/stock_view.mts, node-sie-ffs's harness): every file with
     its size, those of up to 64 KiB byte for byte; the renamed file under its new name only, the
     deleted one gone, the cut file gone or shorter than written, nothing else.
The stock idle screen the boot waits for is captured once per fullflash on a scratch copy
(build/cache/stock-ready/, never committed: it is the phone's own picture).

  test/emu/ramboot_stock_test.py --board el71|e71|s75|s68|c81 [--device D] [--name N] [--ballast KIB]
                                 [--no-build]

--device is the emulator board for every phase, the stock's too, for example
siemens-s75+spansion (tools/emu/emu.py, an S75 with the Spansion S29WS256N).
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'test/emu'))
import ramboot_test as rt  # noqa: E402

sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402

NSF = Path(os.environ.get('NODE_SIE_FFS', '/workspace/node-sie-ffs'))
STOCK_EMU = os.environ.get('SIE_FFS_E2E_EMU', emu.EMU)
READY_CACHE = ROOT / 'build/cache/stock-ready'
ESN_CACHE = ROOT / 'build/cache/esn'
DIR = '/fw89-stock'
GET_MAX = 65536
# (name, size, seed): fw89 fs write's stream (services/init/src/data_test.c)
FILES = [('/a.bin', 1000, 1), ('/mid.bin', 60000, 2), ('/big.bin', 1500000, 3)]
RENAMED = ('/old.bin', '/renamed.bin', 5000, 4)
GONE = ('/gone.bin', 3000, 5)
SUB = ('/sub', 3, 2000, 9000)  # fs fill DIR N SIZE MAX
CUT = ('/cut.bin', 2000000, 6)
CUT_AFTER_S = 0.3  # after the echo: the emulated flash takes the 2 MB in about 1.5 s
AFTER = ('/after.bin', 4000, 7)
FULL_DIR = '/data/fw89-stock-full'
# Seconds of phone time for filling /data; main() raises it for the emulator's AMD part, which
# takes the datasheet's program and erase times (ramboot_test.FILL_TIMEOUT).
FILL_TIMEOUT = 600


def rng(seed):
    """data_test.c's xorshift32 from seed_of(seed): yields the stream's 32-bit values."""
    x = (seed * 2654435761 + 0x9E3779B9) & 0xFFFFFFFF
    while True:
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        yield x


def stream(size, seed):
    g = rng(seed)
    return bytes(next(g) & 0xFF for _ in range(size))


def fill_sizes(n, size, maximum):
    g = rng(n)
    return [size + next(g) % (maximum - size + 1) if maximum > size else size for _ in range(n)]


def expected():
    """{path under DIR: (size, sha256 or None)}; directories (None, None)."""
    out = {}
    for name, size, seed in FILES + [RENAMED[1:]] + [AFTER]:
        out[name] = (size, hashlib.sha256(stream(size, seed)).hexdigest() if size <= GET_MAX else None)
    out[SUB[0]] = (None, None)
    for i, size in enumerate(fill_sizes(*SUB[1:])):
        out[f'{SUB[0]}/s{i:03d}'] = (size, hashlib.sha256(stream(size, i)).hexdigest())
    return out


def ready_screen(board, base):
    """The stock idle screen of base, captured on a scratch copy the first time."""
    sha = hashlib.sha256(Path(base).read_bytes()).hexdigest()
    png = READY_CACHE / f'{DEVICE or board}-{sha[:16]}.png'
    if png.exists():
        return png
    READY_CACHE.mkdir(parents=True, exist_ok=True)
    work = ROOT / 'build/run' / f'stock-ready-{board}'
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    copy = stock_copy(base, base, work)
    print(f'stock: capturing the idle screen of {Path(base).name}', flush=True)
    r = node('ready', board, copy, png)
    shutil.rmtree(work, ignore_errors=True)
    if not r.get('ok'):
        raise SystemExit(f'stock: no idle screen: {r.get("error")}')
    return png


def stock_copy(src, base, work):
    """src as work/ff.bin with the ESN sidecar of base (the emulator then needn't search)."""
    copy = work / 'ff.bin'
    shutil.copyfile(src, copy)
    sha = hashlib.sha256(Path(base).read_bytes()).hexdigest()
    if (ESN_CACHE / f'{sha}.esn').exists():
        shutil.copyfile(ESN_CACHE / f'{sha}.esn', str(copy) + '.esn')
    return copy


DEVICE = None  # --device
# The stock's emulator board (stock_view.mts: $STOCK_VIEW_DEVICE), set by main for --device.
STOCK_DEVICE = None


def node(*args, probe=None):
    env = dict(os.environ, SIE_FFS_E2E_EMU=STOCK_EMU)
    if STOCK_DEVICE:
        env['STOCK_VIEW_DEVICE'] = STOCK_DEVICE
    if probe:
        env['STOCK_VIEW_PROBE'] = probe
    r = subprocess.run([NSF / 'node_modules/.bin/tsx', ROOT / 'test/emu/stock_view.mts',
                        *map(str, args)], cwd=NSF, env=env, capture_output=True, text=True,
                       timeout=900)
    m = re.search(r'^\{.*\}\s*$', r.stdout, re.S | re.M)
    if not m:
        return {'ok': False, 'error': f'stock_view.mts: {r.stdout[-500:]} {r.stderr[-1500:]}'}
    return json.loads(m.group(0))


def start_fw89(name, board, flash, payload, failures):
    rt.run(rt.EMU + ['start', name, '--device', DEVICE or f'siemens-{board}', '--flash', flash, '--rw',
                     '--serial', '--wait-serial'])
    text = rt.boot(name, payload, rt.SPEED['fw89'], rt.UI_UP, 240, failures)
    if not re.search(r"data: /data /cache /config the phone's FFS, READ-WRITE", text):
        failures.append(f'{name}: no "data: ... READ-WRITE" line')
    for m in re.finditer(r'sieffs: (\d+) blocks of \d+ KiB, (\d+) records, (\d+) repaired', text):
        print(f'{name}: volume of {m[1]} blocks, {m[2]} records, {m[3]} repaired', flush=True)
    return text


def fs(name, args, failures, timeout=300):
    return rt.expect(name, f'fw89 fs {args}', r'fs: (\w+ [^\r\n]*ok[^\r\n]*|FAIL[^\r\n]*|check '
                     r'[^\r\n]*|tree done[^\r\n]*|ls done)\r?\n', failures, timeout)


def last(serial, pattern, mark):
    m = re.findall(pattern, serial.read_text(errors='replace')[mark:])
    return m[-1] if m else None


def phase_write(a, name, payload, failures):
    rundir = ROOT / 'build/run' / name
    start_fw89(name, a.board, a.base, payload, failures)
    serial = rundir / 'serial.log'
    d = f'/data{DIR}'
    mark = 0
    try:
        fs(name, f'rm {d}', [])
        fs(name, f'fill {d} 0 1', failures)
        fs(name, f'fill {d}{SUB[0]} {SUB[1]} {SUB[2]} {SUB[3]}', failures)
        for path, size, seed in FILES + [RENAMED[0:1] + RENAMED[2:]] + [GONE]:
            fs(name, f'write {d}{path} {size} {seed}', failures)
        fs(name, f'mv {d}{RENAMED[0]} {d}{RENAMED[1]}', failures)
        fs(name, f'rm {d}{GONE[0]}', failures)
        before = rt.df_data(name, serial, failures)
        mark = len(serial.read_text(errors='replace'))
        rt.expect_phone(name, serial, f'fw89 fs fill {FULL_DIR} 400 65536',
                        r'fs: (fill [^\r\n]*|FAIL[^\r\n]*)\r?\n', failures, FILL_TIMEOUT)
        err = last(serial, r'fs: FAIL fill (-?\d+)', mark)
        print(f'full: /data refused with errno {err}', flush=True)
        if err is None or abs(int(err)) != 28:
            failures.append(f'full: {"nothing refused" if err is None else f"errno {err}"}, not ENOSPC')
        fs(name, f'rm {FULL_DIR}', failures)
        after = rt.df_data(name, serial, failures)
        print(f'full: used {before and before[0]} -> {after and after[0]} once removed', flush=True)
        if rt.stray(before, after):
            failures.append(f'full: {rt.stray(before, after)} KiB stay used after the files were removed')
        mark = len(serial.read_text(errors='replace'))
        rt.emu_ok('serial', name, '--send', f'fw89 fs write {d}{CUT[0]} {CUT[1]} {CUT[2]}\\r',
                  '--expect', re.escape(CUT[0]), '--timeout', 10)
        emu.phone_sleep(name, CUT_AFTER_S)
    finally:
        rt.emu_ok('stop', name)
    if re.search(rf'fs: write {d}{CUT[0]} \d+ ok', serial.read_text(errors='replace')[mark:]):
        failures.append(f'power cut: {CUT[0]} was finished before the cut ({CUT_AFTER_S} s)')
    else:
        print(f'power cut: the emulator stopped {CUT_AFTER_S} s into the {CUT[1]}-byte write',
              flush=True)
    return rundir / 'flash.bin'


def phase_again(a, name, flash, payload, failures):
    rundir = ROOT / 'build/run' / name
    start_fw89(name, a.board, flash, payload, failures)
    serial = rundir / 'serial.log'
    d = f'/data{DIR}'
    try:
        for path, (size, _) in expected().items():
            if size is None or path == AFTER[0]:
                continue
            seed = next((s for p, _, s in FILES + [RENAMED[1:]] if p == path), None)
            if seed is None:
                seed = int(path.rsplit('s', 1)[1])
            fs(name, f'check {d}{path} {size} {seed}', failures)
            if not last(serial, rf'fs: check {re.escape(d + path)} ok', 0):
                failures.append(f'after the cut: {path} does not read back')
        mark = len(serial.read_text(errors='replace'))
        fs(name, f'ls {d}', failures)
        cut = last(serial, rf'fs: ls {re.escape(CUT[0][1:])} (\d+)', mark)
        print(f'after the cut: {CUT[0]} {"absent" if cut is None else f"{cut} bytes"}', flush=True)
        fs(name, f'write {d}{AFTER[0]} {AFTER[1]} {AFTER[2]}', failures)
    finally:
        rt.emu_ok('stop', name)
    return rundir / 'flash.bin'


def phase_stock(a, flash, png, failures):
    work = ROOT / 'build/run' / f'{a.name}-stock'
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    copy = stock_copy(flash, a.base, work)
    out = work / 'view.json'
    r = node('view', a.board, copy, png, DIR, out, probe=f'{DIR[1:]}/a.bin')
    if not r.get('ok'):
        failures.append(f'stock: {r.get("error", "")[:600]}')
        return
    seen = r['files']
    want = expected()
    print(f'stock: lists {len(seen)} entries under /Data{DIR}', flush=True)
    for path, (size, sha) in want.items():
        got = seen.pop(path, None)
        if got is None:
            failures.append(f'stock: /Data{DIR}{path} missing')
        elif size is None:
            if not got.get('dir'):
                failures.append(f'stock: /Data{DIR}{path} is not a directory')
        elif got.get('size') != size or (sha and got.get('sha256') != sha):
            failures.append(f'stock: /Data{DIR}{path} {got}, not {size} bytes {sha}')
    cut = seen.pop(CUT[0], None)
    print(f'stock: {CUT[0]} {"absent" if cut is None else f"{cut.get("size")} bytes"}', flush=True)
    if cut and not cut.get('size', 0) < CUT[1]:
        failures.append(f'stock: {CUT[0]} has {cut.get("size")} bytes, the cut write was not finished')
    if seen:
        failures.append(f'stock: unexpected {", ".join(sorted(seen))}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 'e71', 's75', 's68', 'c81'))
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name prefix (default: rbstock-<board>)')
    p.add_argument('--device', help='emulator board (default: siemens-<board>)')
    p.add_argument('--ballast', type=int, metavar='KIB',
                   help='first fill the copy\'s FFS_0 with 64 KiB files under /fw89-fill until KIB '
                        'are free (ramboot_test.py --ballast), so that the fill writes only that '
                        'much less the files written before it')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    global DEVICE, STOCK_DEVICE, FILL_TIMEOUT
    if a.device:
        DEVICE = a.device
        if '+spansion' in a.device:
            FILL_TIMEOUT = 3600
        STOCK_DEVICE = emu.board_file(a.device, ROOT / 'build/run' / f'{a.name or a.board}-board')
    a.base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not a.base:
        print(f'SKIP: set FW89_FULLFLASH_{a.board.upper()} or pass --base')
        sys.exit(77)
    a.base = str(Path(a.base).resolve())
    a.name = a.name or f'rbstock-{a.board}'
    if not (NSF / 'node_modules/.bin/tsx').exists() or not Path(STOCK_EMU).exists():
        print(f'SKIP: no node-sie-ffs at {NSF} (NODE_SIE_FFS) or emulator at {STOCK_EMU}')
        sys.exit(77)
    if not a.no_build:
        rt.run([sys.executable, 'tools/fw89.py', 'build', '--board', a.board, '--ram', '--debug'])
    payload = ROOT / f'build/{a.board}-ram-debug/fw89-{a.board}.bin'

    # The stock's idle screen, captured once per fullflash, while the RAM boots run.
    ready = {}

    def capture():
        try:
            ready['png'] = ready_screen(a.board, a.base)
        except SystemExit as e:
            ready['error'] = str(e)
    capturing = threading.Thread(target=capture, daemon=True)
    capturing.start()

    failures = []
    w = a
    if a.ballast is not None:
        # phase_write starts from the copy; phase_stock still takes its idle screen and ESN from
        # the original.
        w = argparse.Namespace(**vars(a))
        w.base = rt.fill_ffs(a, f'{a.name}-w', a.ballast)
    flash = phase_write(w, f'{a.name}-w', payload, failures)
    flash = phase_again(a, f'{a.name}-r', flash, payload, failures)
    capturing.join()
    if 'error' in ready:
        sys.exit(ready['error'])
    phase_stock(a, flash, ready['png'], failures)
    for f in failures:
        print(f'FAIL {f}', flush=True)
    print('PASS' if not failures else f'FAIL ({len(failures)})', flush=True)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
