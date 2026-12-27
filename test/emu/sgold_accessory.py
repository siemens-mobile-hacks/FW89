#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What an SGOLD phone does with the connector's lines (doc/hw/sgold-accessory.md): FW89's counterpart
of tools/re/stock_accessory.py --run, whose facts it is checked against. The debug image on a
disposable copy of the phone's stock (FW89_FULLFLASH_<PHONE>):

  1. With the data cable in from the start the console works and AC_TX is never taken from it.
  2. A stereo and a mono headset, each put in and out: AC_TX high for the settling time, low for
     10 ms, high again; the pins and the line watched for the unplug end as the stock's. The button's
     line is read, not waited for, so its edge isn't compared.
  3. After each the console answers again, and the cable is known for one.
  4. The stock's ring pattern leaves the motor off with the cable in and runs it without. Not with a
     headset: it has the console's pins.
"""
import argparse
import os
from pathlib import Path
import re
import sys
import tempfile

from sgold_shell import Console, EMU, FAULT, ROOT, monitor, require, run, wait
from sgold_charge import PHONES, trace

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path[:0] = [str(ROOT / 'tools/emu'), str(ROOT / 'tools/re')]
import emu  # noqa: E402
import stock_accessory as sa  # noqa: E402

GPIO = 0xF4300020
RING = 512 + 31  # POWERD_VIBRATE_PATTERN + POWERD_PATTERN_TEST


def plug(con, accessory, seconds=2):
    """The connector's writes from the plug on, after what its pins were last set to before."""
    text = trace(con.log.parent)
    before, pins = len(text), {}
    for w in sa.writes_of(text):
        if sa.RTS <= (w[1] - GPIO) // 4 <= sa.DCD:
            pins[w[1]] = w[2]
    monitor(con.name, f'qom-set /machine/peripheral/IO_CONNECTOR accessory {accessory}')
    emu.phone_sleep(con.name, seconds)
    writes = sa.writes_of(trace(con.log.parent)[before:])
    first = next((i for i, w in enumerate(writes) if w[1] == GPIO + 4 * sa.TX), len(writes))
    at = writes[first][0] if first < len(writes) else 0.0
    return [(at, a, v) for a, v in pins.items()] + [
        w for w in writes[first:] if w[1] in sa.EDGE_OF or sa.RX <= (w[1] - GPIO) // 4 <= sa.DCD]


def lines(con, kind):
    start = len(con.text())
    run(*EMU, 'serial', con.name, '--send', r'fw89 audio lines\r')
    m = wait(con, r'audio: lines [^\n]*kind=(\d)', start, timeout=20)
    require(int(m.group(1)) == kind, f'lines: {m.group(0)}')
    return m.group(0)


def motor(con, what, runs):
    """The phone's ring pattern for a second: nothing with an accessory the stock locks it for
    (doc/hw/vibra.md, "Accessory lock")."""
    before, start = len(trace(con.log.parent)), len(con.text())
    run(*EMU, 'serial', con.name, '--send', rf'fw89 powerd vibrate {RING} 1000\r')
    wait(con, r'powerd: vibrate 0', start, timeout=20)
    emu.phone_sleep(con.name, 2)
    on = [v for v in re.findall(r'\[PMIC\] WRITE\[1\] 47: (\w\w)', trace(con.log.parent)[before:]) if v != '00']
    require(bool(on) == runs, f'{what}: the motor {"ran" if on else "did not run"}')
    print(f'motor: {"runs" if on else "stays off"} with {what}', flush=True)


def exercise(name, flash, phone, device):
    con = Console(name)
    run(*EMU, 'start', name, '--device', device, '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--battery', '4000', '--trace-io', 'GPIO,CAPCOM0,CAPCOM1,PMIC', '--trace-time')
    try:
        wait(con, r'fw89_main: ui 0', timeout=120)
        emu.phone_sleep(name, 5)
        print('cable: ' + lines(con, 2), flush=True)
        low = [w for w in sa.writes_of(trace(con.log.parent))
               if w[1] == GPIO + 4 * sa.TX and w[2] & 0x700 in (0x500, 0x700)]
        require(not low, f'AC_TX taken with the data cable in: {low}')
        motor(con, 'the data cable', False)
        plug(con, 'none')
        motor(con, 'nothing', True)
        for kind, want in (('stereo', sa.STEREO), ('mono', sa.MONO)):
            got = sa.sequence_of(plug(con, f'headset-{kind}'))
            gone = {k: v for k, v in want['edges'].items() if v == 1}
            got['edges'] = {k: v for k, v in got['edges'].items() if v}
            require(got['edges'] == gone, f'{kind}: waits for {got["edges"]}, not {gone}')
            problems = sa.sequence_problems(kind, {**got, 'edges': want['edges']})
            require(not problems, '; '.join(problems))
            print(f'{kind}: the stock\'s pins, AC_TX low {got["low_s"]} s, '
                  f'{got["settle_s"]} s after the plug', flush=True)
            plug(con, 'none')
            print('none: ' + lines(con, 0), flush=True)
        low = [w for w in plug(con, 'data-cable') if w[1] == GPIO + 4 * sa.TX and w[2] & 0x700 == 0x500]
        require(not low, 'AC_TX low for a data cable')
        print('cable: ' + lines(con, 2), flush=True)
        require(not re.search(FAULT, con.text()), 'fault')
        print(f'PASS {phone.upper()} connector', flush=True)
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
        exercise(args.name, flash, args.phone, sa.device_of(args.phone, tmp))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc}')
