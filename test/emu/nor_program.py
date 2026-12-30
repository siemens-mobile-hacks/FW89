#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run a reader beside live disk programs and check the tick and write guard on either phone family."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from types import SimpleNamespace

from nuttx_nsh import Console, EMU, ROOT
from phone_smoke import SGOLD, SGOLD2, boardgen, emu, full, install, make_disk
from sgold_shell import FAULT, display_info, require, run, wait

SPANSION_PAIR = '+flash-0001.227e-0001.227e'


def command(con, line, result, timeout=180):
    offset = len(con.text())
    answer = rf'(?:{result}|fs: FAIL)[^\r\n]*\r?\n'
    emu.serial_send(con.name, f'fw89 {line}\r'.encode())
    match = wait(con, answer, offset, timeout)
    text = match[0].strip()
    print(text, flush=True)
    require('FAIL' not in text and 'OK' in text, f'{line}: {text}')
    return text


def variant(board, spansion, intel_pair):
    if spansion or board == 'cf75':
        if board in ('el71', 'e71', 's68'):
            # The stock board has one 64 MiB die. Replace it with two unprotected 32 MiB dies.
            return SPANSION_PAIR
        return '+spansion-dyb' if board in SGOLD else '+spansion'
    return '+intel-pair' if intel_pair else ''


def check_phone(con, board, chips):
    require(re.search(rf'^board: {board} ', con.text(), re.M), f'expected {board}')
    if chips.startswith('+spansion') or chips == SPANSION_PAIR:
        second = '0001:227e 32M' if board in SGOLD2 or board == 'sk65' else 'none'
        require(f'cs0 0001:227e 32M cs2 {second}' in con.text(), 'wrong Spansion dies')
    elif chips == '+intel-pair':
        require('cs0 0089:880d 32M cs2 0089:881c 32M' in con.text(), 'wrong Intel dies')


def program(con, board):
    result = command(con, 'rww program', 'rww: program')
    require(re.search(r' [1-9]\d* suspends,', result), 'no program suspend')
    if board == 'sk65':
        require(re.search(r' [1-9]\d* other,', result), 'no parallel reads across the dies')


def check(board, name, flash, chips):
    con = Console(name)
    try:
        run(*EMU, 'start', name, '--device', f'siemens-{board}{chips}', '--flash', flash, '--rw',
            '--serial', '--sim', 'none', '--battery', '4150')
        wait(con, r'fw89_main: ui 0\r?\n', timeout=150)
        check_phone(con, board, chips)
        if 'input: END held at start' in con.text():
            wait(con, 'input: END released', timeout=60)
        display_info(con)
        command(con, 'flash-refuse', r'flash-refuse: (?:OK|FAIL)')
        program(con, board)
        command(con, 'rww 2', 'rww: ops')
        offset = len(con.text())
        emu.serial_send(name, b'fw89 cpu-info\r')
        load = wait(con, r'cpu-info: flash load_irq_off_us=(\d+) load_restarts=(\d+)\r?\n', offset)
        require(int(load[1]) > 0, 'no timed NOR load')
        print(load[0].strip(), flush=True)
        require(not re.search(FAULT + r'|sgold: CFI ', con.text()), 'flash or system fault')
    finally:
        subprocess.run([*EMU, 'stop', name], cwd=ROOT, check=False, stdout=subprocess.DEVNULL)


def prepare_disk(board, flash):
    if board != 'sk65':
        make_disk(board, flash)
        return
    # Put the reference file in the last block of the first die. The writes reach
    # the second die, then a new reference there exercises its partition.
    tree = flash.parent / 'data'
    tree.mkdir()
    block = bytes(range(256)) * 4096
    for i in range(13):
        (tree / f'pad{i:02d}.dat').write_bytes(block)
    (tree / 'pad99.dat').write_bytes(block[:192 * 1024])
    make_disk(board, flash, tree)


def check_regions(board, out, name, flash):
    """The guest must change the disk and leave every byte outside its writable runs alone."""
    before = flash.read_bytes()
    after = (ROOT / 'build/run' / name / 'flash.bin').read_bytes()
    require(len(after) == len(before), 'fullflash changed size')
    if board in SGOLD:
        layout = full.stock_volumes.map_name(board, full.stock_map(before))
        disk = boardgen.SGOLD_DISK[layout]
        # On a stock overlay first start also sets up the apps area.
        extra = [*boardgen.SGOLD_APPS[layout], boardgen.SGOLD_EXIT[layout]]
    else:
        info = json.loads((out / 'gen/flashmap.json').read_text())['flash']
        regions = {r['name']: (r['start'] - info['base'], r['start'] - info['base'] + r['size'])
                   for r in info['region']}
        disk = [regions['data']]
        extra = [regions['EXIT']]
    changed = [(a, b) for a, b in disk if before[a:b] != after[a:b]]
    require(changed, 'no changes on disk')
    if board == 'sk65':
        require(disk[-1] in changed, 'no changes on the second die')
    end = 0
    for a, b in sorted([*disk, *extra]):
        require(before[end:a] == after[end:a], f'unexpected flash change in {end:#x}..{a:#x}')
        end = b
    require(before[end:] == after[end:], f'unexpected flash change from {end:#x}')


def check_call(board, name, chips):
    from gsmnet_phone import Caller, Session
    from sgold_gsmnet import phone_on_network, steady

    args = SimpleNamespace(phone=board, name=name, no_build=True)
    endpoint = Caller()

    def prepare(flash):
        if board in SGOLD:
            prepare_disk(board, flash)

    with phone_on_network(args, '--codecs', 'fr', '--mncc', device=chips, prepare=prepare,
                          started=lambda: endpoint.start(ROOT / 'build/gsmnet'),
                          stopping=endpoint.close, emu_options=['--battery', '4150']) as con:
        check_phone(con, board, chips)
        session = Session(args, con, endpoint)
        steady(con, lambda: session.call_out(lambda: program(con, board), 'NOR program'), endpoint)
        require(not re.search(FAULT + r'|sgold: CFI ', con.text()), 'flash or system fault')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=(*SGOLD, *SGOLD2))
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--call', action='store_true', help='program during a local GSM voice call')
    parts = parser.add_mutually_exclusive_group()
    parts.add_argument('--spansion', action='store_true', help='replace NOR with S29WS256N dies')
    parts.add_argument('--intel-pair', action='store_true', help='S68 with Intel 880D and 881C')
    args = parser.parse_args()
    if args.intel_pair and args.board != 's68':
        parser.error('--intel-pair needs --board s68')
    var = f'FW89_FULLFLASH_{args.board.upper()}'
    if not os.environ.get(var):
        print(f'skipped {args.board}: {var} not set')
        return 77
    target = 'sgold' if args.board in SGOLD else args.board
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', target)
    out = ROOT / 'build' / target
    name = args.name or f'{ROOT.name}-nor-program-{args.board}'
    chips = variant(args.board, args.spansion, args.intel_pair)
    if args.call:
        check_call(args.board, name, chips)
        print(f'PASS {args.board}: program suspend and speech during a GSM call')
        return 0
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='nor-program-') as tmp:
        flash = Path(tmp) / 'flash.bin'
        install(args.board, Path(os.environ[var]), out, flash)
        if args.board in SGOLD:
            prepare_disk(args.board, flash)
        check(args.board, name, flash, chips)
        check_regions(args.board, out, name, flash)
    print(f'PASS {args.board}: program suspend, tick, flash guard and kept regions')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError, emu.EmuError) as exc:
        sys.exit(f'FAIL {exc}')
