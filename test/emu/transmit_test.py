#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Developer → GSM transmit in the emulator (decisions D38; doc/ui/README.md, "Main menu").

The debug flash image with the UI's trace and fixed test settings in /data/fw89var/fw89-test.cfg,
the serial console on. Menu → Developer, the last row:
  el71, s75 (a flash image transmits unless set off):
    on:      "telephony: transmit on" at the start; the row says On (transmit-on);
    off:     the centre key keeps the setting ("telephony: transmit setting off 0") and offers a
             restart (transmit-off-dialog); Restart goes through powerd and FW89 starts again with
             "telephony: transmit off"; the row says Off (transmit-off);
    on:      the centre key keeps "on" ("telephony: transmit setting on 0"), the dialog's Restart,
             and the next start says "telephony: transmit on" again.
  s68 (no transmit calibration block 27, D38's G6 amendment: refused at every start, a real
  refusal, nothing injected):
    refused: "telephony: transmit refused (calibration, ...)" at the start; the row says why
             (transmit-refused);
    off:     the centre key keeps "off" and offers no restart (the session doesn't transmit);
    on:      refused at the request ("telephony: transmit setting refused (calibration, ...)"):
             the dialog says why (transmit-refused-dialog), and after `fw89 restart` the start
             says "telephony: transmit off": the refused "on" changed nothing.
Each shot is compared with test/emu/<board>/goldens/transmit-NAME.png once the boot's stack has
registered, or camped when it may not transmit (uidemo.wait_registered). The instance is stopped
and its run folder kept only on failure.

  test/emu/transmit_test.py --board el71|s75|s68 [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import EMU, ROOT, Phone, boot_screen_gone, emu_ok, run, wait_registered  # noqa: E402

CFG = 'trace=1\nnoanim=1\nclock=14:41\ndate=2026-12-18\nlang=en\ntheme=dark\nbuild=fixed\n'
STATUS = 'ui-status batt=76 card=0 play=none charging=0 locked=0'
TX_START = re.compile(rb'telephony: transmit (on|off|refused \(([^,)\r\n]*)[^)\r\n]*\))\r?\n')
SETTING = re.compile(rb'telephony: transmit setting (?:(on|off) (-?\d+)|refused \(([^,)\r\n]*))')
KEYS = re.compile(rb'ui(?:-state)?: (?:shown )?\S+ keys (\d+)\r?\n')
CRASH = re.compile(rb'up_assert|PANIC|ui: FAIL|Assertion failed|stack overflow')


class Failed(Exception):
    pass


class Test:
    def __init__(self, a, phone, rundir):
        self.a, self.phone, self.rundir = a, phone, rundir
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

    def open_row(self):
        p = self.phone
        for k in ('center', '2'):
            self.step(p.key(k))
        if p.path != 'developer/developer':
            raise Failed(f'front is {p.path}, expected developer/developer')
        self.step(p.key('up'))

    def shot(self, what):
        out = self.rundir / f'transmit-{what}.png'
        golden = ROOT / 'test/emu' / self.a.board / 'goldens' / f'transmit-{what}.png'
        if err := wait_registered(self.phone.name):
            self.failures.append(f'{what}: {err}')
        elif self.a.update_goldens:
            if emu_ok('shot', self.phone.name, out):
                golden.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(out, golden)
                print(f'shot: {golden.relative_to(ROOT)}', flush=True)
            else:
                self.failures.append(f'screenshot {out.name} failed')
        else:
            diff = out.with_name(out.stem + '-diff.png')
            if not emu_ok('shot', self.phone.name, out, '--compare', golden, '--diff', diff):
                self.failures.append(f'{out.name} differs from {golden.relative_to(ROOT)}')

    def switch(self, want):
        """The centre key on the row; the setting's line must say WANT ("on 0", "off 0",
        "refused calibration"). Returns the log offset before the key."""
        p = self.phone
        start = p.size()
        self.step(p.key('center'))
        m = p.wait(SETTING, start, 10)
        if not m:
            raise Failed('the row sent no transmit setting')
        got = (f'{m.group(1).decode()} {m.group(2).decode()}' if m.group(1) else
               f'refused {m.group(3).decode()}')
        print(f'setting: "{m.group(0).decode().strip()}"', flush=True)
        if got != want:
            raise Failed(f'the setting said {got}, expected {want}')
        return start

    def restart_from_dialog(self, want):
        p = self.phone
        if p.path != 'developer/developer+dialog':
            raise Failed(f'front is {p.path}, expected the restart dialog')
        start = p.size()
        emu_ok('key', p.name, f'{p.keys["soft_left"]}:120')
        if not p.wait(re.compile(rb'powerd: restart request\r?\n'), start, 30):
            raise Failed('Restart did not ask powerd')
        m = p.wait(re.compile(rb"power: restart: SCU reset as the stock's"), start, 60)
        if not m:
            raise Failed('no "power: restart: SCU reset ..."')
        print('restart: through powerd', flush=True)
        self.booted(m.end(), want)

    def flash_board(self):
        self.booted(0, 'on')
        self.open_row()
        self.shot('on')
        self.switch('off 0')
        if self.phone.path != 'developer/developer+dialog':
            raise Failed('no restart offered after turning it off')
        self.shot('off-dialog')
        self.restart_from_dialog('off')
        self.open_row()
        self.shot('off')
        self.switch('on 0')
        self.restart_from_dialog('on')
        print('PASS steps: on, off and restart, on and restart', flush=True)

    def refused_board(self):
        m = self.booted(0, 'refused')
        if m.group(2) != b'calibration':
            raise Failed(f'refused for {m.group(2).decode()}, expected calibration')
        self.open_row()
        self.shot('refused')
        self.switch('off 0')
        if self.phone.path != 'developer/developer':
            raise Failed(f'front is {self.phone.path}: a restart offered though nothing changes')
        self.switch('refused calibration')
        if self.phone.path != 'developer/developer+dialog':
            raise Failed('no dialog for the refused "on"')
        self.shot('refused-dialog')
        self.step(self.phone.key('soft_right'))
        start = self.phone.size()
        emu_ok('serial', self.phone.name, '--send', 'fw89 restart\\r')
        m = self.phone.wait(re.compile(rb"power: restart: SCU reset as the stock's"), start, 60)
        if not m:
            raise Failed('"fw89 restart" did not reset')
        self.booted(m.end(), 'off')
        print('PASS steps: refused at start, off kept, on refused, off after restart', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: transmit-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the screenshots to the goldens instead of comparing')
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
    test = Test(a, Phone(name, a.board), rundir)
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
