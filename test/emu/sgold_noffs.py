#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Boot FW89 on an SGOLD phone whose stock FFS reaches into FW89's image window (a user-extended
FFS, doc/hw/sgold-ffs.md fact 8): nothing of the flash may be mounted or written, and the UI
starts on RAM file systems.

tools/sgold/full.py refuses such a stock; this test overlays the image on a disposable copy
itself, as package() would. The fullflash is the first one in FW89_SGOLD_DUMPS (os.pathsep
separated directories) whose partition table puts an FFS block inside FW89's windows. Checks:
the board is detected, the storage logs why it refused, no volume is mounted, fw89_main reaches
"ui 0", the emulator's flash trace holds no program, erase or lock command (the boot's burst
read configuration aside), and the flash is unchanged after the run.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from ramboot_test import FLASH_WRITE
from sgold_shell import Console, EMU, FAULT, ROOT, require, run

sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools/re'))
from boardgen import boardgen  # noqa: E402
from tools.sgold import full  # noqa: E402
import stock_volumes  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

BOOTCORE_AT = 0x870
MODEL_AT = 0x210


def extended_stock(dirs):
    """(path, model, the volume runs inside FW89's windows) of the first such dump."""
    for path in (p for d in dirs for p in sorted(Path(d).rglob('*')) if p.is_file()):
        if path.stat().st_size not in (32 << 20, 64 << 20):
            continue
        with path.open('rb') as f:
            head = f.read(0x1000)
        if head[BOOTCORE_AT:BOOTCORE_AT + 4] != b'BC65':
            continue
        model = head[MODEL_AT:MODEL_AT + 8].split(b'\0')[0].decode(errors='replace')
        if not boardgen.sgold_board_of_model(model):
            continue
        data = path.read_bytes()
        tables = stock_volumes.tables(data)
        if len(tables) != 1:
            continue
        smap = stock_volumes.sector_map(tables[0])
        inside = [(a, b) for n in stock_volumes.VOLUMES for a, b in smap.get(n, [])
                  if any(a < we and wa < b for wa, we in stock_volumes.WINDOWS)]
        if inside:
            return data, model, inside
    return None, None, None


def install(base, image):
    """The image over BASE where package() puts it, without its refusal of the stock's map."""
    full.validate_image(image)
    flash = bytearray(base)
    flash[full.START:full.BOOT_END] = image[:full.BOOT_END - full.START]
    flash[full.BODY:full.START + len(image)] = image[full.BODY - full.START:]
    return bytes(flash)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    dirs = [d for d in os.environ.get('FW89_SGOLD_DUMPS', '').split(os.pathsep) if d]
    if not dirs:
        print('skipped: FW89_SGOLD_DUMPS not set')
        sys.exit(77)
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    base, model, inside = extended_stock(dirs)
    if base is None:
        print('skipped: no stock with an FFS inside FW89\'s windows in FW89_SGOLD_DUMPS')
        sys.exit(77)
    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    try:
        full.validate(boardgen.sgold_board_of_model(model), base, image)
    except ValueError:
        pass
    else:
        raise ValueError('the packager accepted a stock with an FFS inside its windows')
    installed = install(base, image)
    board = boardgen.sgold_board_of_model(model)
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'flash.bin'
        flash.write_bytes(installed)
        con = Console(args.name)
        run(*EMU, 'start', args.name, '--device', f'siemens-{model.lower()}', '--flash', flash,
            '--rw', '--serial', '--sim', 'none', '--trace', 'FLASH*', '--trace-time')
        try:
            deadline = emu.PhoneDeadline(args.name, 240)
            while not re.search(r'^fw89_main: (ui|setup UI) ', con.text(), re.M):
                require(not re.search(FAULT, con.text()), f'guest fault: {con.text()[-400:]}')
                require(not deadline.expired(), f'no UI: {con.text()[-400:]}')
                time.sleep(0.5)
            emu.phone_sleep(args.name, 3)
        finally:
            run(*EMU, 'stop', args.name)
        log = con.text()
        rundir = con.log.parent
        trace = (rundir / 'trace.log').read_text(errors='replace')
        after = (rundir / 'flash.bin').read_bytes()
    require(re.search(rf'^board: {board} ', log, re.M), f'board {board} not detected')
    require(re.search(r"^sgold: stock FFS\w* has a block at [0-9a-f]{8} in FW89's image, not mounted$",
                      log, re.M), 'no refusal logged')
    require('sgold: stock FFS not used, /data /cache /config in RAM' in log, 'no RAM fallback')
    mounted = re.findall(r'^sgold: (/\w+) (mounted|read-only)$', log, re.M)
    require(not mounted and 'sieffs:' not in log, f'stock volumes mounted: {mounted}')
    require(re.search(r'^fw89_main: ui 0$', log, re.M), 'UI did not start')
    # The boot's read configuration (burst mode, hal/src/boot/ebu.c) changes no array data.
    writes = [m.group(0) for m in FLASH_WRITE.finditer(trace)
              if 'configuration register' not in m.group(1)]
    require(not writes, f'flash commands: {writes[:4]}')
    require(after == installed, 'flash changed during the run')
    area = ', '.join(f'{a:X}-{b:X}' for a, b in inside)
    print(f'noffs: {model} with FFS blocks in {area}: no mount, no flash command, UI up')
    print('PASS FW89 boots with the stock FFS refused, /data in RAM')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
