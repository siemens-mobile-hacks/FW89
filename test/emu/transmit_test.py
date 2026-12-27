#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The bench's transmit switch, "fw89 radio tx on|off", in the emulator (decisions D38).

Debug images only: a phone always transmits unless its start refuses it. The flash image, the
serial console on:
  el71, s75:
    on:      "telephony: transmit on" at the start;
    off:     "telephony: transmit setting off 0", and after `fw89 restart` the start says
             "telephony: transmit off";
    on:      "telephony: transmit setting on 0", and the next start says "transmit on" again.
  s68 (no transmit calibration block 27, D38's G6 amendment: refused at every start, a real
  refusal, nothing injected):
    refused: "telephony: transmit refused (calibration, ...)" at the start;
    off:     kept;
    on:      refused at the request ("telephony: transmit setting refused (calibration, ...)"),
             and after `fw89 restart` the start says "telephony: transmit off": the refused "on"
             changed nothing.
The instance is stopped and its run folder kept only on failure.

  test/emu/transmit_test.py --board el71|s75|s68|c81 [--name N] [--no-build]
"""
import argparse
import os
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import EMU, ROOT, Phone, boot_screen_gone, emu_ok, run  # noqa: E402

CFG = 'trace=1\nnoanim=1\nclock=14:41\ndate=2026-12-18\nlang=en\ntheme=dark\nbuild=fixed\n'
STATUS = 'ui-status batt=76 card=0 play=none charging=0 locked=0'
TX_START = re.compile(rb'telephony: transmit (on|off|refused \(([^,)\r\n]*)[^)\r\n]*\))\r?\n')
SETTING = re.compile(rb'telephony: transmit setting (?:(on|off) (-?\d+)|refused \(([^,)\r\n]*))')
KEYS = re.compile(rb'ui(?:-state)?: (?:shown )?\S+ keys (\d+)\r?\n')
CRASH = re.compile(rb'up_assert|PANIC|ui: FAIL|Assertion failed|stack overflow')


class Failed(Exception):
    pass


class Test:
    def __init__(self, phone):
        self.phone = phone
        self.failures = []

    def step(self, err):
        if err:
            raise Failed(err)

    def booted(self, start, want):
        """The start after byte START: up, END released, the boot screen gone, the key count
        taken over; its "telephony: transmit" line must be WANT ("on", "off", "refused")."""
        p = self.phone
        if not p.wait(re.compile(rb'fw89_main: bus OK'), start, 120):
            raise Failed('no "fw89_main: bus OK"')
        # The emulator holds END at power-on; FW89 ignores it until it is released.
        released = re.compile(rb'input: END released\r?\n')
        if p.wait(re.compile(rb'input: END held at start'), start, 5) and \
                not p.wait(released, start, 1):
            emu_ok('key', p.name, f'{p.keys["end"]}:120')
            if not p.wait(released, start, 20):
                raise Failed('no "input: END released"')
        if not boot_screen_gone(p.name):
            raise Failed('the boot screen stayed up, or "Battery low" came up')
        m = p.wait(TX_START, start, 120)
        if not m:
            raise Failed('no "telephony: transmit ..." at the start')
        got = m.group(1).split(b' ')[0].decode()
        print(f'start: "{m.group(0).decode().strip()}"', flush=True)
        if got != want:
            raise Failed(f'the start says transmit {got}, expected {want}')
        counts = KEYS.findall(p.log.read_bytes(), start)
        p.releases = int(counts[-1]) if counts else 0
        self.step(p.command(STATUS))
        return m

    def switch(self, on, want):
        """The console's switch; the setting's line must say WANT ("on 0", "off 0",
        "refused calibration")."""
        p = self.phone
        start = p.size()
        emu_ok('serial', p.name, '--send', f'fw89 radio tx {on}\\r')
        m = p.wait(SETTING, start, 20)
        if not m:
            raise Failed(f'"fw89 radio tx {on}" printed no transmit setting')
        got = (f'{m.group(1).decode()} {m.group(2).decode()}' if m.group(1) else
               f'refused {m.group(3).decode()}')
        print(f'setting: "{m.group(0).decode().strip()}"', flush=True)
        if got != want:
            raise Failed(f'the setting said {got}, expected {want}')

    def restart(self, want):
        p = self.phone
        start = p.size()
        emu_ok('serial', p.name, '--send', 'fw89 restart\\r')
        m = p.wait(re.compile(rb"power: restart: SCU reset as the stock's"), start, 60)
        if not m:
            raise Failed('"fw89 restart" did not reset')
        self.booted(m.end(), want)

    def flash_board(self):
        self.booted(0, 'on')
        self.switch('off', 'off 0')
        self.restart('off')
        self.switch('on', 'on 0')
        self.restart('on')
        print('PASS steps: on, off and restart, on and restart', flush=True)

    def refused_board(self):
        m = self.booted(0, 'refused')
        if m.group(2) != b'calibration':
            raise Failed(f'refused for {m.group(2).decode()}, expected calibration')
        self.switch('off', 'off 0')
        self.switch('on', 'refused calibration')
        self.restart('off')
        print('PASS steps: refused at start, off kept, on refused, off after restart', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: transmit-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: set FW89_FULLFLASH_{a.board.upper()} or --base')
        sys.exit(77)
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    name = a.name or f'transmit-{a.board}'
    data = out / f'{Path(name).name}-data'
    shutil.rmtree(data, ignore_errors=True)
    (data / 'fw89var').mkdir(parents=True)
    (data / 'fw89var' / 'fw89-test.cfg').write_text(CFG)
    flash = out / f'flash-{Path(name).name}.bin'
    run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board, '--debug',
         '--base', str(Path(base).resolve()), '--data-dir', data, '--out', flash])
    rundir = ROOT / 'build/run' / name
    test = Test(Phone(name, a.board))
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'])
    try:
        if a.board == 's68':
            test.refused_board()
        else:
            test.flash_board()
    except Failed as e:
        test.failures.append(str(e))
    finally:
        emu_ok('stop', name)
    log = test.phone.log.read_bytes() if test.phone.log.exists() else b''
    crash = CRASH.search(log)
    if crash:
        test.failures.append(f'{crash.group(0).decode()} on the console')
    for f in test.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not test.failures else "FAIL"} {a.board}: transmit')
    shutil.rmtree(data, ignore_errors=True)
    flash.unlink(missing_ok=True)
    flash.with_name(f'{flash.stem}-data.img').unlink(missing_ok=True)
    if not test.failures:
        shutil.rmtree(rundir, ignore_errors=True)
    sys.exit(1 if test.failures else 0)


if __name__ == '__main__':
    main()
