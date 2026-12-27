#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD phone's restart in the emulator (doc/hw/sgold-s66-power.md "Restart"): FW89's counterpart
of tools/re/stock_restart.py, whose steps it is checked against. The debug image on a disposable copy
of the phone's stock (FW89_FULLFLASH_<PHONE>):

  1. Restart in the Phone menu. Before the reset: PM_WADOG low for at least 600 ms after its last edge,
     the stock's flash bus, clock and SCU writes in its order, no switch-off asked of the PMIC, the
     SIM's supply off; the console says so. The radio is off first: the phone signs off from the
     emulator's cell and the timing unit stops. Then FW89 starts again and its log says that the
     restart worked.
  2. `fw89 restart` while the phone registers, the same without powerd: nobody has switched the radio
     off, and the timing unit must have every window closed for a frame at least.

A SIM that doesn't shut down ends in a switch-off instead: test/host/platform/test_sgold_power.c. The
emulator doesn't model the PMIC's own watchdog window
(doc/emu-gaps/2026-12-11-restart-hides-pmic-window.md).
"""
import argparse
import os
from pathlib import Path
import re
import sys
import tempfile

from sgold_shell import Console, EMU, FAULT, ROOT, monitor, require, run, wait
from sgold_charge import PHONES

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path[:0] = [str(ROOT / 'tools/emu'), str(ROOT / 'tools/re')]
import emu  # noqa: E402
import stock_restart  # noqa: E402

START = r'fw89_main: start board'
CGU_CON1 = 0xF45000A8
SIM_RAIL = 0x06, 0x10  # the PMIC's register and bit
TGER, TPU_PARAM, CLOSED, TINI = 0xF6400044, 0xF640005C, 1 << 31, 1
FRAME = 60 / 13000
REGISTERED, TRANSMITTING = r'telephony: registered \d', r'telephony: dm est chan'
UPLINK = 1 << 1  # L1_G_TX


def writes_of(con):
    """The trace's writes; of the timing unit's only the two registers."""
    kept = []
    with (con.log.parent / 'trace.log').open(errors='replace') as f:
        for line in f:
            if '[TPU]' not in line or 'F6400044' in line or 'F640005C' in line:
                kept.append(line)
    return stock_restart.writes_of(''.join(kept))


def closed(writes, how):
    """Checks that nothing can go out up to the reset; what the radio did last, as text."""
    end, tger, param = writes[-1][0], [w for w in writes if w[2] == TGER], [w for w in writes if w[2] == TPU_PARAM]
    require(tger and param, f'{how}: the radio was never on')
    if param[-1][3] & TINI:
        require(tger[-1][3] == CLOSED, f'{how}: window {tger[-1][3]:08X} open at the reset')
        off = tger[-1][0]
    else:
        off = param[-1][0]
    require(end - off > FRAME, f'{how}: the radio closed {1000 * (end - off):.1f} ms before the reset')
    last = [w[0] for w in tger if w[3] & UPLINK]
    return f'closed {end - off:.3f} s before it, the last uplink window {end - last[-1]:.3f} s' if last else 'no uplink window'


def started(con, start):
    wait(con, START, start, timeout=120)
    wait(con, r'fw89_main: ui 0', start, timeout=120)
    if not start:  # END switched the phone on
        wait(con, r'input: END released', timeout=120)
    emu.phone_sleep(con.name, 5)


def press(con, key):
    before = len(con.text())
    monitor(con.name, f'sendkey {key} 100')
    wait(con, r'sgold: \w+ release', before)
    emu.phone_sleep(con.name, .3)


def restarted(con, start, skip, how):
    """Checks the reset, which follows `skip` earlier ones. Returns whether the log before it was
    whole: on a busy host the emulator's serial line can stand still for longer than FW89 waits for
    it (DRAIN_STUCK_MS). The trace shows the reset all the same."""
    # inactive: the restart cut a command short, and the driver has taken the supply away already.
    m = wait(con, r'power: restart: SIM (supply off|inactive)|' + START, start, timeout=60)
    if m.group(1):
        wait(con, r"power: restart: SCU reset as the stock's \([^)\n]*\)", start, timeout=10)
    else:
        print(f'{how}: the console stood still before the reset, its last lines are lost', flush=True)
    wait(con, START, start, timeout=60)
    writes, resets = writes_of(con), []
    while found := stock_restart.until_reset(writes):
        resets.append(found)
        writes = writes[len(found):]
    require(len(resets) == skip + 1, f'{how}: {len(resets)} resets')
    problems = stock_restart.problems_of(resets[-1])
    require(not problems, f'{how}: {problems}')
    level = [w[3] for w in resets[-1] if w[2] == CGU_CON1][-3:]
    wadog = [w[0] for w in resets[-1] if w[2] == stock_restart.PM_WADOG][-1]
    rail = [w[3] & SIM_RAIL[1] for w in resets[-1] if w[1] == 'PMIC' and w[2] == SIM_RAIL[0]]
    require(rail[-1:] == [0], f'{how}: the SIM keeps its supply')
    print(f'{how}: the stock\'s steps, PM_WADOG low {resets[-1][-1][0] - wadog:.3f} s, '
          f'CGU_CON1 {" ".join(f"{v:08X}" for v in level)}', flush=True)
    print(f'{how}: the radio {closed(resets[-1], how)}', flush=True)
    started(con, start)
    press(con, 'down')
    return bool(m.group(1))


def exercise(name, flash, phone):
    con = Console(name)
    run(*EMU, 'start', name, '--device', 'siemens-' + phone, '--flash', flash, '--rw', '--serial',
        '--battery', '4000', '--trace-io', 'PMIC,GPIO,EBU,CGU,SCU,TPU', '--trace-time')
    try:
        started(con, 0)
        require('powerd: restart ' not in con.text(), 'a restart in the log of a first start')
        wait(con, REGISTERED, timeout=90)

        press(con, 'f4')
        run(*EMU, 'shot', name, con.log.parent / 'end-menu.png')
        press(con, 'down')
        start = len(con.text())
        press(con, 'kp_enter')
        wait(con, r'powerd: restart request', start, timeout=20)
        off = wait(con, r'powerd: radio off (-?\d+) in \d+ ms', start, timeout=20)
        require(off[1] == '0', off[0])
        whole = restarted(con, start, 0, 'Phone menu')
        # FW89 only reads the SK65's flash and the CF75's Spansion chip: no mark there.
        marked = 'powerd: restart mark failed -30' not in con.text()
        require(marked or 'sgold: flash not writable by FW89 here' in con.text(),
                'the restart mark was not written')
        wait(con, 'powerd: ' + 'restart worked, ' * marked + 'reset status 1000000[0-9a-f]', start,
             timeout=20)
        # The phones of the other flash map have no crash log to record it in.
        wait(con, 'logs: EXIT: no crash log on this flash'
             if 'sgold: crash log at' not in con.text()[:start] else
             r'logs: EXIT \d+ crashes copied, turn-off \S+ not recorded after a restart', start, timeout=30)

        wait(con, TRANSMITTING, start, timeout=90)
        start = len(con.text())
        run(*EMU, 'serial', name, '--send', r'fw89 restart\r')
        whole |= restarted(con, start, 1, 'console')
        require(whole, 'the last lines before both restarts are lost')
        require(not re.search(FAULT, con.text()), 'fault')
        print(f'PASS {phone.upper()} restart: Phone menu, console, started again', flush=True)
    finally:
        run(*EMU, 'stop', name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--phone', choices=PHONES, default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    if not os.environ.get('FW89_FULLFLASH_' + args.phone.upper()):
        print(f'skipped: FW89_FULLFLASH_{args.phone.upper()} not set')
        sys.exit(77)
    base = Path(os.environ['FW89_FULLFLASH_' + args.phone.upper()]).read_bytes()
    image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package(args.phone, base, image, flash)
        exercise(args.name, flash, args.phone)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc}')
