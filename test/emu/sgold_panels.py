#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Every panel an SGOLD stock can find by its straps (doc/hw/sgold-small-panels.md): FW89 must find
the same one and send it the stock's words.

For each case the phone's stock and FW89's image installed on a copy of it start in the emulator on
the same board file: the phone's, with the display straps set (and, on the Sirius phones, the panel
that answers them). The words FW89 sends before its first pixels, less the first frame's window,
must all be in the stock's list in the same order; the stock's words FW89 leaves out are counted and
printed (white fills, the C72's first window sent twice, the SK65's words to a bridge it doesn't
have), and what the stock sends later, before its first picture, FW89 must send at some point. Only
the words are compared: the emulator has no model of most of these controllers.

The codes 2D and 3C are not covered: their strap answers another pin, which a board file can't say.

Serial lines (check.sh): "panel <case> code <code>: ..." for each, then PASS or FAIL.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
import tempfile

from sgold_shell import ROOT, fullflash, require

sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_panel  # noqa: E402
from tools.sgold.full import package  # noqa: E402

SIRIUS = dict(HW_DET_MOB_TYPE1=1, HW_DET_MOB_TYPE2=0, HW_DET_MOB_TYPE3=0, HW_DET_MOB_TYPE4=0,
              HW_DET_MOB_TYPE5=0, HW_DET_RF_TYPE=0, HW_DET_BAND_SEL=0)
CS, RESET = 'DISPLAY_CS1', 'DISPLAY_RESET'


def sirius(wire, lcd):
    return dict(device='include/siemens-sgl-sirius', straps=SIRIUS, wire=wire, lcd=f'type = "{lcd}"')


# case: (phone, straps or board, code, words of the first frame's window, stock words left out)
CASES = {
    's66-high': ('s66', {CS: 1}, '2C', 8, 0), 's66-low': ('s66', {CS: 0}, '26', 9, 0),
    's65-low': ('s65', {CS: 0}, '26', 9, 0), 'cx65-low': ('cx65', {CS: 0}, '26', 9, 0),
    'cx70-low': ('cx70', {CS: 0}, '26', 9, 0),
    'sk65-high': ('sk65', {'DISPLAY_CS': 1}, '2C', 8, 5),
    'sk65-low': ('sk65', {'DISPLAY_CS': 0}, '26', 9, 5),
    'c65-high': ('c65', {CS: 1, RESET: 1}, '28', 5, 0),
    'c65-cs-low': ('c65', {CS: 0, RESET: 1}, '29', 6, 0),
    'c65-reset-low': ('c65', {CS: 1, RESET: 0}, '2F', 7, 0),
    'c6v-high': ('c6v', {CS: 1, RESET: 1}, '28', 5, 0),
    'c6v-cs-low': ('c6v', {CS: 0, RESET: 1}, '29', 6, 0),
    'c72-high': ('c72', {RESET: 1}, '28', 5, 5), 'c72-low': ('c72', {RESET: 0}, '36', 7, 1),
    'cf75-high': ('cf75', {CS: 1, 'DISP_CS2': 0}, '39', 6, 0),
    'cf75-low': ('cf75', {CS: 0, 'DISP_CS2': 0}, '37', 7, 0),
    'sl65': ('sl65', {}, '2A', 7, 0),
    'c75-high': ('c75', {CS: 1}, '3D', 10, 1), 'me75-high': ('me75', {CS: 1}, '3D', 10, 1),
    'cx75-c0': ('cx75', sirius('FPDAT6', 'ssd1286'), '31', 13, 1),
    'cx75-e0': ('cx75', sirius('FPDAT5', 'lr38826'), '30', 24, 0),
    'cx75-c1': ('cx75', sirius('FPDAT0', 'pcf8882'), '32', 10, 1),
}
WORKERS = 4
SECONDS = 2.5


def left_out(stock, ours):
    """How many of the stock's words lie between ours, which are all in it in order, and where the
    last of them is; None if they are not."""
    at, skipped = 0, 0
    for word in ours:
        start = at
        while at < len(stock) and stock[at] != word:
            at += 1
        if at == len(stock):
            return None
        skipped += at - start
        at += 1
    return skipped, at


def commands(words, window):
    """The words that are no picture: what follows a window is pixels up to the next window."""
    out, picture = [], False
    for word in words:
        picture = picture and word != window[0]
        if not picture:
            out.append(word)
            picture = word == window[-1]
    return out


def panel_words(found, bridge):
    return stock_panel.bridge_bytes(found) if bridge else [
        w for w in stock_panel.words(found) if w[0] != 'pixels']


def before_pixels(found, bridge):
    """The groups up to the first run of pixels (strips of the first black frame)."""
    for i, (_, (_, _, _, rs, to_bridge), values, count) in enumerate(found):
        if bridge and rs and to_bridge == 0 and count > 2:
            return found[:i]
        if not bridge and to_bridge and count >= stock_panel.RUN:
            return found[:i]
    return found


def exercise(prefix, name, stock, image, work):
    phone, board, code, window, allowed = CASES[name]
    options = board if 'device' in board else dict(device='siemens-' + phone, straps=board)
    options = {**options, 'seconds': SECONDS, 'direct': phone == 'sk65'}
    ours = work / f'{name}.bin'
    package(phone, stock.read_bytes(), image, ours)
    bridge = 'wire' in board
    try:
        traced = stock_panel.run(stock, name=f'{prefix}-{name}-st', **options)
        theirs = panel_words(traced, bridge)
        require(theirs, f'{name}: no panel words captured from stock')
        start = panel_words(before_pixels(traced, bridge), bridge)
        log = work / f'{name}.log'
        got = stock_panel.run(ours, name=f'{prefix}-{name}-fw', serial=log, **options)
        mine = panel_words(before_pixels(got, bridge), bridge)
        first, mine = mine[-window:], mine[:-window]
        rest = set(panel_words(got, bridge))
    finally:
        ours.unlink()
    require(f'code {code}' in log.read_text(errors='replace') or phone == 'sl65',
            f'{name}: not code {code}: {log.read_text(errors="replace")[-600:]}')
    require(len(mine) > 9, f'{name}: only {len(mine)} words')
    found = left_out(theirs, mine)
    require(found, f'{name}: FW89 sends words the stock does not')
    skipped, at = found
    # What the stock still sends before its first picture (display on) FW89 may send after its own.
    missing = [w for w in commands(theirs[at:len(start)], first) if w not in rest]
    require(not missing, f'{name}: FW89 never sends the stock\'s {missing[:8]}')
    require(skipped <= allowed, f'{name}: {skipped} of the stock\'s words left out')
    return f'panel {name} code {code}: {len(mine)} words as the stock, {skipped} left out'


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--only', help='comma-separated cases')
    args = parser.parse_args()
    image = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
    dumps = {phone: fullflash(phone) for phone in sorted({c[0] for c in CASES.values()})}
    cases = [n for n in (args.only.split(',') if args.only else CASES) if dumps[CASES[n][0]]]
    if not cases:
        sys.exit(77)
    failures = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp, ThreadPoolExecutor(WORKERS) as pool:
        def one(name):
            try:
                return exercise(args.name, name, dumps[CASES[name][0]], image, Path(tmp))
            except (OSError, ValueError, subprocess.CalledProcessError) as exc:
                failures.append(name)
                return f'panel {name} FAILED {exc}'
        for line in pool.map(one, cases):
            print(line, flush=True)
    require(not failures, f'{len(failures)} of {len(cases)} panels: {" ".join(failures)}')
    print(f'PASS {len(cases)} panels driven as by their stocks')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
