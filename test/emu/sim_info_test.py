#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Developer → SIM card with the emulator's card: one that works and then fails, one that waits for its
PIN, GSM turned off, and no card at all.

"fw89 sim info" prints the screen's text; the screen is opened with the keys and shot in each case.
The saved file has the numbers only when they are asked for, and dmesg.log never does."""
import json
import re
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
from sim_phone import Phone, Failure, check, emu, device, flash_for, options, parse

PIN = '7391'


def entry(name='', number=''):
    """EF-ADN: 14 bytes of name, the number's length, its type, ten bytes of digits."""
    alpha = name.encode().hex().upper().ljust(28, 'F')
    if not number:
        return alpha + 'FF' * 14
    digits = number.ljust(20, 'F')
    bcd = ''.join(digits[i + 1] + digits[i] for i in range(0, 20, 2))
    return alpha + f'{1 + (len(number) + 1) // 2:02X}81' + bcd + 'FFFF'


# Three contacts, one without a name and one without a number; four messages: read, unread, sent and
# to be sent. A deleted one keeps its text behind the status 0.
CONTACTS = [entry('Anna', '1001'), entry(number='1002'), 'FF' * 28, entry('Name only')] + ['FF' * 28] * 246
MESSAGES = [status + 'FF' * 175 for status in ('01', '03', '05', '07', '00')] + ['00' + 'FF' * 175] * 15


class Case:
    def __init__(self, args, label, flash, storage, pin=None):
        self.phone = Phone(f'{args.name}-{label}', args.board, '1000', flash)
        self.label = label
        sim = ['--sim', 'none']
        if storage:
            chv = dict(pin=PIN, attempts=3, puk='12345678', unblock_attempts=10)
            storage.write_text(json.dumps(dict(chv1=dict(chv, enabled=bool(pin)), chv2=chv, files={
                '3F00/7F10/6F3A': dict(records=CONTACTS), '3F00/7F10/6F3C': dict(records=MESSAGES)})))
            sim = ['--sim', 'virtual', '--sim-storage', str(storage)]
        check(emu, 'start', self.phone.name, '--device', device(args), '--flash', flash,
              '--serial', '--rw', *sim, '--gsm', 'cell')

    def __enter__(self):
        self.phone.wake()
        return self

    def __exit__(self, *_):
        emu('stop', self.phone.name)

    def console(self, command, done):
        start = self.phone.log.stat().st_size
        check(emu, 'serial', self.phone.name, '--send', command + r'\r', '--expect', done, '--timeout', '40')
        return self.phone.log.read_bytes()[start:].decode(errors='replace')

    def info(self):
        text = self.console('fw89 sim info', 'developer: OK')
        return re.findall(r'(?m)^sim: ([^\r\n]*)', text)

    def until(self, *wanted, timeout=120):
        """The lines once each of WANTED (regular expressions) is among them."""
        deadline = time.monotonic() + timeout
        while True:
            lines = self.info()
            missing = [w for w in wanted if not any(re.search(w, line) for line in lines)]
            if not missing:
                return lines
            if time.monotonic() > deadline:
                raise Failure(f'{self.phone.name}: no {missing} in\n  ' + '\n  '.join(lines))
            time.sleep(1)

    def settled(self, timeout):
        """The page doesn't stay at "Reading the card"."""
        deadline = time.monotonic() + timeout
        while any(line.startswith('Reading') for line in self.info()):
            if time.monotonic() > deadline:
                raise Failure(f'{self.phone.name}: still reading the card after {timeout} s')
            time.sleep(1)

    def shot(self, name):
        shown = re.findall(r'ui: shown (\S+)', self.phone.log.read_text(errors='replace'))
        if shown[-1].endswith('+error'):  # a read refused: the page is behind its message
            self.keys('f2')
        self.phone.shot(self.phone.log.parent, f'{self.label}-{name}')

    def keys(self, *names):
        for name in names:
            self.phone.press(name + ':120')
            time.sleep(0.6)

    def open(self):
        """Developer, and its sixth row unless the page is still open in it."""
        self.console('fw89 app-open developer', 'app-open: OK')
        time.sleep(2)
        shown = re.findall(r'ui: shown (\S+)', self.phone.log.read_text(errors='replace'))
        if shown[-1] != 'developer/developer-sim':
            self.phone.pos = self.phone.log.stat().st_size
            self.keys('6')
            self.phone.await_line('ui: shown developer/developer-sim')

    def read(self):
        """Options, Read again."""
        self.keys('f1', 'kp_enter')

    def saved(self, row, whole):
        """Options, then one of the two rows that save; the file's text."""
        self.console(r'nsh rm -f /data/fw89var/logs/sim-*.txt', r'\$ |rm')
        self.keys('f1', *['down'] * row, 'kp_enter')
        time.sleep(3)
        self.shot('saved-numbers' if whole else 'saved')
        names = re.findall(r'sim-[\d-]+\.txt', self.console('ls /data/fw89var/logs', r'\$ |dmesg\.log'))
        if not names:
            raise Failure(f'{self.phone.name}: nothing saved in /data/fw89var/logs')
        text = self.console(f'cat /data/fw89var/logs/{names[-1]}', 'Card last read')
        numbers = dict(re.findall(r'(IMSI|ICCID): ([^\r\n]*)', text))
        long = [n for n in numbers.values() if re.fullmatch(r'\d{15,20}', n)]
        if len(numbers) != 2 or len(long) != (2 if whole else 0):
            raise Failure(f'{self.phone.name}: the saved file has {numbers}, whole numbers {whole}')
        return list(numbers.values())


def works(args, flash, storage):
    with Case(args, 'ok', flash, storage) as c:
        c.phone.await_line('telephony: registered ', timeout=240)
        c.info()
        c.open()
        # Opened, the screen has the rest of the card read: every record of the lists.
        # On a loaded host a byte's end can come late, and the driver repeats the command.
        lines = c.until(r'^(Works|Errors: \d+\. All repeated)', '^Home network: 001-01', '^Contacts: 3 of 250$', '^Messages: 4 of 20, unread 1$',
                        '^PIN: off', r'^ATR: 3[BF] ', '^Last area: ', '^Card last read')
        c.shot('top')
        for page in range(2, 7):
            c.keys('9')
            c.shot(f'page-{page}')
        c.keys(*['3'] * 6)
        numbers = [line for line in lines if re.match('(IMSI|ICCID): ', line)]
        if len(numbers) != 2 or any(re.search(r'\d{5}', line) for line in numbers):
            raise Failure(f'{c.phone.name}: the console shows a number: {numbers}')
        print(args.board, 'read:', *[x for x in lines if re.match('Works|Errors|Contacts|Messages|Commands|Average|Slowest', x)],
              sep='\n  ', flush=True)

        c.saved(1, whole=False)
        whole = c.saved(2, whole=True)

        # One answer lost: repaired and counted.
        c.console('fw89 sim lose 1', 'sim: lose 0')
        c.read()
        c.until(r'^Errors: \d+\. All repeated', r'no answer: .*repeated successfully', '^Resets after no answer: 1')
        c.shot('repaired')

        # A card that starts, but answers no command any more, and comes back.
        c.console('fw89 sim lose 1000', 'sim: lose 0')
        c.read()
        c.until(r'^The card stopped answering at \d\d:\d\d', "^State: doesn't answer any more",
                '^Home network: 001-01', '(no answer|line error): .*not repaired')  # lost before or within an answer
        c.until(r'^Contacts: not readable: .*\(before: 3 of 250\)')
        c.shot('lost')
        c.console('fw89 sim lose 0', 'sim: lose 0')
        c.console('fw89 sim atr', 'sim: atr 0')
        c.until(r'^The card stopped answering at .*, back at', '^State: answers')
        c.settled(120)
        c.shot('back')

        # GSM off as the user turns it off: END on the idle screen, its third row.
        c.phone.pos = c.phone.log.stat().st_size
        c.keys('f4', 'f4', 'down', 'down', 'kp_enter')
        c.phone.await_line('telephony: gsm off - signal 0')
        c.until('^GSM is off: the card', '^State: answered before GSM', '^Home network: 001-01')
        c.settled(20)
        c.open()
        c.shot('gsm-off')

        c.console('fw89 logs flush', 'logs: ')
        log = c.console('cat /data/fw89var/logs/dmesg.log; echo log-read', r'(?m)^log-read')
        if 'gsm off - signal 0' not in log:  # rotated since
            log += c.console('cat /data/fw89var/logs/dmesg.old.log; echo log-read', r'(?m)^log-read')
        if 'gsm off - signal 0' not in log:
            raise Failure(f'{c.phone.name}: GSM off is not in the logs')
        for number in whole:
            if number in log:
                raise Failure(f'{c.phone.name}: a number of the card is in dmesg.log')


def asks_pin(args, flash, storage):
    with Case(args, 'pin', flash, storage, PIN) as c:
        c.phone.await_line('telephony: pin required')
        c.phone.await_line('telephony: summary 5 ', timeout=90)
        lines = c.until('^The card waits for the PIN', '^PIN: on, tries left 3', '^PIN entered: no',
                        '^ICCID: ', '^Contacts: not readable: PIN not entered')
        if any(re.match('IMSI: ', line) for line in lines):
            raise Failure(f'{c.phone.name}: a file behind the PIN was read')
        c.keys('f2')
        c.open()
        c.shot('top')
        c.keys('f2', 'f2')


def no_card(args, flash):
    with Case(args, 'none', flash, None) as c:
        c.phone.await_line('sim: no ATR')
        lines = c.until('^No card answers', '^State: no answer', 'start: no answer', '^ATR: none',
                        "^Messages: not readable: the card doesn't answer")
        if any(re.match('(PIN|Home network|Works)', line) for line in lines):
            raise Failure(f'{c.phone.name}: tells what no card said: {lines}')
        c.open()
        c.shot('top')


def main():
    parser = options(__doc__, 'sim-info')
    args = parse(parser)
    storage = ROOT / 'build' / f'{args.name}-{args.board}-sim.json'
    storage.parent.mkdir(exist_ok=True)
    try:
        flash = args.flash.resolve() if args.flash else flash_for(args.board, args.name)
        no_card(args, flash)
        asks_pin(args, flash, storage)
        works(args, flash, storage)
    except Failure as error:
        print('FAIL', error)
        return 1
    finally:
        storage.unlink(missing_ok=True)
    print('PASS SIM card screen: no card, PIN asked, read, repaired, lost and back, GSM off, saved', args.board)
    return 0


if __name__ == '__main__':
    sys.exit(main())
