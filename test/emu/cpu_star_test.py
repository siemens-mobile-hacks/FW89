#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""* held at power-on: 104 MHz for that boot only (doc/hw/keypad.md fact 20).

On a copy of the board's fullflash with FW89 installed, three boots of the same flash:
  1. the cap at 208 MHz, the default;
  2. * held from the emulator's start until after the UI is up: "cpu: * held at power-on,
     104 MHz this boot", then the cap at 104 MHz; the held * is no key press until released;
  3. no key: 208 MHz again. On the SGOLD with a backlight of 5 s: the trial's 30 s are of 208 MHz,
     so they don't pass in the dark (doc/hw/sgold-s66-clocks.md).

  test/emu/cpu_star_test.py --board s66|s65|el71|s75|s68|c81 --name N [--base FULLFLASH] [--no-build]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from sgold_shell import Console, EMU, ROOT, monitor, require, run, wait
sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

SGOLD = ('s66', 's65')
STAR_LOG = 'cpu: * held at power-on, 104 MHz this boot'
KEPT = 'cpu: 208 MHz ran 30 s, kept'
DARK = r'cpu: run=104 idle=\d+ cap=208 by=dark'
HOLD_MS = 40000


def stop(name):
    subprocess.run([*EMU, 'stop', name], cwd=ROOT, check=False)


def cap_line(con, cap, offset=0, timeout=60):
    return wait(con, rf'cpu: run=\d+ idle=[\d.]+ cap={cap} by=cap', offset, timeout)


def keep(name, flash):
    """Stops the instance; the next boot starts from its copy (build/run/NAME/flash.bin)."""
    stop(name)
    shutil.copyfile(ROOT / 'build/run' / name / 'flash.bin', flash)


def boot(name, board, flash, star=False):
    stop(name)
    run(*EMU, 'start', name, '--device', f'siemens-{board}', '--flash', flash, '--rw', '--serial',
        '--sim', 'none')
    if star:
        # Before FW89 is running: the key is down at power-on, as a finger on * would be.
        monitor(name, f'sendkey kp_multiply {HOLD_MS}')
    con = Console(name)
    wait(con, 'fw89_main: ui 0', timeout=120)
    return con


def trial_in_the_dark(con):
    wait(con, DARK)
    emu.phone_sleep(con.name, 40)
    require(KEPT not in con.text(), 'the trial of 208 MHz passed at 104 MHz')
    for lit in range(1, 9):
        mark = len(con.text())
        monitor(con.name, 'sendkey kp_enter 100')
        wait(con, r'cpu: run=208 idle=\d+ cap=208 by=light', mark)
        if wait(con, f'{KEPT}|{DARK}', mark)[0] == KEPT:
            print(f'the trial passed after {lit} times 5 s of light', flush=True)
            return
    require(False, 'the trial of 208 MHz never ended')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=[*SGOLD, 'el71', 's75', 's68', 'c81'], required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--base', type=Path, help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    sgold = a.board in SGOLD
    target = 'sgold' if sgold else a.board
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', target, '-j', '16')
    base = a.base or Path(os.environ[f'FW89_FULLFLASH_{a.board.upper()}'])
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash = Path(directory) / 'guest.bin'
        if sgold:
            image = (ROOT / f'build/{target}/fw89-{target}.img').read_bytes()
            package(a.board, base.read_bytes(), image, flash)
        else:
            run(sys.executable, 'tools/fw89.py', 'flash', '--board', a.board, '--base', base,
                '--out', flash)
        try:
            con = boot(a.name, a.board, flash)
            cap_line(con, 208)
            if sgold:
                wait(con, KEPT, timeout=180)
                wait(con, DARK, timeout=180)
                mark = len(con.text())
                monitor(a.name, 'sendkey kp_enter 100')
                wait(con, r'cpu: run=208 idle=\d+ cap=208 by=light', mark)
                require(con.command('fw89 powerd set backlight 5', 'powerd: set 0'), 'no backlight of 5 s')
                emu.phone_sleep(a.name, 2)
            print('first boot: cap 208 MHz', flush=True)
            keep(a.name, flash)

            con = boot(a.name, a.board, flash, star=True)
            log = con.text()
            require(STAR_LOG in log, f'no "{STAR_LOG}"')
            cap_line(con, 104, log.index(STAR_LOG))
            require(not re.search(r'cap=208 by=cap', log), '208 MHz applied in the * boot')
            print(f'* boot: {STAR_LOG}', flush=True)
            # The held * is not a key press (Home would open the dialler with it) until released.
            require('input: * held at start, ignored until released' in log,
                    'the held * was not held back')
            wait(con, r'input: \* released', len(log), HOLD_MS / 1000 + 10)
            keep(a.name, flash)

            con = boot(a.name, a.board, flash)
            cap_line(con, 208)
            require(STAR_LOG not in con.text(), '* reported without a key held')
            print('third boot: cap 208 MHz again', flush=True)
            if sgold:
                trial_in_the_dark(con)
        finally:
            stop(a.name)
    print(f'PASS {a.board}: * at power-on gives 104 MHz for one boot, the saved 208 MHz stays')


if __name__ == '__main__':
    main()
