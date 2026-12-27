#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The panel's reduced mode on an SGOLD phone while the light is off (doc/hw/sgold-small-panels.md):
the stock's words (tools/re/stock_panel_rest.py WORDS) once the light has been off for the phone's
time on the idle screen, none in the menu, and the stock's words back at the key that lights the
screen, after the light's switch. And the registers the stock sends again and again ("The periodic
register list"; REFRESH there): its list at its period, in both modes. The debug image on a disposable copy of the phone's stock
(FW89_FULLFLASH_<PHONE>), the DIF and the PMIC traced.

Serial lines (check.sh): "panel <case> ..." for each, then PASS or FAIL.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from sgold_shell import Console, EMU, FAULT, ROOT, fullflash, monitor, require, run, wait

sys.path[:0] = [str(ROOT), str(ROOT / 'tools/emu'), str(ROOT / 'tools/re'), str(ROOT / 'tools/boardgen')]
import emu  # noqa: E402
from r65_stock import R65_PANEL_REFRESH_TICKS, R65_PANEL_REST_TICKS  # noqa: E402
import stock_panel  # noqa: E402
import stock_panel_rest as stock  # noqa: E402
from sgold_panels import sirius  # noqa: E402
from tools.sgold.full import package  # noqa: E402

# case: (phone, straps or tools/re/stock_panel.py write_board()'s arguments, the panel's code)
CASES = {'s66': ('s66', {}, 0x2C), 'sl65': ('sl65', {}, 0x2A), 'c72': ('c72', {'DISPLAY_RESET': 0}, 0x36),
         'c65': ('c65', {}, 0x28), 'c75': ('c75', {}, 0x3D), 'cf75': ('cf75', {}, 0x39),
         'cx75': ('cx75', sirius('FPDAT6', 'ssd1286'), 0x31)}
# The word of a list that is the phone's contrast.
CONTRAST = {0x36: 1, 0x28: 10, 0x39: stock.WORDS[0x39][1].index(0x2A) + 1}
LATE = 1.5  # powerd's loop
LOOP = .7  # its longest sleep with a battery, and what it does in between


class Phone:
    def __init__(self, name, case, flash, work):
        self.name, self.phone, straps, self.code = name, *CASES[case]
        self.reduces = self.code in stock.WORDS
        board = work / f'{case}.toml'
        options = straps if 'device' in straps else {'device': f'siemens-{self.phone}', 'straps': straps}
        stock_panel.write_board(board, **options)
        self.con = Console(name)
        run(*EMU, 'start', name, '--device', str(board), '--flash', flash, '--rw', '--serial', '--sim',
            'none', '--battery', '4000', '--trace-io', 'DIF,PMIC', '--trace-time')

    def key(self, key, pattern):
        start = len(self.con.text())
        monitor(self.name, f'sendkey {key} 100')
        wait(self.con, pattern, start, 60)

    def command(self, line, answer):
        start = len(self.con.text())
        run(*EMU, 'serial', self.name, '--send', f'fw89 {line}\\r')
        wait(self.con, answer, start, 30)

    def dark(self, after):
        wait(self.con, r'powerd: screen off level=0', after, 120)

    def events(self):
        """(the DIF's words, the light's switch): [(time, value)] each."""
        words, light = [], []
        with open(self.con.log.parent / 'trace.log', 'rb') as f:
            for line in f:
                if m := stock.WORD.match(line):
                    word = int(m[2], 16)
                    # behind the S1D13732 a byte is inside a command to the bridge
                    words.append((float(m[1]), word >> 4 & 0xFF if self.code == 0x31 else word))
                elif (m := stock.LIGHT.match(line)) and m[2] == b'07':
                    light.append((float(m[1]), int(m[3], 16)))
        return words, light


def sent(words, wanted, setting=None):
    """The times of the first word of each place where the wanted ones were sent in a row."""
    out = []
    for i in range(len(words) - len(wanted) + 1):
        if words[i][1] == wanted[0] and all(k == setting or words[i + k][1] == w
                                            for k, w in enumerate(wanted)):
            out.append(words[i][0])
    return out


def exercise(name, case, base, image, work):
    flash = work / f'{case}.bin'
    code = CASES[case][2]
    package(CASES[case][0], base.read_bytes(), image, flash)
    wait_s = R65_PANEL_REST_TICKS[CASES[case][0]] * 0.004615
    period_s = R65_PANEL_REFRESH_TICKS[CASES[case][0]] * 0.004615
    try:
        phone = Phone(name, case, flash, work)
        con = phone.con
        wait(con, r'powerd: screen on level=\d', timeout=240)
        emu.phone_sleep(name, 3)
        start = len(con.text())
        phone.command('test-cfg trace=1 noanim=1', 'test-cfg: OK')
        phone.command('powerd set backlight 5', r'powerd: set 0')
        phone.key('kp_enter', r'ui: shown \S+ keys \d+')
        phone.dark(start)
        emu.phone_sleep(name, wait_s + 2 * LATE)
        require('powerd: panel reduced' not in con.text(), 'reduced in the menu')
        phone.key('f4', r'powerd: screen on')
        phone.key('f4', r'ui: shown home keys \d+')
        start = len(con.text())
        phone.dark(start)
        if not phone.reduces:
            emu.phone_sleep(name, wait_s + 2 * LATE)
            require('powerd: panel reduced' not in con.text(), 'a panel without the mode reduced')
            result = 'stays as it is'
        else:
            wait(con, r'powerd: panel reduced 0', start, 180)
            emu.phone_sleep(name, 1 + 2 * period_s)
            phone.key('f4', r'powerd: panel full 0')
            emu.phone_sleep(name, 1)
        require(not re.search(FAULT, con.text()), 'fault')
        run(*EMU, 'stop', name)  # the whole trace is written
        if phone.reduces:
            result = compare(phone, code, wait_s)
        result += ', ' + refreshes(phone, code, period_s)
    finally:
        subprocess.run([*EMU, 'stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
        flash.unlink(missing_ok=True)
    return f'panel {case} {result}'


def compare(phone, code, wait_s):
    words, light = phone.events()
    reduced, full = stock.WORDS[code]
    down, up = sent(words, reduced), sent(words, full, CONTRAST.get(code))
    # The 36's word for the mode is its periodic list there too.
    require(len(down) == 1 or down and stock.REFRESH[code][1] == reduced, f'reduced {len(down)} times: {down}')
    up = [t for t in up if t > down[0]]
    require(up, 'not full again')
    off = max(t for t, v in light if not v & stock.VBOOST_EN and t < down[0])
    on = min(t for t, v in light if v & stock.VBOOST_EN and t > down[0])
    require(wait_s - .01 <= down[0] - off <= wait_s + LATE,
            f'reduced {down[0] - off:.2f} s after the light, the stock {wait_s:.2f}')
    require(0 < up[0] - on < .1, f'full {(up[0] - on) * 1000:.1f} ms after the light')
    return f'reduced {down[0] - off:.2f} s after the light went off, full {(up[0] - on) * 1000:.1f} ms after it'


def refreshes(phone, code, period_s):
    """The stock's list at its period: in the reduced mode the list of that mode, or none."""
    words, _ = phone.events()
    lists = stock.REFRESH.get(code)
    if not lists:
        return 'no periodic list'
    # A panel's start can have the same words: powerd's first list is a period later.
    normal = [t for t in sent(words, lists[0], CONTRAST.get(code)) if t > period_s]
    down = sent(words, stock.WORDS[code][0])[0] if phone.reduces else float('inf')
    before = [t for t in normal if t < down]
    require(len(before) >= 3, f'the list only {len(before)} times')
    gaps = [b - a for a, b in zip(before, before[1:])]
    require(min(gaps) >= period_s - .05 and max(gaps) <= period_s + LOOP,
            f'the list every {min(gaps):.2f} to {max(gaps):.2f} s, the stock {period_s:.2f}')
    if phone.reduces:
        dark = [t for t in normal if down < t < down + 2 * period_s]
        require(not dark, 'the normal list in the reduced mode')
        if len(lists[1]) > 1:
            require(sent(words, lists[1], CONTRAST.get(code)), 'no list in the reduced mode')
    return f'its list {len(before)} times, every {min(gaps):.2f} to {max(gaps):.2f} s ({period_s:.2f})'


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--only', help='comma-separated cases')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
    dumps = {c: fullflash(CASES[c][0]) for c in (args.only.split(',') if args.only else CASES)}
    cases = [c for c, dump in dumps.items() if dump]
    if not cases:
        sys.exit(77)
    failures = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp, ThreadPoolExecutor() as pool:
        def one(case):
            try:
                return exercise(f'{args.name}-{case}', case, dumps[case], image, Path(tmp))
            except (OSError, ValueError, subprocess.CalledProcessError) as exc:
                failures.append(case)
                return f'panel {case} FAILED {exc}'
        for line in pool.map(one, cases):
            print(line, flush=True)
    require(not failures, f'{len(failures)} of {len(cases)}: {" ".join(failures)}')
    print(f'PASS {len(cases)} panels as by their stocks, in the dark and in the light')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
