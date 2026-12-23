#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""* held at power-on: 104 MHz for that boot only (doc/hw/keypad.md fact 20).

On a copy of the board's fullflash with FW89 installed, three boots of the same flash:
  1. the cap at 208 MHz: chosen in Settings → Processor on SGOLD phones, the default on SGOLD2;
  2. * held from the emulator's start until after the UI is up: "cpu: * held at power-on,
     104 MHz this boot", then the cap at 104 MHz; the held * is no key press until released;
  3. no key: the saved 208 MHz again.

  test/emu/cpu_star_test.py --board s66|s65|el71|s75|s68 --name N [--base FULLFLASH] [--no-build]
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


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=[*SGOLD, 'el71', 's75', 's68'], required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--base', type=Path, help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    sgold = a.board in SGOLD
    target = 'sgold-132x176' if sgold else a.board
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
            if sgold:
                # Home → launcher → Settings (below Terminal) → Processor (row 7) → 208 MHz.
                wait(con, 'input: END released')
                cap_line(con, 104)
                emu.phone_sleep(a.name, 3)  # the boot picture gone (the S65 ends END's hold before "ui 0")
                before = len(con.text())
                keys = ['kp_enter', 'down', 'down', 'kp_enter'] + ['down'] * 6
                keys += ['kp_enter', 'up', 'kp_enter', 'f4']
                for key in keys:
                    mark = len(con.text())
                    monitor(a.name, f'sendkey {key} 100')
                    wait(con, r'sgold: \w+ release', mark)
                    time.sleep(.5)
                cap_line(con, 208, before)
                emu.phone_sleep(a.name, 2)  # the settings file written
            else:
                cap_line(con, 208)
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
        finally:
            stop(a.name)
    print(f'PASS {a.board}: * at power-on gives 104 MHz for one boot, the saved 208 MHz stays')


if __name__ == '__main__':
    main()
