#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The system log without /data (D113's amendment), in the emulator, on the debug image.

The fullflash's FFS_0 gets one block of another label, so /data's layout is unknown and nothing
mounts there and the UI says so until OK; a memory card is inserted (an empty folder).
1. "data: not stock: another label at ..." names the block; "fw89 logs flush" writes to
   /card/fw89var/logs/dmesg.log, and the log says so ("logs: /data is not mounted: ...").
2. "fw89 dmesg" prints the RAM ring: the boot's stamped lines, the banner among them.
3. With one live record of a whole FFS_0 damaged instead, /data mounts read-only: the driver names
   its reason, the UI says so until OK, and the log goes to the card too.
4. Without a card the flush finds nowhere to write (-ENODEV) and "fw89 dmesg" still prints.
The instances are always stopped.

  test/emu/logs_card_test.py --board s75|el71|s68|c81 [--base FULLFLASH] [--no-build]
"""
import argparse
import os
import re
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import erase_drives_test as E  # noqa: E402
from power_test import EMU, ROOT, Phone, emu_ok, run  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

STAMP = rb'\d{4}-\d\d-\d\d \d\d:\d\d:\d\d up=\d+\.\d{3} '


def break_label(board, flash):
    """One FFS_0 block of the stock's /data gets the label FFS_9: an unknown layout."""
    import tomllib
    b = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())
    v = next(v for v in b['stock_ffs'] if v['name'] == 'FFS_0')
    block = b['flash']['block'] if 'flash' in b and 'block' in b['flash'] else 0x20000
    header = 0 if board == 's75' else block - 32
    off = v['start'] - 0xA0000000 + 5 * block + header
    data = bytearray(flash.read_bytes())
    if data[off:off + 5] != b'FFS_0':
        sys.exit(f'logs_card_test: no FFS_0 header at 0x{off:x}')
    data[off + 4] = ord('9')
    flash.write_bytes(data)


def damage_record(board, flash):
    """One live record's state is cleared: sieffs reads the volume and writes nothing to it."""
    import tomllib
    b = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())
    v = next(v for v in b['stock_ffs'] if v['name'] == 'FFS_0')
    block = b['flash']['block'] if 'flash' in b and 'block' in b['flash'] else 0x20000
    start = v['start'] - 0xA0000000 + block
    data = bytearray(flash.read_bytes())
    for off in range(start + block - 32, start, -4):
        if data[off:off + 4] == b'\xc0\xff\xff\xff':
            data[off:off + 4] = bytes(4)
            flash.write_bytes(data)
            return
    sys.exit('logs_card_test: no live record in the second block of FFS_0')


def session(board, flash, name, card, failures, state='not mounted'):
    phone = Phone(name, board, None)
    run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
               '--sim', 'none'] + (['--sdcard', card] if card else []))
    readonly = state == 'read-only'
    what = 'read-only' if readonly else 'card' if card else 'no card'
    text = 'drive_readonly' if readonly else 'drive_unopened'
    try:
        E.need(phone, rb'ui: storage settings\.' + text.encode() + rb' /data', 0,
               f'{what}: the UI did not say settings.{text}', 180)
        E.press(phone, 'center')
        E.booted(phone, 0, what)
        log = phone.log()
        line = (rb'sieffs: FFS_0 READ ONLY: 0 read errors, journal clear' if readonly else
                rb'data: not stock: another label at 0x[0-9a-f]+ \(FFS_0\): "FFS_9"')
        if not re.search(line, log):
            failures.append(f'{what}: no "{line.decode()}" line')
        flush = phone.command('logs flush', rb'logs: flush -?\d+', 30) or ''
        want = 'logs: flush 0' if card else 'logs: flush -19'
        if want not in flush:
            failures.append(f'{what}: "{flush.strip()}", not "{want}"')
        if card:
            emu.phone_sleep(name, 1)
            if not re.search(rb'logs: /data is ' + state.encode() +
                             rb': dmesg\.log goes to /card/fw89var/logs',
                             phone.log()):
                failures.append(f'{what}: no "logs: /data is {state}" line')
            dmesg = Path(card) / 'fw89var/logs/dmesg.log'
            text = dmesg.read_bytes() if dmesg.exists() else b''
            if not re.search(STAMP + rb'FW89 ', text):
                failures.append(f'card: {dmesg} has no stamped banner ({len(text)} bytes)')
            else:
                print(f'card: dmesg.log on the card, {len(text.splitlines())} lines', flush=True)
        start = len(phone.log())
        emu_ok('serial', name, '--send', 'fw89 dmesg\\r')
        emu.phone_sleep(name, 4)
        out = phone.log()[start:]
        lines = re.findall(STAMP + rb'[^\r\n]*', out)
        if not any(re.search(STAMP + rb'FW89 ', l) for l in lines):
            failures.append(f'{what}: fw89 dmesg printed no stamped banner ({len(lines)} lines)')
        else:
            print(f'{what}: fw89 dmesg printed {len(lines)} stamped lines', flush=True)
    except E.Failed as e:
        failures.append(f'{what}: {e}')
    finally:
        emu_ok('stop', name)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: logs-card-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing debug image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'logs_card_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    name = a.name or f'logs-card-{a.board}'
    failures = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = E.install(a.board, Path(base).resolve(), Path(tmp))
        break_label(a.board, flash)
        card = Path(tmp) / 'card'
        card.mkdir()
        session(a.board, flash, name, str(card), failures)
        session(a.board, flash, name, None, failures)
        flash = E.install(a.board, Path(base).resolve(), Path(tmp))
        damage_record(a.board, flash)
        card = Path(tmp) / 'card2'
        card.mkdir()
        session(a.board, flash, name, str(card), failures, 'read-only')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: logs-card')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
