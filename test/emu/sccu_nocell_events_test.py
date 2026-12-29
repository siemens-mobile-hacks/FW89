#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What ends or meets the rest between two searches without a cell (doc/sleep.md "Without a cell").

GSM on, no network, the screen off. Each event comes while the oscillator is off, a few seconds into
a rest, and has to be served; afterwards the phone sleeps again in a rest:
  charger    plugged in and out (the PMIC's interrupt)
  usb        a USB cable in and out
  sim        an item of the SIM's own menu, once with the card's first answers lost
  call       a call to a number and to 112: both refused without a cell, and no search for them
  network    the manual choice of a network: a search at once, and none found
  radio      GSM off, then on again: a search at once
  clock      set back by an hour: the next search comes in its time
  bluetooth  another controller connects
  alarm      rings in its second
  sound      a tone that starts in a rest and plays on through a search into the next rest: whole, without a
             gap, and no sleep under it
Over the whole run no sleep with the receiver's supply on (EL71, S75), and the PMIC watchdog served
within its window. Every time is the phone's, from the trace: its STM stands still in a sleep, and on a loaded
host an answer comes long after what it answers. "fw89 time" before a command reads the RTC, which stamps
the command in the trace; the clock set and the next alarm armed, as soon as one rings, are the RTC's writes.

  test/emu/sccu_nocell_events_test.py --board el71|e71|s75|s68|c81 [--name N] [--no-build] [--only EVENT ...]
"""
import argparse
from contextlib import nullcontext
import math
import os
import re
import struct
import sys
import tempfile
import threading
import wave
from pathlib import Path

import numpy as np

import alarm_start_test as alarms
from bt_sleep_test import page
from power_test import RTC_CNT, Phone
from sccu_nocell_test import CYCLE_S, PAUSE_S, SEARCH_S, STUCK_S, pauses, until
from sccu_off_test import sleeping
from sccu_sleep_test import (Console, EMU, FW89, PM_RF2_EN, RF_KEPT_ON, ROOT, WDOG_MAX_S, WDOG_MIN_S, emu,
                             emu_ok, run, trace_lines, trace_now, wadog_gaps)

sys.path.insert(0, str(ROOT / 'tools/emu'))
import audio  # noqa: E402
from bt_peer import peer, phone_address  # noqa: E402

TONE_S, TONE_HZ, TONE_RATE = 60, 440, 8000
GAP_S = 0.1
BLOCK_S = 0.025
HEARD = 0.002  # of the tone's own frequency: the S75 begins 20 dB down
AT_ONCE_S = 3
SEARCH_LEAST_S = 4
AHEAD_S, ALARMS = 5, 5
ON_TIME_S = 0.5  # the RTC is written just after the clock
RTC_CNT, RTC_ALARM = f'{RTC_CNT:08X}', f'{alarms.RTC_ALARM:08X}'
CONNECTOR = 'qom-set /machine/peripheral/IO_CONNECTOR accessory '
CHARGER = 'qom-set /machine/peripheral/PMIC charger '
NL = r'\r?\n'


class Failed(Exception):
    pass


class Rest:
    def __init__(self, name, board, bt):
        self.c = Console(name)
        self.name, self.board, self.bt = name, board, bt
        self.trace = self.c.log.parent / 'trace.log'
        self.phone = Phone(name, board)
        self.known, self.read = [], 0

    def log(self, start=0):
        return self.c.log.read_bytes()[start:]

    def size(self):
        return self.c.log.stat().st_size

    def records(self):
        new, self.read = trace_lines(self.trace, self.read)
        self.known += new
        return self.known

    def stamp(self, since, module, rw, addr=None, value=None):
        """When the phone first did that after SINCE."""
        def now():
            return next((t for t, *what in self.records() if t > since and what[:2] == [module, rw] and
                         addr in (None, what[2]) and value in (None, what[3])), None)

        t = until(self.trace, 30, now, step=0.2)
        if t is None:
            raise Failed(f'no {rw} of {module} {addr or ""}')
        return t

    def start(self, line, answer):
        """Sends the command; when the phone began with it."""
        since = trace_now(self.trace)
        self.send(rf'fw89 time\r{line}', answer)
        return self.stamp(since, 'RTC', 'READ', RTC_CNT)

    def wait(self, pattern, start, what, seconds=30):
        if not until(self.trace, seconds, lambda: re.search(pattern.encode(), self.log(start)), step=0.2):
            raise Failed(f'{what} (no {pattern!r} in {seconds} s)')

    def send(self, line, answer, timeout=30):
        text = self.c.send(line, answer, timeout)
        if text is None:
            raise Failed(f'no answer to {line!r}')
        return text

    def asleep(self, what, seconds=3 * CYCLE_S):
        """Asleep, 2 to 20 s into a rest, where the receiver's supply tells when that began."""
        def now():
            records = self.records()
            at = records[-1][0]
            if self.board in RF_KEPT_ON:
                return self.slept(at) and sleeping(self.name)
            on = self.receiver(records)
            return on and 2 < at - on[-1][1] < 20 and sleeping(self.name)

        if not until(self.trace, seconds, now, step=1):
            raise Failed(f'{what}: no sleep in a rest')

    def slept(self, at):
        """The phone was in a rest at that time: its last sleep had only just ended."""
        ends = [s[1] for _, _, rest in pauses(self.records(), False) for s in rest if s[0] < at]
        return bool(ends) and at - ends[-1] < SEARCH_S

    def backlight(self, seconds):
        if 'powerd: set 0' not in self.send(f'fw89 powerd set backlight {seconds}', r'powerd: set -?\d+' + NL):
            raise Failed('the backlight was not set')

    def light(self):
        """On until dark(); dark, the first key only lights it."""
        self.backlight(600)
        states = re.findall(rb'powerd: screen (on|off)', self.log())
        if states[-1:] == [b'off']:
            start = self.size()
            self.phone.key('down', 120)
            self.wait('powerd: screen on', start, 'the key did not light the screen')

    def dark(self):
        self.phone.key('end', 180)
        self.backlight(5)

    def receiver(self, records):
        """When the receiver's supply was on: [from, to]."""
        out, level = [], None
        for t, mod, rw, addr, val in records:
            if mod == 'GPIO' and rw == 'WRITE' and addr == PM_RF2_EN and (val >> 9 & 1) != level:
                level = val >> 9 & 1
                if level:
                    out.append([t, float('inf')])
                elif out:
                    out[-1][1] = t
        return out

    def searches_at_once(self, since, what, seconds=AT_ONCE_S):
        """Awake for SEARCH_LEAST_S in one piece, and that with the receiver on: its start-up alone is short."""
        def now():
            records, at = self.records(), trace_now(self.trace)
            slept = [s[:2] for _, _, rest in pauses(records, False) for s in rest if s[1] > since]
            awake = zip([since] + [end for _, end in slept], [start for start, _ in slept] + [at])
            on = [[since, at]] if self.board in RF_KEPT_ON else self.receiver(records)
            return any(a < since + seconds and min(b, off) - max(a, start) > SEARCH_LEAST_S
                       for a, b in awake for start, off in on if start < since + seconds)

        if not until(self.trace, seconds + SEARCH_LEAST_S + 2, now, step=0.2):
            raise Failed(f'{what}: no search within {seconds} s')


def charger(r):
    r.asleep('charger')
    start = r.size()
    emu.monitor(r.name, CHARGER + 'true')
    r.wait('powerd: charge state=', start, 'the charger was not seen', 5)
    start = r.size()
    emu.monitor(r.name, CHARGER + 'false')
    r.wait('powerd: charge state=(none|idle|off|inhibited)', start, 'the charger is still there')


def usb(r):
    r.asleep('usb')
    start = r.size()
    emu.monitor(r.name, CONNECTOR + 'usb-cable')
    r.wait('usb: pull-up requested', start, 'the USB cable was not seen')
    emu.monitor(r.name, CONNECTOR + 'none')
    r.wait('usb: detached', start, 'the USB cable is still there')


def sim(r):
    for lost in (0, 2):
        r.asleep(f'sim, {lost} answers lost')
        if lost:
            r.send(f'fw89 sim lose {lost}', 'sim: lose 0')
        r.light()
        start = r.size()
        r.send('fw89 app-open simmenu', 'app-open: OK')
        r.wait('ui: shown simmenu/simmenu keys', start, "the SIM's menu did not open")
        r.phone.key('center', 180)
        r.wait('ui: shown simmenu/siminfo keys', start, 'the card did not answer the choice')
        r.phone.key('soft_right', 180)
        r.dark()
    text = r.send('fw89 sim status', r'sim: status [^\r\n]*' + NL)
    if not re.search(r'recoveries [1-9]', text):
        raise Failed(f'no recovery after lost answers: {text}')


def call(r):
    for number in ('1000', '112'):
        r.asleep(f'call to {number}')
        began = r.start(f'fw89 call dial {number}', 'fw89: call dial -101' + NL)
        until(r.trace, 6, lambda: False)
        if r.board in RF_KEPT_ON:
            continue
        on = r.receiver(r.records())
        after = next((n for n, w in enumerate(on) if w[0] > began), None)
        if after and on[after][0] - on[after - 1][1] < PAUSE_S[0]:
            raise Failed(f'the refused call to {number} started a search')


def network(r):
    r.asleep('network')
    r.light()
    start = r.size()
    r.send('fw89 app-open settings page:phone/network', 'app-open: OK')
    r.wait('ui: shown settings/network keys', start, 'the page did not open')
    since, start = trace_now(r.trace), r.size()
    emu_ok('key', r.name, '2:180')
    pressed = r.stamp(since, 'KEYPAD', 'READ')
    r.wait('automatic, searching', start, 'no search for networks')
    r.searches_at_once(pressed, 'the choice of a network')
    r.wait('automatic, none found', start, 'the search for networks did not end', 120)
    r.phone.key('soft_right', 120)
    r.dark()


def radio(r):
    r.asleep('radio')
    r.send('fw89 radio off', 'radio: off 0')
    if not until(r.trace, 20, lambda: sleeping(r.name), step=1):
        raise Failed('radio: no sleep with GSM off')
    r.searches_at_once(r.start('fw89 radio on', 'radio: on 0'), 'GSM on', 8)


def clock(r):
    r.asleep('clock')
    now = r.c.time()
    if not now:
        raise Failed('clock: no time')
    began = r.start(f'fw89 time set {now[0] - 3600}', r'time: set \d+ 0' + NL)
    r.searches_at_once(began, 'the clock set back', CYCLE_S)


def bluetooth(r):
    r.send('fw89 bt on', r'bt: OK[^\r\n]*' + NL, 40)
    addr, result = phone_address(r.bt), []
    r.asleep('bluetooth')
    caller = threading.Thread(target=page, args=(r.bt, addr, result, STUCK_S))
    caller.start()
    caller.join()
    if result != [0]:
        raise Failed(f'the connection: {result}')
    r.asleep('bluetooth: after the link')
    r.send('fw89 bt off', r'bt: OK[^\r\n]*' + NL, 40)


def sound(r):
    r.asleep('sound')
    mark = r.size()
    began = r.start('fw89 audio play /data/tone.wav', 'audio: play 0')
    text = ''

    def over():
        nonlocal text
        text = r.send('fw89 audio status', r'audio: status [^\r\n]*' + NL)
        return 'state=playing' not in text

    if not until(r.trace, TONE_S + 10, over, step=5):
        raise Failed('the tone never ended')
    end = began + TONE_S - 1
    records = r.records()
    slept = [s for _, _, rest in pauses(records, False) for s in rest if began + 1 < s[0] < end]
    if slept:
        raise Failed(f'{len(slept)} sleeps under the tone')
    if r.board not in RF_KEPT_ON:
        whole = [w for w in r.receiver(records) if began < w[0] and w[1] < end]
        if not whole:
            raise Failed('no whole search under the tone')
    if b'dsp: hung' in r.log(mark) or b'restarted after hang' in r.log(mark):
        raise Failed('the DSP hung under the tone')


def heard(name):
    """The capture: one tone of TONE_S without a gap."""
    rate, x = audio.read_wav(ROOT / 'build/run' / name / 'audio.wav')
    x = np.asarray(audio.mono(x), float)
    block = int(rate * BLOCK_S)
    tone = np.exp(-2j * np.pi * TONE_HZ * np.arange(block) / rate) * 2 / block
    loud = [bool(abs(x[i:i + block] @ tone) > HEARD) for i in range(0, len(x) - block, block)]
    if True not in loud:
        raise Failed('the tone was not heard')
    longest = cur = gap = 0
    for on in loud:  # the longest stretch whose silences are shorter than GAP_S
        gap = 0 if on else gap + 1
        cur = cur + 1 if gap * BLOCK_S < GAP_S and (cur or on) else 0
        longest = max(longest, cur)
    best = longest * BLOCK_S
    print(f'sound: {best:.1f}s without a gap', flush=True)
    if not TONE_S - 1 <= best <= TONE_S + 1:
        raise Failed(f'{best:.1f} s of the tone in one piece, not {TONE_S}')


def alarm(r):
    r.light()
    due = alarms.set_alarm(r.phone)
    r.backlight(5)
    for _ in range(ALARMS):
        r.asleep('alarm')
        since, start = trace_now(r.trace), r.size()
        alarms.set_time(r.phone, due - AHEAD_S)
        r.wait(r'ui: shown \S*\+alarm keys', start, 'the alarm did not ring', AHEAD_S + 40)
        clock_set = r.stamp(since, 'RTC', 'WRITE', RTC_CNT, due - AHEAD_S)
        rang = r.stamp(clock_set, 'RTC', 'WRITE', RTC_ALARM, due + alarms.DAY)
        late, slept = rang - clock_set - AHEAD_S, r.slept(rang)
        print(f'alarm: rang {late:+.2f} s from its time, {"asleep" if slept else "awake"} before', flush=True)
        r.phone.key('soft_right', 120)
        if abs(late) > ON_TIME_S:
            raise Failed(f'the alarm rang {late:+.2f} s from its time')
        if slept:
            return
        due += alarms.DAY  # a search ran: once more with the next day's
    raise Failed(f'{ALARMS} alarms and none out of a sleep')


# The sound last: fw89 audio keeps the bus endpoint that fw89 powerd needs too.
EVENTS = [charger, usb, sim, call, network, radio, clock, bluetooth, alarm, sound]


def check(a):
    name = a.name or f'sccu-events-{a.board}'
    base = os.environ[f'FW89_FULLFLASH_{a.board.upper()}']
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board])
    with tempfile.TemporaryDirectory(prefix='nocell-') as tmp:
        data = Path(tmp) / 'data'
        data.mkdir()
        with wave.open(str(data / 'tone.wav'), 'wb') as w:
            w.setparams((1, 2, TONE_RATE, 0, 'NONE', ''))
            w.writeframes(b''.join(struct.pack('<h', int(12000 * math.sin(2 * math.pi * TONE_HZ * i / TONE_RATE)))
                                   for i in range(TONE_S * TONE_RATE)))
        flash = Path(tmp) / 'flash.bin'
        run(FW89 + ['flash', '--board', a.board, '--base', base, '--data-dir', data, '--out', flash])
        use_bt = not a.without_bluetooth and (not a.only or 'bluetooth' in a.only)
        with (peer(Path(tmp) / 'net') if use_bt else nullcontext((None, None))) as (path, _):
            run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
                       '--accessory', 'none', '--gsm', 'off', *(['--bt-socket', path] if use_bt else []), '--wav',
                       '--trace-io', 'SCCU,GPIO,RTC,KEYPAD', '--trace-time'])
            r = Rest(name, a.board, path)
            failures = []
            try:
                if not emu_ok('wait', name, '--serial', 'fw89_main: ui 0', '--timeout', 120):
                    return ['boot']
                r.send('fw89 test-cfg trace=1 noanim=1 lang=en', 'test-cfg: OK')
                r.backlight(5)
                for event in EVENTS:
                    if event is bluetooth and not use_bt:
                        continue
                    if a.only and event.__name__ not in a.only:
                        continue
                    try:
                        event(r)
                        print(f'event: {event.__name__}', flush=True)
                    except (Failed, alarms.Failed) as error:
                        failures.append(f'{event.__name__}: {error}')
                        print('FAIL so far:', failures[-1], flush=True)
                try:
                    r.asleep('at the end')
                except Failed as error:
                    failures.append(str(error))
            finally:
                emu_ok('stop', name)
        records = r.records()
        sleeps = [s for _, _, rest in pauses(records, False) for s in rest]
        if a.board not in RF_KEPT_ON:
            on = r.receiver(records)
            over = sum(any(h[0] < s[1] and h[1] > s[0] for h in on) for s in sleeps)
            if over:
                failures.append(f'{over} sleeps with the receiver on')
        gaps = wadog_gaps(records, sleeps[0][0]) if sleeps else []
        if not gaps or max(gaps) > WDOG_MAX_S or min(gaps) < WDOG_MIN_S:
            failures.append(f'the PMIC watchdog: {min(gaps, default=0)} to {max(gaps, default=0)} s')
        if re.search(rb'PANIC|up_assert', r.log()):
            failures.append('the phone crashed')
        if not a.only or 'sound' in a.only:
            try:
                heard(name)
            except Failed as error:
                failures.append(f'sound: {error}')
        return failures


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--without-bluetooth', action='store_true')
    parser.add_argument('--only', nargs='+', choices=[e.__name__ for e in EVENTS])
    args = parser.parse_args()
    problems = check(args)
    for problem in problems:
        print(f'FAIL {args.board}: {problem}')
    if not problems:
        print(f'PASS {args.board}: events in the rest without a cell')
    sys.exit(bool(problems))
