#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD phone's radio in a call against its own stock (doc/hw/gsm-l1-sgold.md, "FW89 against the stocks").

  test/emu/sgold_gsmnet_rf.py --board s66 [--phone c75] --name N [--no-build] [--traces DIR]

The stock (FW89_FULLFLASH_<PHONE>) and then FW89 on a copy of it register on the Osmocom network of two
cells, dial 1001, which the test answers, talk for TALK_S, in which the network turns the power down step by
step, hang up and stay in idle. The DSP, the timing unit, the AFC, the PMIC and the pins are traced, and
tools/re/sgold_l1_trace.py compares the two: every program and telegram, the ramps of each power level, in
which frames the phone sends, the supplies. Its ports are fixed: alone, with gsmnet stopped. On a loaded host
the traced emulator falls behind and the base station gives up (doc/emu-gaps/2026-12-16-gsm-trx-clock-skew.md).

The traces hold the stock's DSP stream, so they are deleted. --traces keeps them in DIR, never in the
repository, as PHONE-stock.trace, which the next run takes instead of a new call of the stock, and
PHONE-fw89.trace.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import time

from sgold_shell import Console, EMU, ROOT, require, run, wait
from sgold_gsmnet import options, phone_on_network
import emu
import gsmnet_call
import gsmnet_mncc
sys.path[:0] = [str(ROOT / 'tools/re'), str(ROOT / 'third_party/siegsm/tools/gsmnet')]
import sgold_l1_trace  # noqa: E402
import stock_check  # noqa: E402

TRACE = ('--trace-io', 'DSP,TPU,AFC,PMIC,GPIO', '--trace-time')
NETWORK = ('--cells', '2', '--codecs', 'fr', '--mncc')
SETTLE_S, TALK_S, IDLE_S = 15, 40, 10


def stock_call(a, trace):
    """The stock's call, traced to the file."""
    endpoint, name = gsmnet_mncc.AnsweringEndpoint(), a.name + '-stock'
    require(gsmnet_call.net('status').returncode, 'the Osmocom network runs already')
    require(gsmnet_call.net('start', *NETWORK).returncode == 0, 'the Osmocom network did not start')
    running = False
    try:
        endpoint.start(ROOT / 'build/gsmnet')
        require(gsmnet_call.net('subscriber', gsmnet_call.IMSI).returncode == 0, 'no subscriber')
        flash = os.environ['FW89_FULLFLASH_' + a.phone.upper()]
        run(*EMU, 'start', name, '--device', 'siemens-' + a.phone, '--flash', flash, '--serial', '--gsm', 'trxmux',
            '--sim-imsi', gsmnet_call.IMSI, *TRACE)
        running = True
        phone = stock_check.Phone(name, 'siemens-' + a.phone, flash)
        emu.phone_sleep(name, 20)
        phone.at('ATE1')
        require(stock_check.registered(phone, 200)[0], 'the stock did not register')
        phone.at('ATD1001;')
        end = time.monotonic() + 90
        while not re.search(r'\+CLCC: 1,0,0,', phone.at('AT+CLCC')):
            require(time.monotonic() < end, "the stock's call was not connected")
            time.sleep(2)
        emu.phone_sleep(name, TALK_S)
        require('+CLCC: 1,0,0,' in phone.at('AT+CLCC'), "the stock's call was lost")
        phone.at('ATH')
        emu.phone_sleep(name, IDLE_S)
    finally:
        if running:
            subprocess.run([*EMU, 'stop', name], cwd=ROOT, check=False)
        endpoint.close()
        gsmnet_call.net('stop')
    (emu.rundir(name) / 'trace.log').replace(trace)


def our_call(a, trace):
    """FW89's, the same."""
    endpoint = gsmnet_mncc.AnsweringEndpoint()
    with phone_on_network(a, *NETWORK, started=lambda: endpoint.start(ROOT / 'build/gsmnet'),
                          stopping=endpoint.close, emu_options=TRACE) as con:
        emu.phone_sleep(a.name, SETTLE_S)
        require(re.findall(r'telephony: ((?:un)?registered)', con.text())[-1] == 'registered', 'registration lost')
        emu.serial_send(a.name, b'fw89 call dial 1001\r')
        wait(con, r'telephony: tch tn', timeout=200)
        require(endpoint.connected.wait(120), 'the call was not answered')
        emu.phone_sleep(a.name, TALK_S)
        require('telephony: call ended' not in con.text(), 'the call was lost')
        emu.serial_send(a.name, b'fw89 call hangup\r')
        wait(con, r'telephony: call ended \(cause 16\)', timeout=60)
        emu.phone_sleep(a.name, IDLE_S)
    (con.log.parent / 'trace.log').replace(trace)


def main():
    parser = options(__doc__)
    parser.add_argument('--traces', type=Path)
    a = parser.parse_args()
    folder = a.traces or ROOT / 'build'
    traces = [folder / f'{a.phone if a.traces else a.name}-{who}.trace' for who in ('stock', 'fw89')]
    try:
        if not traces[0].exists():
            if not os.environ.get('FW89_FULLFLASH_' + a.phone.upper()):
                print(f'skipped: FW89_FULLFLASH_{a.phone.upper()} not set')
                sys.exit(77)
            stock_call(a, traces[0])
        our_call(a, traces[1])
        theirs, ours = (sgold_l1_trace.read(path) for path in traces)
    finally:
        for path in traces if not a.traces else ():
            path.unlink(missing_ok=True)
    for radio, who in (theirs, 'the stock'), (ours, 'FW89'):
        require(len(radio.bursts['a call']) > TALK_S * 150, f'{who} had no call of {TALK_S} s')
    unexplained = sgold_l1_trace.report(theirs, ours)
    require(unexplained == 0, f'{unexplained} differences from the stock')
    print(f'PASS {a.phone.upper()} radio in a call: as the stock from the start over the call to idle')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc!r}')
