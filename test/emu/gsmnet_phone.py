#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""One phone's telephony from the first registration to the switch-off, on the Osmocom network (doc/gsm.md).

  test/emu/gsmnet_phone.py --board e71 --name N [--no-build]
  test/emu/gsmnet_phone.py --board s66 [--phone c75] --name N [--no-build]

The phone calls 1001 and hangs up, is called and the network hangs up; both calls carry speech frames. It sends
itself a message and gets one from a sender with a name. GSM is switched off and on again, where the network's
time reaches the clock, and at last the phone, while registered: the network must see one IMSI detach each time.
In a last call the base station goes away; GSM off and on must find the network again.
Its ports are fixed: alone, with gsmnet stopped."""
import re
import subprocess
import sys
import time
from types import SimpleNamespace

from sgold_shell import FAULT, ROOT, command, require, wait
from sgold_gsmnet import options, phone_on_network, steady
from sgold_gsmnet_call import Caller
from sgold_gsmnet_sms import empty_store
from network_time_test import NETWORK_TIME, Failure, configure_msc
import emu
import gsmnet
import gsmnet_call
import gsmnet_detach
import gsmnet_sms

TALK_S = 8


class Session:
    def __init__(self, a, con, endpoint):
        self.name, self.phone, self.con, self.endpoint = a.name, a.phone, con, endpoint
        # What gsmnet_sms.py asks of a phone.
        self.me = SimpleNamespace(name=a.name, board=a.phone, number=gsmnet.msisdn(gsmnet_call.IMSI),
                                  log=ROOT / 'build/run' / a.name / 'serial.log')

    def ask(self, line, pattern, timeout=45):
        return command(self.con, line, pattern, timeout)

    def step(self, what):
        print(f'{self.phone} {what}', flush=True)

    def stayed_registered(self, at):
        # Waiting for normal service alone also passes if the UI loses its
        # operator and reports "registering" for the life of the channel.
        lost = re.search(r'^telephony: (?:unregistered|searching|off|gsm off|pin required) .*? signal [0-9]',
                         self.con.text()[at:], re.M)
        require(not lost, f'service changed during a connection: {lost[0] if lost else ""}')

    def registered_again(self, at):
        end = time.monotonic() + 90
        while not gsmnet_call.returned_to_idle(self.con.text(), at):
            require(time.monotonic() < end, 'not registered again after the call')
            time.sleep(.2)

    def talk(self, at, hang_up, what, during=None):
        require(self.endpoint.connected.wait(90), f'{what}: not connected: {self.endpoint.failure}')
        emu.phone_sleep(self.name, 2)
        before = len(self.endpoint.heard)
        span = TALK_S
        if during:
            clock = emu.PhoneClock(self.name)
            during()
            busy = clock.elapsed()
            active = len(self.endpoint.heard) - before
            self.step(f'{active} speech frames in {busy:.3f} s during {what}')
            # Allow two frames at the boundaries of the measurement.
            require(active > max(1, 40 * busy - 2), f'{what}: only {active} speech frames')
            if busy < TALK_S:
                emu.phone_sleep(self.name, TALK_S - busy)
            span = clock.elapsed()
        else:
            emu.phone_sleep(self.name, TALK_S)
        frames = len(self.endpoint.heard) - before
        require(frames > 40 * span, f'{what}: {frames} speech frames in {span:g} s')
        require(not self.endpoint.released.is_set(), f'{what}: released before hang-up')
        hang_up()
        require(self.endpoint.released.wait(60), f'{what}: not released')
        wait(self.con, r'telephony: call ended \(cause 16\)', at, 30)
        self.registered_again(at)
        self.stayed_registered(at)
        self.step(f'{what}: {frames} speech frames in {span:g} s, cause 16, stayed registered')

    def call_out(self, during=None, what='a call out'):
        at = len(self.con.text())
        self.ask('call dial 1001', r'telephony: call outgoing dialing 1001')
        self.talk(at, lambda: self.ask('call hangup', r'call'), what, during)
        self.endpoint.new_call()

    def call_in(self):
        at = len(self.con.text())
        self.endpoint.call(self.me.number)
        wait(self.con, r'telephony: call incoming incoming 1002', at, 60)
        emu.phone_sleep(self.name, 2)
        self.ask('call answer', r'telephony: call incoming active 1002')
        self.talk(at, self.endpoint.hang_up, 'a call in')

    def messages(self):
        after = gsmnet_sms.watermark()
        at = len(self.con.text())
        # Once: command() repeats a line it doesn't find, and the console echoes this one in its own way.
        emu.serial_send(self.name, f'fw89 sms send {self.me.number} Привет\r'.encode())
        wait(self.con, r'sms: send 0 id=', at, 45)
        gsmnet_sms.verify(self.me, self.me, 'Привет', 0)     # the one that came back, the newest
        gsmnet_sms.verify(self.me, self.me, 'Привет', 2, 1)  # the one sent
        gsmnet_sms.acknowledged(after, self.me.number, self.me.number, 1)
        gsmnet_sms.named_exchange(self.me, 'Hello')
        last = self.con.text().rfind('telephony: dm est chan ', at)
        require(last >= at, 'no dedicated channel for SMS')
        wait(self.con, r'-> MM IDLE, normal service', last, 60)
        self.stayed_registered(at)
        self.step('messages: out, back and one from a name, stayed registered')

    def off(self, what, act, pattern):
        """The phone leaves the network before its radio goes."""
        detached, at = gsmnet_detach.counters()[0], len(self.con.text())
        act()
        wait(self.con, pattern, at, 60)
        text = self.con.text()[at:]
        require('IMSI DETACH INDICATION' in text and 'detach deadline reached' not in text, f'{what}: no whole detach')
        time.sleep(3)  # until the switch has counted all of them
        got = gsmnet_detach.counters()[0] - detached
        require(got == 1, f'{what}: the network saw {got} detaches')
        self.step(f'{what}: the network saw the detach')

    def without_station(self):
        """GSM off in a call whose base station has gone, which releases nothing any more, and on again."""
        self.ask('call dial 1001', r'telephony: call outgoing dialing 1001')
        require(self.endpoint.connected.wait(90), f'without a base station: not connected: {self.endpoint.failure}')
        subprocess.run(['pkill', '-KILL', '-f', f'osmo-bts-trx -c {ROOT}/build/gsmnet/'], check=True)
        self.ask('radio off', r'radio: off 0')
        at = len(self.con.text())
        self.ask('radio on', r'radio: on 0')
        wait(self.con, r'telephony: registered [^\r\n]* signal [1-9]', at, 300)
        self.endpoint.released.wait(60)
        self.endpoint.new_call()
        self.step('registered again after GSM was off in a call without a base station')

    def switch_off(self):
        """END until the idle screen shows (through the switcher on the E71 and SK65), then END held."""
        self.ask('test-cfg trace=1', r'test-cfg: OK')
        for _ in range(6):
            emu.monitor(self.name, 'sendkey f4 180')
            emu.phone_sleep(self.name, 2)
            shown = re.findall(r'ui: shown (\S+)', self.con.text())
            if shown and shown[-1] == 'home':
                emu.monitor(self.name, 'sendkey f4 4000')
                return
        raise ValueError('END never led to the idle screen')


def main():
    parser = options(__doc__)
    next(x for x in parser._actions if x.dest == 'board').choices = ['el71', 'e71', 's75', 'c81', 's68', 's66']
    parser.add_argument('--sdcch8', action='store_true', help='require SDCCH/8 on TN1 for registration')
    a = parser.parse_args()
    if a.board != 's66':
        a.phone = a.board
    endpoint = Caller()

    def started():
        configure_msc()
        endpoint.start(ROOT / 'build/gsmnet')

    extra = ['--sdcch8'] if a.sdcch8 else []
    with phone_on_network(a, '--codecs', 'fr', '--mncc', *extra, started=started, stopping=endpoint.close,
                          prepare=empty_store if a.phone == 's66' else lambda flash: None) as con:
        s = Session(a, con, endpoint)
        if a.sdcch8:
            require(re.search(r'telephony: dm est chan [4-7][19] arfcn ', con.text()),
                    'no SDCCH/8 on TN1 before registration')
            s.step('SDCCH/8 on TN1')
        s.step('registered')
        for step in (s.call_out, s.call_in, s.messages):
            steady(con, step, endpoint)
        steady(con, lambda: s.off('GSM off', lambda: emu.serial_send(a.name, b'fw89 radio off\r'), r'radio: off 0'))
        at = len(con.text())
        s.ask('radio on', r'radio: on 0')
        wait(con, r'telephony: registered [^\r\n]* signal [1-9]', at, 300)
        wait(con, NETWORK_TIME, at, 60)
        wait(con, r'clock: (?:set|zone \d+) by the network', 0, 20)
        s.step('registered again, with the network\'s time')
        steady(con, s.without_station, endpoint)
        s.off('switch-off', s.switch_off, r'powerd: radio off 0 in')
        require(not re.search(FAULT, con.text()), 'a crash in the log')
    print(f'PASS {a.phone}: time, calls, messages, GSM off and on, a lost base station, switch-off')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, Failure, gsmnet_sms.Failure) as exc:
        sys.exit(f'FAIL {exc!r}')
