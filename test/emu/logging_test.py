#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Developer → Logging, the key lines and the keypad lock's screen timer (decisions D143).

The flash image with the UI's trace, the serial console on; times are the phone's (the
"up=" stamps of dmesg.log):
  keys:   the "ui-stats: key" lines are on the serial console; dmesg.log has only those of keys
          that took 300 ms or more;
  lock:   "#" held on the idle screen: the screen goes off 3 s later, "#" let go in between;
          with a key pressed within the 3 s it stays on;
  off:    Developer → Logging: nothing after it reaches dmesg.log, nor after a restart;
  on:     switched on again, new lines do.
The instance is stopped and its run folder kept only on failure.

  test/emu/logging_test.py --board el71|s75|s68|c81 [--name N] [--no-build]
"""
import argparse
import os
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import EMU, ROOT, Phone, boot_screen_gone, emu, emu_ok, run  # noqa: E402

CFG = 'trace=1\nnoanim=1\nlang=en\ntheme=dark\n'
STATUS = 'ui-status batt=76 card=0 play=none charging=0 locked=0'
KEYS = re.compile(rb'ui(?:-state)?: (?:shown )?\S+ keys (\d+)\r?\n')
KEY_LINE = re.compile(rb'ui-stats: key \S+ [^\r\n]*total ([\d.]+) ms[^\r\n]*queued ([\d.]+) ms')
FLUSHED = r'logs: flush -?\d+'
LONG = re.compile(rb'up=([\d.]+) ui: key long')
PRESS = re.compile(rb'up=([\d.]+) ui: key press')
SCREEN_OFF = re.compile(rb'up=([\d.]+) powerd: screen off')
CRASH = re.compile(rb'up_assert|PANIC|ui: FAIL|Assertion failed|stack overflow|missed its heart')
DELAY = 3.0


class Failed(Exception):
    pass


class Test:
    def __init__(self, phone):
        self.phone = phone

    def step(self, err):
        if err:
            raise Failed(err)

    def raw_key(self, name, ms=120):
        emu_ok('key', self.phone.name, f'{self.phone.keys[name]}:{ms}')

    def sync(self):
        """Takes over the UI's key count after raw_key()."""
        emu_ok('serial', self.phone.name, '--send', 'fw89 ui-state\\r', '--expect',
               r'ui-state: \S+ keys \d+', '--timeout', 30)
        self.phone.releases = int(KEYS.findall(self.phone.log.read_bytes())[-1])

    def booted(self, start):
        p = self.phone
        if not p.wait(re.compile(rb'fw89_main: bus OK'), start, 120):
            raise Failed('no "fw89_main: bus OK"')
        released = re.compile(rb'input: END released\r?\n')
        if p.wait(re.compile(rb'input: END held at start'), start, 5) and \
                not p.wait(released, start, 1):
            self.raw_key('end')
            if not p.wait(released, start, 20):
                raise Failed('no "input: END released"')
        if not boot_screen_gone(p.name):
            raise Failed('the boot screen stayed up')
        self.sync()
        self.step(p.command(STATUS))

    def dmesg(self):
        p = self.phone
        for n in range(2):
            start = p.size()
            if n:
                emu_ok('serial', p.name, '--send', 'cat /data/fw89var/logs/dmesg.log\\r')
            if not emu_ok('serial', p.name, '--send', 'fw89 logs flush\\r', '--expect', FLUSHED,
                          '--timeout', 90):
                raise Failed('no answer to "fw89 logs flush"')
        return p.log.read_bytes()[start:]

    def size(self):
        """dmesg.log's size after a flush. Lines counted in cat's output can be cut by others."""
        p = self.phone
        emu_ok('serial', p.name, '--send', 'fw89 logs flush\\r', '--expect', FLUSHED,
               '--timeout', 90)
        for _ in range(3):
            start = p.size()
            emu_ok('serial', p.name, '--send', 'ls -l /data/fw89var/logs\\r')
            if m := p.wait(re.compile(rb'-[-rwx]{9} [^\r\n]*?(\d+) \d{4}-\d\d-\d\d[^\r\n]* dmesg\.log\r?\n'), start, 10):
                if (size := int(m.group(1))) < 1000:
                    raise Failed(f'dmesg.log has only {size} bytes: {m.group(0)}')
                return size
        raise Failed('no size of dmesg.log')

    def restart(self):
        start = self.phone.size()
        emu_ok('serial', self.phone.name, '--send', 'fw89 restart\\r')
        m = self.phone.wait(re.compile(rb"power: restart: SCU reset as the stock's"), start, 60)
        if not m:
            raise Failed('"fw89 restart" did not reset')
        self.booted(m.end())

    def keys(self):
        for k in ('center', 'down', 'soft_right'):
            self.step(self.phone.key(k))
        lines = KEY_LINE.findall(self.phone.log.read_bytes())
        slow = sum(float(t) + float(q) >= 299 for t, q in lines)
        text = self.dmesg()
        got = text.count(b'ui-stats: key')
        print(f'keys: {len(lines)} on the console ({slow} slow), {got} in dmesg.log', flush=True)
        if not lines:
            raise Failed('keys: no "ui-stats: key" on the serial console')
        if not PRESS.search(text):
            raise Failed('keys: dmesg.log has not the trace\'s lines')
        if got > slow:
            raise Failed('keys: dmesg.log has the lines of quick keys')

    def lock_times(self, after=None):
        # Live console output can split a line of cat. Reread the file, without replaying keys.
        for _ in range(3):
            text = self.dmesg()
            locks, presses, screens = LONG.findall(text), PRESS.findall(text), SCREEN_OFF.findall(text)
            if locks and presses and screens:
                locked, key, off = float(locks[-1]), float(presses[-1]), float(screens[-1])
                if after is None or after < locked <= key:
                    return locked, key, off
        raise Failed('lock: incomplete timestamps in dmesg.log')

    def lock(self):
        p = self.phone
        start = p.size()
        self.raw_key('hash', 1500)
        if not p.wait(re.compile(rb'powerd: screen off'), start, 20):
            raise Failed('lock: the screen stayed on')
        locked, _, off = self.lock_times()
        took = off - locked
        print(f'lock: screen off after {took:.2f} s', flush=True)
        if not DELAY - 0.2 <= took <= DELAY + 1:
            raise Failed('lock: not 3 s')
        for _ in range(3):
            self.raw_key('down')         # lights the screen
            self.raw_key('hash', 1500)   # unlocks
            self.raw_key('hash', 1500)   # locks
            self.raw_key('down')
            emu.phone_sleep(p.name, DELAY + 2)
            locked, key, off = self.lock_times(after=locked)
            if key - locked < DELAY:
                break
            print(f'lock: the key came after {key - locked:.1f} s, again', flush=True)
        else:
            raise Failed('lock: no key within 3 s of the lock')
        if off > key:
            raise Failed(f'lock: the screen went off though a key came after {key - locked:.1f} s')
        print(f'lock: a key after {key - locked:.1f} s keeps the screen on', flush=True)
        self.raw_key('hash', 1500)
        self.sync()
        self.step(p.command(STATUS))

    def switch(self):
        p = self.phone
        for k in ('center', '2', '3'):
            self.step(p.key(k))
        if p.path != 'developer/developer':
            raise Failed(f'front is {p.path}, expected developer/developer')

    def logging(self):
        self.switch()
        size = self.size()
        if b'logs: switched off' not in self.dmesg():
            raise Failed('off: dmesg.log does not end with "logs: switched off"')
        self.step(self.phone.key('end'))
        if (n := self.size()) != size:
            raise Failed(f'off: dmesg.log went from {size} to {n} bytes')
        self.restart()
        self.step(self.phone.key('down'))
        if (n := self.size()) != size:
            raise Failed(f'off: after a restart dmesg.log went from {size} to {n} bytes')
        print(f'off: dmesg.log stays at {size} bytes, over a restart too', flush=True)
        self.step(self.phone.key('end'))
        self.switch()
        self.step(self.phone.key('end'))
        text = self.dmesg()
        if b'logs: switched on' not in text or not PRESS.search(text, text.rfind(b'switched on')):
            raise Failed('on: dmesg.log has no new lines')
        print('on: new lines reach dmesg.log', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: logging-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: set FW89_FULLFLASH_{a.board.upper()} or --base')
        sys.exit(77)
    out = ROOT / 'build' / a.board
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board])
    name = a.name or f'logging-{a.board}'
    data = out / f'{Path(name).name}-data'
    shutil.rmtree(data, ignore_errors=True)
    (data / 'fw89var').mkdir(parents=True)
    (data / 'fw89var' / 'fw89-test.cfg').write_text(CFG)
    flash = out / f'flash-{Path(name).name}.bin'
    run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board,
         '--base', str(Path(base).resolve()), '--data-dir', data, '--out', flash])
    rundir = ROOT / 'build/run' / name
    test = Test(Phone(name, a.board))
    failures = []
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'])
    try:
        test.booted(0)
        test.keys()
        test.lock()
        test.logging()
    except Failed as e:
        failures.append(str(e))
    finally:
        emu_ok('stop', name)
    log = test.phone.log.read_bytes() if test.phone.log.exists() else b''
    if crash := CRASH.search(log):
        failures.append(f'{crash.group(0).decode()} on the console')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: logging')
    shutil.rmtree(data, ignore_errors=True)
    flash.unlink(missing_ok=True)
    flash.with_name(f'{flash.stem}-data.img').unlink(missing_ok=True)
    if not failures:
        shutil.rmtree(rundir, ignore_errors=True)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
