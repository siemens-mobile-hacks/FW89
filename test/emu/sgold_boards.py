#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Boot FW89's SGOLD image on every SGOLD phone: one stock fullflash per model, with FW89
installed on a disposable copy (tools/sgold/full.py), on that phone's emulator device.

The fullflashes are found in the directories of FW89_SGOLD_DUMPS (os.pathsep separated; never
committed, as no Siemens data is). Each phone must come up as its board, or as detected-generic
when no board has its model, with the FIQ selftest passed, its stock FFS volumes mounted, the
UI started and a screen that is not blank. Two emulators run at a time.

Serial lines (check.sh): "phone <MODEL> <board> ..." for each phone, then PASS or FAIL.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from PIL import Image

from sgold_shell import Console, EMU, FAULT, ROOT, require, run

sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools'))
from boardgen import boardgen  # noqa: E402
from tools.sgold.full import package, stock_map  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

MODEL_AT = 0x210
BOOTCORE_AT = 0x870
# The emulator's devices; the C6V and SP65 are the C65's and S65's hardware (their boards' bsp).
DEVICES = {'C6V': 'siemens-c65', 'SP65': 'siemens-s65'}
# Phones whose emulator device is another's: its straps give another mobile type, so the board
# can't match and the phone starts detected-generic from its own board (same model).
BORROWED = {'SP65': 'sp65'}
# The phone no board knows: a CX70 stock renamed (same mobile type as the generic template).
GENERIC, GENERIC_FROM = 'X65', 'CX70'
VOLUMES = ('/data', '/cache', '/config')
WORKERS = 2


def stock_model(data):
    model = data[MODEL_AT:MODEL_AT + 8].split(b'\0')[0]
    return model.decode() if model and all(0x20 < c < 0x7F for c in model) else None


def dumps(dirs):
    """{model: path} of an installable SGOLD fullflash of each board's model: from the first
    directory that has one, the last by path order there (in a folder of versions, the newest). One clean CX75 stock (v13) has an FFS
    left mid-write, which sieffs mounts only after repairs it doesn't make on SGOLD volumes."""
    found = {}
    for path in (p for d in dirs for p in sorted(Path(d).rglob('*'), reverse=True) if p.is_file()):
        if path.stat().st_size not in (32 << 20, 64 << 20):
            continue
        with path.open('rb') as f:
            head = f.read(0x1000)
        if head[BOOTCORE_AT:BOOTCORE_AT + 4] != b'BC65':
            continue
        model = stock_model(head)
        if model in found or not boardgen.sgold_board_of_model(model):
            continue
        try:
            stock_map(path.read_bytes())
        except ValueError:
            continue
        found[model] = path
    return found


def device_of(model):
    return DEVICES.get(model, f'siemens-{model.lower()}')


def blank(png):
    with Image.open(png) as im:
        colors = im.convert('RGB').getcolors(1 << 16)
    return colors is not None and len(colors) < 2


def boot(name, model, device, base, image, work, expect):
    """Boot one phone; its result line."""
    flash = work / f'{model}.bin'
    package('generic' if expect == 'generic' else boardgen.sgold_board_of_model(model), base,
            image, flash)
    shot = work / f'{model}.png'
    run(*EMU, 'start', name, '--device', device, '--flash', flash, '--rw', '--serial',
        '--sim', 'none')
    con = Console(name)
    try:
        deadline = emu.PhoneDeadline(name, 240)
        while 'fw89_main: ui ' not in con.text() and 'fw89_main: setup UI' not in con.text():
            require(not re.search(FAULT, con.text()), f'{model}: guest fault {con.text()[-400:]}')
            require(not deadline.expired(), f'{model}: no UI: {con.text()[-400:]}')
            time.sleep(0.5)
        emu.phone_sleep(name, 4)
        subprocess.run([*EMU, 'shot', name, shot], check=True, stdout=subprocess.DEVNULL)
    finally:
        run(*EMU, 'stop', name)
    log = con.text()
    (work / f'{model}.log').write_text(log)
    banner = re.search(r'^board: (\S+) ', log, re.M)
    generic = re.search(r'^board: detected-generic from (\w+)', log, re.M)
    require(banner, f'{model}: no board line')
    if expect == 'generic' or model in BORROWED:
        require(generic and generic[1] == BORROWED.get(model, generic[1]),
                f'{model}: expected detected-generic, got {banner[0]}')
    else:
        require(banner[1] == expect and not generic, f'{model}: expected board {expect}, got {banner[0]}')
    require('FIQ selftest OK' in log, f'{model}: FIQ selftest')
    mounts = dict(re.findall(r'^sgold: (/\w+) (mounted|read-only)$', log, re.M))
    require(set(mounts) == set(VOLUMES), f'{model}: stock volumes {mounts}')
    vmap = re.search(r'^sgold: volume map (\S+)', log, re.M)
    require(re.search(r'^fw89_main: ui 0$', log, re.M), f'{model}: UI did not start')
    require(not blank(shot), f'{model}: blank screen')
    with Image.open(shot) as im:
        size = im.size
    require(re.search(rf'^sgold: display \S+ {size[0]}x{size[1]}$', log, re.M),
            f'{model}: display dimensions differ from the panel {size}')
    digest = hashlib.sha256(shot.read_bytes()).hexdigest()[:12]
    board = generic[1] if generic else banner[1]
    rw = 'rw' if set(mounts.values()) == {'mounted'} else 'ro'
    return (f'phone {model} {"detected-generic from " if generic else ""}{board} map '
            f'{vmap[1] if vmap else "?"} {rw} screen {size[0]}x{size[1]} {digest}')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--only', help='comma-separated models')
    args = parser.parse_args()
    dirs = [d for d in os.environ.get('FW89_SGOLD_DUMPS', '').split(os.pathsep) if d]
    if not dirs:
        print('skipped: FW89_SGOLD_DUMPS not set')
        sys.exit(77)
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    found = dumps(dirs)
    cases = [(m, device_of(m), found[m].read_bytes(), boardgen.sgold_board_of_model(m))
             for m in sorted(found)]
    if GENERIC_FROM in found:
        changed = bytearray(found[GENERIC_FROM].read_bytes())
        changed[MODEL_AT:MODEL_AT + 8] = GENERIC.encode().ljust(8, b'\0')
        cases.append((GENERIC, device_of(GENERIC_FROM), bytes(changed), 'generic'))
    if args.only:
        cases = [c for c in cases if c[0] in args.only.split(',')]
    missing = sorted({boardgen.sgold_model(n) for n in boardgen.R65} - set(found))
    if missing:
        print(f'phones without a fullflash: {" ".join(missing)}')
    failures = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp, ThreadPoolExecutor(WORKERS) as pool:
        work = Path(tmp)

        def one(case):
            model, device, data, expect = case
            try:
                return boot(f'{args.name}-{model.lower()}', model, device, data, image, work, expect)
            except (OSError, ValueError, subprocess.CalledProcessError) as exc:
                failures.append(model)
                return f'phone {model} FAILED {exc}'
        for line in pool.map(one, cases):
            print(line, flush=True)
    require(not failures, f'{len(failures)} of {len(cases)} phones: {" ".join(failures)}')
    print(f'PASS {len(cases)} SGOLD phones booted FW89')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
