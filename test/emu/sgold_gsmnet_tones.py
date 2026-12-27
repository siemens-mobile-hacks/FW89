#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A call's own tones on an SGOLD phone against its stock's (doc/hw/srt.md, "Call tones").

  test/emu/sgold_gsmnet_tones.py --board s66 [--phone c75] --name N [--no-build] [--traces DIR]

The stock (FW89_FULLFLASH_<PHONE>) and then FW89 on a copy of it dial 1001 on the Osmocom network. The test lets
it ring for RING_S and ends it as busy. Both must give the DSP's generator the ringing tone and then the busy
tone, with the same notes at the same distance. Its ports are fixed: alone, with gsmnet stopped.

The traces hold the stock's DSP stream, so they are deleted. --traces keeps them in DIR, never in the
repository, as PHONE-tones-stock.trace, which the next run takes instead of a new call of the stock, and
PHONE-tones-fw89.trace.
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import threading
import time

from sgold_shell import EMU, ROOT, SGOLD_KEYS, require, run, wait
from sgold_gsmnet import options, phone_on_network
from sgold_tones import blocks
import audio_scripts
import emu
import gsmnet_call
import gsmnet_mncc

TRACE = ('--trace-io', 'DSP,PMIC', '--trace-time')
NETWORK = ('--cells', '1', '--codecs', 'fr', '--mncc')
RING_S, BUSY_S = 14, 8
STOCK_IDLE_S = 45  # until its idle screen, registered
BUSY = 17
HZ = 425
GSM_CODING = 3  # 24.008, 10.5.4.11: with another coding standard a phone takes the cause as 127, without a tone


class BusyEndpoint(gsmnet_mncc.AnsweringEndpoint):
    """Alerts, and ends the call as busy when told to."""

    def __init__(self):
        super().__init__()
        self.ringing = threading.Event()

    def message(self, packet):
        kind, ref = struct.unpack_from('=II', packet)
        if kind == gsmnet_mncc.RTP_CREATE and ref == self.ref and not self.media:
            self.attach(ref, packet)
            self.send(gsmnet_mncc.ALERT_REQ, ref)
            self.ringing.set()
        else:
            super().message(packet)

    def busy(self):
        data = bytearray(gsmnet_mncc.HELLO[2])
        struct.pack_into('=I', data, 8, 0x20)  # MNCC_F_CAUSE
        struct.pack_into('=5i', data, gsmnet_mncc.HELLO[4] + 4 * 52, 0, GSM_CODING, 0, 0, BUSY)
        self.send(gsmnet_mncc.DISC_REQ, self.ref, data)


def ring(name, endpoint):
    require(endpoint.ringing.wait(120), f'no alerting: {endpoint.failure}')
    emu.phone_sleep(name, RING_S)
    endpoint.busy()
    require(endpoint.released.wait(60), 'the call was not released')
    emu.phone_sleep(name, BUSY_S)


def stock_call(a, trace):
    endpoint, name = BusyEndpoint(), a.name + '-stock'
    require(gsmnet_call.net('status').returncode, 'the Osmocom network runs already')
    require(gsmnet_call.net('start', *NETWORK).returncode == 0, 'the Osmocom network did not start')
    running = False
    try:
        endpoint.start(ROOT / 'build/gsmnet')
        require(gsmnet_call.net('subscriber', gsmnet_call.IMSI).returncode == 0, 'no subscriber')
        flash = os.environ['FW89_FULLFLASH_' + a.phone.upper()]
        run(*EMU, 'start', name, '--device', 'siemens-' + a.phone, '--flash', flash, '--serial', '--gsm', 'trxmux',
            '--accessory', 'none', '--sim-imsi', gsmnet_call.IMSI, *TRACE)
        running = True
        emu.phone_sleep(name, STOCK_IDLE_S)
        for _ in range(2):  # its questions about a new SIM card's phonebook: the right soft key's "No" and "OK"
            emu.monitor(name, 'sendkey f2 120')
            emu.phone_sleep(name, 2)
        for key in ('NUM1', 'NUM0', 'NUM0', 'NUM1', 'SEND'):
            emu.monitor(name, f'sendkey {SGOLD_KEYS[key]} 120')
            emu.phone_sleep(name, .5)
        ring(name, endpoint)
    finally:
        if running:
            subprocess.run([*EMU, 'stop', name], cwd=ROOT, check=False)
        endpoint.close()
        gsmnet_call.net('stop')
    (emu.rundir(name) / 'trace.log').replace(trace)


def our_call(a, trace):
    endpoint = BusyEndpoint()
    with phone_on_network(a, *NETWORK, started=lambda: endpoint.start(ROOT / 'build/gsmnet'),
                          stopping=endpoint.close, emu_options=TRACE) as con:
        emu.phone_sleep(a.name, 15)
        emu.serial_send(a.name, b'fw89 call dial 1001\r')
        ring(a.name, endpoint)
        wait(con, rf'telephony: call ended \(cause {BUSY}\)', timeout=30)
    (con.log.parent / 'trace.log').replace(trace)


def notes(path):
    """[(start, length, percent)] of the call's 425 Hz notes. A note that another sound cuts at once is left out."""
    events = [e for e in audio_scripts.read_trace(str(path), 0, 1e9, sgold=True)
              if e[1][0] == 'dsp' and e[1][1] == 43 and e[1][3][0] == 0xFFF7
              and not e[1][3][5]]  # without the keys' tones, which have two voices
    heard = list(zip((t for t, _ in events), blocks(events)))
    return [(t, end - t, note[2]) for (t, note), (end, _) in zip(heard, heard[1:])
            if note and abs(note[1] - HZ) <= 2 and end - t > .1]


def compare(path):
    """The ringing and the busy tone of a trace: [(length, distance, percent)] of each, without repeats."""
    found = notes(path)
    out = []
    for length in (1, .5):
        tone = [n for n in found if abs(n[1] - length) < .05]
        require(len(tone) >= 2, f'{path.name}: {len(tone)} notes of {length} s in {found}')
        out.append(sorted({(length, round(b[0] - a[0], 1), a[2]) for a, b in zip(tone, tone[1:])}))
    require(len(found) == sum(abs(n[1] - s) < .05 for n in found for s in (1, .5)), f'{path.name}: other notes {found}')
    return out


def main():
    parser = options(__doc__)
    parser.add_argument('--traces', type=Path)
    a = parser.parse_args()
    folder = a.traces or ROOT / 'build'
    traces = [folder / f'{a.phone if a.traces else a.name}-tones-{who}.trace' for who in ('stock', 'fw89')]
    try:
        if not traces[0].exists():
            stock_call(a, traces[0])
        our_call(a, traces[1])
        stock, ours = (compare(t) for t in traces)
        print(f'{a.phone} call tones (length, distance, percent): stock {stock}, FW89 {ours}')
        require(stock == ours, 'the tones differ')
        print(f'PASS {a.phone.upper()}: call tones')
    finally:
        for path in traces if not a.traces else ():
            path.unlink(missing_ok=True)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc!r}')
