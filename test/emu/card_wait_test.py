#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The UI waits for the memory card's volume while the scan for Java programs, at a low priority, holds
it and another thread keeps the CPU (os/nuttx/patches/0043), in the emulator, on the image.

ROUNDS times: the card, with thousands of files, goes in with an app open; while the scan reads it,
"fw89 cpu-hold" keeps the CPU at a copy's priority 80 for HOLD_S, longer than the UI's watchdog
waits; END then shows the idle screen, which asks for the card's free space. It must be up within
SHOWN_S, and no thread may miss its heartbeat.

  test/emu/card_wait_test.py --board el71|s75 [--base FULLFLASH] [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import erase_drives_test as E  # noqa: E402
from power_test import EMU, ROOT, Phone, emu_ok, run  # noqa: E402

SLOT = '/machine/peripheral/SD_SLOT'
ROUNDS = 6
HOLD_S = 24
SHOWN_S = 6
FOLDERS, FILES = 300, 30


def make_card(out):
    with open(out, 'wb') as f:
        f.truncate(64 << 20)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        for i in range(FOLDERS):
            d = Path(tmp) / f'A folder with a long name {i:03}'
            d.mkdir()
            for n in range(FILES):
                (d / f'A file with a long name {n:03}.dat').touch()
        subprocess.run(['mkfs.vfat', '-F', '32', '-s', '1', str(out)], check=True,
                       stdout=subprocess.DEVNULL)
        subprocess.run(['mcopy', '-s', '-i', str(out), *map(str, sorted(Path(tmp).iterdir())), '::'],
                       check=True, env=dict(os.environ, MTOOLS_SKIP_CHECK='1'))


def slot(phone, inserted):
    start = len(phone.log())
    if not emu_ok('mon', phone.name, 'qom-set', SLOT, 'inserted', 'true' if inserted else 'false'):
        raise E.Failed('the card slot did not move')
    E.need(phone, rb'storaged: mounted /card' if inserted else rb'storaged: no card', start,
           f'card {"in" if inserted else "out"}: not noticed', 30)
    return start


def one_round(phone, n):
    label = f'round {n}'
    slot(phone, False)
    start = len(phone.log())
    phone.command('app-open settings', rb'ui: shown settings\S* keys', 20)
    slot(phone, True)
    E.need(phone, rb'jars: /data', start, f'{label}: the scan did not start', 120)
    E.phone_sleep(phone, 0.1 * n)
    emu_ok('serial', phone.name, '--send',
           f'fw89 cpu-hold {HOLD_S * 1000} {HOLD_S * 1000 + 1} 1 80\\r')
    E.phone_sleep(phone, 0.5)
    pressed = len(phone.log())
    phone.key('end', 100)
    shown = phone.wait(rb'ui: shown home\S* keys', pressed, SHOWN_S)
    over = phone.wait(rb'cpu-hold: 1 x|missed its heartbeat', pressed, HOLD_S + 10)
    if over is None or b'missed' in over.group(0):
        raise E.Failed(f'{label}: the UI missed its heartbeat')
    if not shown:
        raise E.Failed(f'{label}: the idle screen was not up within {SHOWN_S} s')
    if re.search(rb'jars: /card', phone.log()[start:pressed]):
        raise E.Failed(f'{label}: the scan was over before the UI asked')
    E.need(phone, rb'jars: /card', start, f'{label}: the scan did not end', 60)
    print(f'wait {phone.board}: {label}: idle screen up', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: card-wait-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'card_wait_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board])
    name = a.name or f'card-wait-{a.board}'
    failure = None
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = E.install(a.board, Path(base).resolve(), Path(tmp))
        card = Path(tmp) / 'card.img'
        make_card(card)
        phone = Phone(name, a.board)
        run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
                   '--sim', 'none', '--sdcard', card])
        try:
            E.booted(phone, 0, 'start')
            phone.command('test-cfg trace=1 hold=0', rb'\n', 10)
            for n in range(ROUNDS):
                one_round(phone, n)
        except E.Failed as e:
            failure = e
        finally:
            emu_ok('stop', name)
    if failure:
        print(f'FAIL {a.board}: {failure}')
    print(f'{"FAIL" if failure else "PASS"} {a.board}: card-wait')
    sys.exit(1 if failure else 0)


if __name__ == '__main__':
    main()
