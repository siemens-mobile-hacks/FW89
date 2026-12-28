#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD phone with Bluetooth on, on the Osmocom network (doc/sleep.md "The SGOLD phones").

  test/emu/sgold_gsmnet_bluetooth.py --board s66 [--phone cx75] --name N [--no-build]

tools/emu/bluemoon_peer.py plays the controller of the phones that have one: S66, S65, SP65, CX75, M75 and
SK65. Registered and with its controller asleep, the phone must sleep between the paging blocks. The
controller's call wakes it there. A message and then a call reach it asleep; the call is answered on the
keypad, has speech both ways while the controller calls again, and is hung up. Then both sleep as before, and
Bluetooth goes off as it should. Its ports are fixed: alone, with gsmnet stopped."""
from pathlib import Path
import re
import sys
import tempfile
import time
from types import SimpleNamespace

from sgold_shell import FAULT, ROOT, SGOLD_KEYS, require, wait
from sgold_sleep_test import BLUEMOON, CALL, Watched
from sgold_gsmnet import options, phone_on_network, steady
from sgold_gsmnet_call import Caller
from sgold_gsmnet_sms import empty_store
import emu
import gsmnet_call
import gsmnet_sms
import gsmnet
from bluemoon_peer import BlueMoon, phone_wire

TRACE = ('--trace-io', 'SCCU,GPIO,PMIC', '--trace-time')  # the CGU's alone would slow the phone too much
KEYS = {**SGOLD_KEYS, 'END': 'f4'}
ASLEEP_PCT = 30  # 60 % on an idle host, less where each wake-up takes longer
WINDOW_S, TALK_S, READY_S = 20, 8, 46


def no_internet():
    """The network refuses the data connection for good: otherwise, without a TUN device, FW89 asks again and again."""
    gsmnet.vty('hlr', 'configure terminal\nhlr\nps\npdp-profiles default\nprofile 1\napn none')


def until(what, done, seconds=60):
    end = time.monotonic() + seconds
    while not done():
        require(time.monotonic() < end, what)
        time.sleep(.05)


def quiet(phone):
    """No packet transfer runs, and the last was READY_S ago: until then layer 3 has every paging block read."""
    def transfers():
        return re.findall(r'telephony: gprs pdch (tn|released)', phone.con.text())
    until('a packet transfer without end', lambda: transfers()[-1:] != ['tn'], 240)
    while (n := len(transfers())) != phone.transfers:
        phone.transfers = n
        phone.rest(READY_S)


def both_asleep(phone, chip, times, when):
    until(f'{when}: the controller slept {chip.sleeps} times, not {times}',
          lambda: chip.asleep and chip.sleeps >= times, 240)
    until(f'{when}: the screen stays lit', lambda: 'screen off' in re.findall(r'powerd: screen \w+', phone.con.text())[-1], 60)
    quiet(phone)
    share, sleeps = phone.asleep(WINDOW_S)
    print(f'{phone.name} {when}: {share:.1f} % asleep, {len(sleeps)} sleeps of up to '
          f'{max((s[0] for s in sleeps), default=0)} frames', flush=True)
    if share < ASLEEP_PCT:
        start = len(phone.con.text())
        phone.ask('power-info', r'power-info: awake for[^\r\n]*\r?\n')
        raise ValueError(f'{when}: {share:.1f} % asleep; ' + phone.con.text()[start:])


def controller_calls(phone, chip, when):
    at = phone.now()
    chip.send(CALL)
    until(f'{when}: the controller\'s call was not answered', lambda: not chip.held)
    print(f'{phone.name} {when}: the controller answered within {phone.now() - at:.2f} s', flush=True)


def press(name, key):
    emu.monitor(name, f'sendkey {KEYS[key]} 120')


def a_call(phone, chip, endpoint, me):
    con = phone.con
    start = len(con.text())
    endpoint.call(me.number)
    wait(con, r'telephony: call incoming incoming 1002', start, 60)
    emu.phone_sleep(me.name, 2)
    press(me.name, 'SEND')
    require(endpoint.connected.wait(60), f'the call was not answered: {endpoint.failure}')
    emu.phone_sleep(me.name, 2)
    before, wav = len(endpoint.heard), con.log.parent / 'audio.wav'
    controller_calls(phone, chip, 'in a call')
    since = phone.now()
    emu.phone_sleep(me.name, TALK_S)
    sleeps = phone.trace(since)[0]
    frames = len(endpoint.heard) - before
    require(frames > 40 * TALK_S, f'{frames} speech frames in {TALK_S} s')
    require(not sleeps, f'{len(sleeps)} sleeps in a call')
    require(wav.stat().st_size > 44, 'no sound')
    press(me.name, 'END')
    require(endpoint.released.wait(60), 'the call was not released')
    until('not registered again', lambda: gsmnet_call.returned_to_idle(con.text()[start:]), 90)
    print(f'{me.name} call: answered, {frames} frames in {TALK_S} s', flush=True)


def check(phone, chip, endpoint, me):
    con, phone.transfers = phone.con, 0
    phone.ask('powerd set backlight 5', r'powerd: set 0')
    phone.ask('bt on', r'bt: state (?:ready|starting) error 0', 60)
    wait(con, r'bluetooth: controller ready', 0, 60)
    wait(con, r'No PDP context in', 0, 240)
    steady(con, lambda: both_asleep(phone, chip, 1, 'registered'))
    controller_calls(phone, chip, 'registered')
    steady(con, lambda: both_asleep(phone, chip, 2, 'after its call'))

    steady(con, lambda: gsmnet_sms.named_exchange(me, 'Привет'))
    steady(con, lambda: both_asleep(phone, chip, 2, 'after a message'))

    steady(con, lambda: a_call(phone, chip, endpoint, me), endpoint)
    steady(con, lambda: both_asleep(phone, chip, chip.sleeps, 'after a call'))

    require(phone.ask('bt off', r'bt: state (?:off|stopping) error (-?\d+)', 60)[1] == '0', 'off')
    m = wait(con, r'bt: controller slept=(\d+) called=(\d+) missed=(\d+) woken=(\d+) retries=(\d+) refusals=(\d+)\r?\n',
             0, 30)
    require(int(m[2]) == chip.calls and m[3] == m[6] == '0', m[0])
    require(not chip.early, f'{len(chip.early)} packets for a sleeping controller')


def main():
    a = options(__doc__).parse_args()
    require(a.phone in BLUEMOON, f'the {a.phone} has no Bluetooth')
    endpoint = Caller()
    with tempfile.TemporaryDirectory(prefix='fw89-bm-') as tmp, \
            BlueMoon(Path(tmp) / 'usart1', ROOT / 'build/run' / a.name / 'trace.log') as chip:
        chip.wake_phone = phone_wire(a.name)
        with phone_on_network(a, '--codecs', 'fr', '--mncc', started=lambda: endpoint.start(ROOT / 'build/gsmnet'),
                              stopping=endpoint.close, ready=no_internet, prepare=empty_store if a.phone == 's66' else lambda flash: None,
                              emu_options=['--wav', '--battery', '4000', '--bt-serial', chip.path, *TRACE]) as con:
            me = SimpleNamespace(name=a.name, board=a.phone, number=gsmnet.msisdn(gsmnet_call.IMSI),
                                 log=ROOT / 'build/run' / a.name / 'serial.log')
            check(Watched(a.name), chip, endpoint, me)
            require(not re.search(FAULT, con.text()), 'a crash in the log')
    print(f'PASS {a.phone}: paging, a message and a call with Bluetooth on')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, gsmnet_sms.Failure) as exc:
        sys.exit(f'FAIL {exc!r}')
