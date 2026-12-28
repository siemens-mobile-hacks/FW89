#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A call with sound in both directions from an emulated SGOLD phone on the Osmocom network (doc/gsm.md).

  test/emu/sgold_gsmnet_call.py --board s66 [--phone c75] --name N [--no-build] [--trace]

The phone registers and dials 1001 on its keypad, which the test answers
(third_party/siegsm/test/emu/gsmnet_mncc.py). While they talk the emulator feeds the phone's microphone a
tone, which must come out of the full-rate frames that the network gets, and the network sends another, which
must come out of the phone's earpiece and, after a switch, its loudspeaker. Then the phone hangs up and must
register again; the network must agree with each step. Its ports are fixed: alone, with gsmnet stopped.
--trace keeps the DSP's, the timing unit's, the AFC's and the PMIC's accesses in build/run/NAME/trace.log for
tools/re/sgold_l1_trace.py and sgold_call_trace.py; on a loaded host it slows the emulator so much that the
base station gives up (doc/emu-gaps/2026-12-16-gsm-trx-clock-skew.md)."""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time

from sgold_shell import ROOT, SGOLD_KEYS, require
from sgold_gsmnet import options, phone_on_network
import emu
import gsmnet_call
import gsmnet_mncc
from gsmnet_audio import RATE, amplitude, left_channel

UP, DOWN = 1000, (697, 1209)  # Hz, the microphone's and the network's
TALK_S = 8
CALLER = b'1002'
START_S = 2  # until both directions are open


class Talker(gsmnet_mncc.AnsweringEndpoint):
    """Answers, keeps what it hears and sends a tone frame for each frame it gets."""

    def __init__(self):
        super().__init__()
        self.heard = []
        self.lock = threading.Lock()

    def relay(self, sock):
        packet = sock.recv(2048)
        if len(packet) == 45 and packet[0] == 0x80 and packet[12] >> 4 == 13:
            with self.lock:
                self.heard.append(packet[12:])
            sock.send(packet[:12] + self.encoder.frame(ord('1')))


class Caller(Talker):
    """Also calls the phone."""

    calling = False

    def call(self, number):
        data = bytearray(gsmnet_mncc.HELLO[2])
        struct.pack_into('=I', data, 8, 0x07)  # bearer capability, called and calling number
        # Speech, full rate only: transfer, mode, coding, radio, CTM, versions.
        struct.pack_into('=13i', data, 12, 0, 0, 0, 1, 0, 0, *[-1] * 7)
        for i, digits in enumerate((number.encode(), CALLER)):
            struct.pack_into('=4i33s', data, gsmnet_mncc.HELLO[4] + 52 * i, 0, 1, 0, 0, digits)
        self.new_call()
        self.calling, self.ref = True, self.remote
        self.send(gsmnet_mncc.SETUP_REQ, self.ref, data)

    def new_call(self):
        self.calling, self.ref = False, None
        self.connected.clear()
        self.released.clear()
        with self.lock:
            self.heard.clear()

    def hang_up(self):
        data = bytearray(gsmnet_mncc.HELLO[2])
        struct.pack_into('=I', data, 8, 0x20)  # MNCC_F_CAUSE
        struct.pack_into('=5i', data, gsmnet_mncc.HELLO[4] + 4 * 52, 0, 3, 0, 0, 16)  # coding GSM, normal clearing
        self.send(gsmnet_mncc.DISC_REQ, self.ref, data)

    def message(self, packet):
        if not self.calling:
            super().message(packet)
            return
        kind, ref = struct.unpack_from('=II', packet)
        if ref != self.ref:
            return
        if kind == gsmnet_mncc.RTP_CREATE and not self.media:
            self.attach(ref, packet)
        elif kind == gsmnet_mncc.SETUP_CNF:
            self.send(gsmnet_mncc.COMPLETE_REQ, ref)
            self.connected.set()
        elif kind == gsmnet_mncc.DISC_IND:
            self.send(gsmnet_mncc.REL_REQ, ref, packet)
        elif kind in (gsmnet_mncc.REL_IND, gsmnet_mncc.REL_CNF, gsmnet_mncc.REJ_IND):
            self.disconnect()
            self.released.set()


def tone(samples, rate, frequency):
    """The tone's amplitude in the median quarter second."""
    n = rate // 4
    values = sorted(amplitude([x * RATE / rate for x in samples[i:i + n]], frequency * RATE / rate)
                    for i in range(0, len(samples) - n + 1, n))
    return values[len(values) // 2] if values else 0


def heard(frames):
    """The 8 kHz samples of the full-rate frames that the network got."""
    coder, out = gsmnet_mncc.Encoder(), []
    for frame in frames:
        out += coder.decode(frame)
    coder.close()
    return out


def talk(name, endpoint, wav, what):
    """The tones' levels in TALK_S of the call: the network's side, the phone's side."""
    emu.phone_sleep(name, START_S)
    with endpoint.lock:
        first = len(endpoint.heard)
    start = wav.stat().st_size
    emu.phone_sleep(name, TALK_S)
    with endpoint.lock:
        frames = endpoint.heard[first:]
    up = heard(frames)
    left = left_channel(wav, start & ~3, wav.stat().st_size & ~3)
    level = tone(up, 8000, UP), min(tone(left, RATE, f) for f in DOWN)
    print(f'{what}: {len(frames)} frames in {TALK_S} s, {UP} Hz at {level[0]:.0f} on the network, {DOWN[0]} and '
          f'{DOWN[1]} Hz at {level[1]:.0f} on the phone', flush=True)
    require(len(frames) > 40 * TALK_S, f'{what}: the network got {len(frames)} speech frames')
    return level


def main():
    parser = options(__doc__)
    parser.add_argument('--trace', action='store_true')
    a = parser.parse_args()
    microphone = a.phone not in ('cx75', 'm75')  # the emulator's other devices have one to feed
    trace = ['--trace-io', 'DSP,TPU,AFC,PMIC', '--trace-time'] if a.trace else []
    endpoint, feed = Talker(), None
    logs = ROOT / 'build/gsmnet/logs'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        mic = Path(directory) / 'mic.wav'
        try:
            feed = subprocess.Popen([sys.executable, str(ROOT / 'tools/emu/micfeed.py'), str(mic), '--rate', '8000',
                                     '--freq', str(UP), '--level', '-12'])
            with phone_on_network(a, '--codecs', 'fr', '--mncc', started=lambda: endpoint.start(logs.parent),
                                  stopping=endpoint.close, device='+mic' if microphone else '',
                                  emu_options=['--wav', '--mic', mic, *trace]) as con:
                wav, serial = con.log.parent / 'audio.wav', con.log.parent / 'serial.log'
                call_at = len(con.text())
                offset, msc_at = serial.stat().st_size, (logs / 'msc.log').stat().st_size
                # '#' does nothing on the idle screen; a dark screen's first key only lights it.
                for key in ('HASH', 'NUM1', 'NUM0', 'NUM0', 'NUM1', 'SEND'):
                    emu.monitor(a.name, f'sendkey {SGOLD_KEYS[key]} 120')
                    emu.phone_sleep(a.name, .5)
                require(gsmnet_call.wait_call(serial, offset, endpoint, 240),
                        f'the call was not answered: {endpoint.failure}, connected {endpoint.connected.is_set()}, '
                        f'released {endpoint.released.is_set()}')
                levels = [talk(a.name, endpoint, wav, 'earpiece')]
                emu.serial_send(a.name, b'fw89 audio call 1\r')
                levels.append(talk(a.name, endpoint, wav, 'loudspeaker'))
                emu.serial_send(a.name, b'fw89 call hangup\r')
                end = time.monotonic() + 90
                while not (endpoint.released.is_set() and
                           gsmnet_call.returned_to_idle(con.text(), call_at)):
                    require(time.monotonic() < end, 'not released or not registered again')
                    time.sleep(.2)
                text = gsmnet_call.read(serial, offset)
                msc = gsmnet_call.read(logs / 'msc.log', msc_at)
        finally:
            if feed:
                feed.kill()
    for line in re.findall(r'(?:telephony: (?:call|tch (?:tn|end))|audio: call|audiod: call)[^\r\n]*', text):
        print(line)
    require('PANIC' not in text and 'up_assert' not in text, 'a crash in the log')
    require(gsmnet_call.assignment_complete(msc), 'the MSC did not confirm the assignment')
    require('telephony: call ended (cause 16)' in text, 'no normal call clearing')
    bad = re.search(r'telephony: tch end .*bad=(\d+)', text)
    # 50 blocks a second; the emulated air loses some when the host stalls.
    require(bad and int(bad[1]) < 5 * TALK_S * 2, 'the DSP flagged too many blocks of the traffic channel')
    require(not re.search(r'audio: call [^\n]*: -\d+, PMIC', text), 'a route failed')
    for (up, down), what in zip(levels, ('earpiece', 'loudspeaker')):
        require(not microphone or up > 500, f'{what}: the microphone is not heard')
        require(down > 20, f'{what}: the network is not heard')
    print(f'PASS {a.phone}: a call with sound both ways on the Osmocom network')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration) as exc:
        sys.exit(f'FAIL {exc!r}')
