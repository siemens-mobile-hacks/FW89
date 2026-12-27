#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD phone's radio against its own stock (doc/hw/gsm-l1-sgold.md, "FW89 against the stocks").

The stock (FW89_FULLFLASH_<PHONE>) and FW89 on a copy of it each boot on the emulator's built-in cell
with the DSP, the timing unit, the AFC, the PMIC and the pins traced. FW89 must register, attach to GPRS and get a packet
session, and tools/re/sgold_l1_trace.py must find no difference that it can't explain: window programs,
transceiver telegrams, DSP commands, power ramps, the timing unit's registers and the AFC's start value.

  test/emu/sgold_rf_test.py --board s66 --name NAME [--phone cx70|s65|c75|...] [--gsm "OPTIONS"]

The three transceivers in the emulator: PMB6270 on the CX70, HD155155 on the S65, HD155165BP on the C75.
The traces hold the stock's DSP stream, so they are deleted; nothing of them is printed but what differs.
"""
import argparse
import os
from pathlib import Path
import sys
import tempfile

from sgold_shell import Console, EMU, ROOT, require, run, trace_rest, wait

sys.path[:0] = [str(ROOT), str(ROOT / 'tools/emu'), str(ROOT / 'tools/re')]
from tools.sgold.full import package  # noqa: E402
import sgold_l1_trace  # noqa: E402

TRACE = ('--trace-io', 'DSP,TPU,AFC,PMIC,GPIO,CGU,SCCU', '--trace-time')
STOCK_S = 70  # guest seconds: camped, registered and back in idle
READY_S = 70  # FW89 reads every block until its READY timer (44 s) has run out, then rests between its own


def traced(name, phone, flash, gsm, until):
    """The radio trace of one start, read and deleted."""
    con = Console(name)
    run(*EMU, 'start', name, '--device', 'siemens-' + phone, '--flash', flash, '--rw', '--serial', '--accessory', 'none',
        *TRACE, *gsm)
    try:
        until(con)
    finally:
        run(*EMU, 'stop', name)
    path = con.log.parent / 'trace.log'
    radio = sgold_l1_trace.read(path)
    path.unlink()
    return radio


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--phone', default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--gsm', default='', help="emu.py's options for the cell")
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    gsm = args.gsm.split()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    stock = os.environ.get('FW89_FULLFLASH_' + args.phone.upper())
    if not stock:
        print(f'skipped: FW89_FULLFLASH_{args.phone.upper()} not set')
        sys.exit(77)

    def online(con):
        wait(con, r'telephony: registered \d+-\d+ ', timeout=120)
        print('registered', flush=True)
        wait(con, r'telephony: gprs uplink tbf', timeout=60)
        trace_rest(con, READY_S)
        require('telephony: registered' in con.text(), 'no longer registered')

    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
        package(args.phone, Path(stock).read_bytes(), image, flash)
        ours = traced(args.name, args.phone, flash, gsm, online)
    name = args.name + '-stock'
    theirs = traced(name, args.phone, stock, gsm, lambda con: trace_rest(con, STOCK_S))
    for radio, who in (theirs, 'the stock'), (ours, 'FW89'):
        require(any(kind.startswith('uplink') for kind in radio.programs), f'{who} sent nothing')
    unexplained = sgold_l1_trace.report(theirs, ours)
    require(unexplained == 0, f'{unexplained} differences from the stock')
    packet = 'compared' if theirs.kind('command 11 ') else 'not compared, the stock used none'
    print(f'PASS {args.phone.upper()} radio: registered, on GPRS; as the stock up to idle; packet channel {packet}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc}')
