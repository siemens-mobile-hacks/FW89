#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A drive whose last format was interrupted (D125), in the emulator.

FW89 is installed on a copy of the board's fullflash, and the format of the stock /cache volume is
then cut as a power loss would leave it:
  el71, s75: FFS_1's first blocks formatted and empty, the next one's header written part way
             (state FC), the rest erased (doc/storage.md, "A format that was cut");
  s66:       every FFS_B block erased and its header written part way (state FC).
sieffs mounts such a volume empty and read-only. Two starts:
  1. found:   "storage: /cache: its last format was interrupted", then once the UI is up the
              question (golden cut-format-found); END is Not now, which
              leaves it read-only ("ui: /cache: the user chose not to format it now") and stays
              on the idle screen; Settings > Storage then has a "Finish format" row, which asks
              again, after another Not now too; Format formats it ("storage: /cache: formatted on
              the user's yes, read-write"; golden cut-format-done);
  2. again:   after a system reset /cache mounts as a formatted volume, and nothing asks.
Goldens: test/emu/<board>/goldens/cut-format-{found,done}.png. The instance is always stopped.

  test/emu/cut_format_test.py --board el71|s75|s66 [--base FLASH] [--name N] [--no-build]
                              [--update-goldens]
"""
import argparse
import json
import os
import re
import shutil
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from power_test import EMU, ROOT, Phone, emu_ok, run  # noqa: E402
from uidemo import boot_screen_gone  # noqa: E402
from erase_drives_test import full_path, install  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402

HOLD = 120
FOUND = rb'storage: /cache: its last format was interrupted, read-only until formatted'
ASKED = rb'ui: storage settings\.cut_found /cache'
LATER = rb'ui: /cache: the user chose not to format it now, read-only'
CHOSE = rb'ui: /cache: the user chose to format it'
FORMATTED = rb"storage: /cache: formatted on the user's yes, read-write"
DONE = rb'ui: storage settings\.cut_done /cache'
CRASH = re.compile(rb'up_assert|PANIC|ui: FAIL|Assertion failed|storage: /cache: FAIL')
# The S66's stock FFS_B (tools/boardgen/boardgen.py SGOLD_MAPS 'a'), 128 KiB blocks.
S66_CACHE = (0x260000, 0x2E0000)
S66_BLOCK = 0x20000


class Failed(Exception):
    pass


def header(name, count, state):
    """A block header as sieffs writes it: the name, the erase counter, the state word."""
    return (name.encode().ljust(8, b'\0') + count.to_bytes(2, 'little') + b'\0\0' +
            state.to_bytes(4, 'little'))


def cut_newsgold(board, flash):
    """FFS_1 (/cache): three blocks formatted and empty, the fourth's header at FC, the rest
    erased: a format a cut of power stopped on its fifth block's way."""
    m = json.loads((ROOT / 'build' / board / 'gen/flashmap.json').read_bytes())
    v = next(v for v in m['stock_ffs'] if v['mount'] == '/cache')
    block, start = m['flash']['block'], v['start'] - m['flash']['base']
    elka = board == 'el71'
    data = bytearray(flash.read_bytes())
    for i in range(v['size'] // block):
        at = start + i * block
        hdr = at + block - 32 if elka else at
        count = int.from_bytes(data[hdr + 8:hdr + 10], 'little')
        data[at:at + block] = b'\xff' * block
        if i < 4:
            data[hdr:hdr + 16] = header(v['name'], count, 0xFFFFFFF0 if i < 3 else 0xFFFFFFFC)
    flash.write_bytes(data)


def cut_s66(flash):
    data = bytearray(flash.read_bytes())
    for at in range(*S66_CACHE, S66_BLOCK):
        count = int.from_bytes(data[at + 8:at + 10], 'little')
        data[at:at + S66_BLOCK] = b'\xff' * S66_BLOCK
        data[at:at + 16] = header('FFS_B', count, 0xFFFFFFFC)
    flash.write_bytes(data)


def need(log, pattern, start, what, timeout=60):
    """PATTERN in log() from START within TIMEOUT seconds of the phone's time (log.name's)."""
    deadline = emu.PhoneDeadline(log.name, timeout)
    while not deadline.expired():
        m = re.compile(pattern).search(log(), start)
        if m:
            return m
        time.sleep(0.1)
    raise Failed(what)


def shot(name, board, what, update, out):
    """The screen against test/emu/<board>/goldens/cut-format-<what>.png."""
    png = out / f'{board}-cut-format-{what}.png'
    golden = ROOT / 'test/emu' / board / 'goldens' / f'cut-format-{what}.png'
    emu.phone_sleep(name, 1)
    if update:
        if not emu_ok('shot', name, png):
            raise Failed(f'screenshot {png.name} failed')
        golden.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(png, golden)
    elif not emu_ok('shot', name, png, '--compare', golden, '--diff', png.with_suffix('.diff.png')):
        raise Failed(f'{png.name} differs from {golden.relative_to(ROOT)}')
    print(f'shot: {png}', flush=True)


class Keys:
    """Presses by role: the board's keymap (el71, s75) or the S66's monitor key codes."""

    S66 = {'soft_left': 'f1', 'soft_right': 'f2', 'center': 'kp_enter', 'down': 'down',
           'end': 'f4', 'hash': 'kp_divide'}

    def __init__(self, name, board):
        self.name, self.board = name, board
        self.phone = None if board == 's66' else Phone(name, board)

    def __call__(self, role, pause=0.8):
        if self.phone:
            if role in self.phone.keys:
                self.phone.key(role, HOLD)
            else:
                emu_ok('key', self.name, f'{role}:{HOLD}')
        else:
            emu_ok('mon', self.name, f'sendkey {self.S66.get(role, role)} {HOLD}')
        emu.phone_sleep(self.name, pause)


def settings_path():
    """Home > Menu > Settings > Storage > the row after Erase drives, Finish format: the last."""
    return full_path()


def first_start(name, board, log, press, a, out):
    need(log, rb'fw89_main: ui 0', 0, 'the UI did not start', 240)
    need(log, FOUND, 0, 'no "its last format was interrupted" line for /cache', 5)
    if board != 's66':
        need(log, rb"data: /data /cache /config the phone's FFS", 0, 'the stock FFS did not mount', 5)
    need(log, ASKED, 0, 'the UI did not ask about /cache', 90)
    shot(name, board, 'found', a.update_goldens, out)
    if b'input: END held at start' in log():
        need(log, rb'input: END released', 0, 'the startup END hold did not release', 20)
    at = len(log())
    press('end')
    need(log, LATER, at, 'END (Not now) was not logged', 20)
    print('found: asked about /cache once the UI was up; END leaves it read-only', flush=True)
    if board != 's66' and not boot_screen_gone(name):
        raise Failed('the boot screen or "Battery low" stayed up')
    emu.phone_sleep(name, 3)
    # END's release after the question is no END of its own: no Phone menu (the S66, without a
    # console, would switch off at the next key, the centre).
    if board != 's66' and not emu_ok('serial', name, '--send', r'fw89 ui-state\r', '--expect',
                                     r'ui-state: home keys \d+', '--timeout', 10):
        raise Failed('END at the question did more than answer it')
    at = len(log())
    keys = settings_path()
    for key in keys[:-1]:
        press(key)
    # Not a golden: the row's neighbours show the phone's free space and the clock.
    emu_ok('shot', name, out / f'{board}-cut-format-settings.png')
    press(keys[-1])
    need(log, ASKED, at, 'Settings > Storage > Finish format did not ask', 30)
    if re.search(CHOSE, log()[:at]):
        raise Failed('formatted before the user chose to')
    at = len(log())
    press('soft_right')
    need(log, LATER, at, 'Not now in Settings was not logged', 20)
    at = len(log())
    press('center')
    need(log, ASKED, at, 'Finish format did not ask again after Not now', 30)
    press('soft_left')
    need(log, CHOSE, at, 'Format was not logged', 20)
    need(log, FORMATTED, at, 'the format did not finish read-write', 180)
    need(log, DONE, at, 'no "formatted and ready" screen', 20)
    shot(name, board, 'done', a.update_goldens, out)
    press('soft_right')
    print('found: Settings asked again; Format formatted /cache, read-write', flush=True)


def second_start(name, board, log):
    at = len(log())
    emu_ok('mon', name, 'system_reset')
    need(log, rb'fw89_main: ui 0', at, 'the UI did not start again', 240)
    emu.phone_sleep(name, 10)
    if re.search(FOUND, log()[at:]) or re.search(ASKED, log()[at:]):
        raise Failed('again: /cache still counts as interrupted')
    if board == 's66':
        need(log, rb'sgold: /cache mounted', at, 'again: /cache did not mount', 5)
    else:
        need(log, rb"data: /data /cache /config the phone's FFS, READ-WRITE", at,
             'again: the stock FFS is not read-write', 5)
    print('again: /cache mounts formatted after a restart, nothing asks', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's66'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: cut-format-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true', help='write the shots as the goldens')
    p.add_argument('--shots', default=str(ROOT / 'tmp/cut-format-shots'), help='screenshots')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'cut_format_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        if a.board == 's66':
            run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', 'sgold'])
        else:
            run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board])
    name = a.name or f'cut-format-{a.board}'
    out = Path(a.shots)
    out.mkdir(parents=True, exist_ok=True)
    failures = []
    serial = ROOT / 'build/run' / name / 'serial.log'

    def log():
        return serial.read_bytes() if serial.exists() else b''
    log.name = name

    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        if a.board == 's66':
            sys.path.insert(0, str(ROOT))
            from tools.sgold.full import package
            flash = Path(tmp) / 'flash.bin'
            image = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
            package('s66', Path(base).read_bytes(), image, flash)
            cut_s66(flash)
            args = ['--rw', '--sim', 'none']
        else:
            flash = install(a.board, Path(base).resolve(), Path(tmp))
            cut_newsgold(a.board, flash)
            args = []
        emu_ok('stop', name)
        run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
                   *args])
        try:
            first_start(name, a.board, log, Keys(name, a.board), a, out)
            second_start(name, a.board, log)
        except Failed as e:
            failures.append(str(e))
            emu_ok('shot', name, out / f'{a.board}-cut-format-failed.png')
            print(log()[-1500:].decode(errors='replace'), flush=True)
        finally:
            emu_ok('stop', name)
    crash = CRASH.search(log())
    if crash:
        failures.append(f'{crash.group(0).decode()} on the console')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: cut-format')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
