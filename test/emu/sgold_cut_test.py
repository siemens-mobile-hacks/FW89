#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The S66's stock volumes after a cut of power, on a disposable copy of the user's S66 fullflash
with the application image installed.

  damage:  what a cut leaves, written into the copy: an empty block of /config erased, without its
           header, a record of /cache and one of /data whose write stopped. The start repairs all three
           (sieffs's SGOLD recovery, in its writable mount) and writes nothing outside them; the
           next start finds nothing to repair.
  refused: a block of /config that holds files is erased: more than a cut explains. The storage is
           damaged, the setup screen offers the erase, and only EXIT changes.
  cuts:    the machine stops during OBEX uploads that replace a file on /Cache. Every start
           after it mounts all volumes writable; another file there stays whole, and the replaced
           one is the old one, the new one, the new one's beginning or gone (lib/obex truncates it
           before it writes).

  test/emu/sgold_cut_test.py --board s66 --name N [--no-build] [--cuts N]
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading
import time

from obex_test import names, sieobex
from sgold_format import PROMPT, boot, switched_off
from sgold_full import Console, EMU, FAULT, ROOT, but_exit, package, require, run, wait
from sgold_storage import RANGES
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

BLOCK = 0x20000
CUT_FIRST, CUT_STEP = .15, .04  # seconds into the client's upload
# The volumes' blocks on the S66 (tools/boardgen/boardgen.py SGOLD_MAPS 'a').
CACHE, CONFIG, DATA = RANGES[0], RANGES[1], RANGES[2]
MOUNTED = re.compile(r'sieffs: \d+ blocks of 128 KiB, \d+ records, (\d+) repaired(.*)$', re.M)
CHECKED = re.compile(r'sieffs: (FFS\w*) object check, (\d+) (\w+)', re.M)


def entries(data, block):
    """The entries of a block's record table: (offset, state, id, size, data)."""
    at = block + BLOCK - 16
    while at > block:
        words = [int.from_bytes(data[at + i:at + i + 4], 'little') for i in (0, 4, 8, 12)]
        yield (at, *words)
        if words[0] == 0xFFFFFFFF:
            return
        at -= 16


def live(data, block):
    return sum(state == 0xFFFFFFC0 for _, state, *_ in entries(data, block))


def cut_block(data, span):
    """Erases a block that holds no live record, as a cut in its erase or format leaves it."""
    for block in range(*span, BLOCK):
        if not live(data, block):
            data[block:block + BLOCK] = b'\xff' * BLOCK
            return block
    raise ValueError('no empty block in the volume')


def cut_record(data, span):
    """The first program of a new record (its state FC), and nothing after it."""
    for block in range(*span, BLOCK):
        if not live(data, block):
            continue
        *_, (at, state, *_) = entries(data, block)
        if state == 0xFFFFFFFF and data[at - 64:at] == b'\xff' * 64:
            data[at] = 0xFC
            return block
    raise ValueError('no room for a record in the volume')


def start(name, flash, body=None):
    """A start of the installed phone to the UI; its log, with FLASH as the phone left it."""
    con = Console(name)
    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
        '--sim', 'none')
    try:
        wait(con, 'fw89_main: ui 0|fw89_main: storage setup', timeout=120)
        log = con.text()
        require('fw89_main: ui 0' in log and 'storage setup' not in log, 'damaged:\n' + '\n'.join(
            line for line in log.splitlines() if re.search('sgold: |sieffs: ', line)))
        mounts = re.findall(r'sgold: (/\S+) mounted', log)
        require(mounts == ['/data', '/cache', '/config'], f'mounts {mounts}')
        require(not re.search(r'sieffs: .*read only', log, re.I), 'a volume is read only')
        require(not re.search(FAULT + '|sgold: CFI ', log), 'fault in the log')
        if body:
            body(con)
        else:
            emu.phone_sleep(name, 5)  # the start's own writes end, so stopping isn't another cut
    finally:
        run(*EMU, 'stop', name)
    flash.write_bytes((con.log.parent / 'flash.bin').read_bytes())
    return log


def repairs(log):
    """{volume: records repaired + objects mended} of a start's mounts."""
    found = [int(n) for n, _ in MOUNTED.findall(log)]
    checked = CHECKED.findall(log)
    require(len(found) == len(checked) == 3, 'not three mounts')
    return {name: n + int(m) for n, (name, m, _) in zip(found, checked)}


def damage(name, installed, flash):
    data = bytearray(installed)
    where = {'FFS_C': cut_block(data, CONFIG), 'FFS_B': cut_record(data, CACHE),
             'FFS': cut_record(data, DATA)}
    flash.write_bytes(data)
    print('damage: ' + ', '.join(f'{v} at {at:07x}' for v, at in where.items()), flush=True)
    first = repairs(start(name, flash))
    require(all(first.values()), f'not every volume repaired: {first}')
    after = flash.read_bytes()
    require(after[where['FFS_C']:where['FFS_C'] + 6] == b'FFS_C\0', 'the block has no header')
    for a, b in ((0, 0x200000), (0x220000, 0x260000), (0x800000, 0x1000000)):
        require(after[a:b] == data[a:b], 'changed bytes outside the stock storage')
    second = repairs(start(name, flash))
    require(not any(second.values()), f'repaired again: {second}')
    print(f'damage: repaired {first}, then nothing', flush=True)


def refused(name, installed, flash):
    data = bytearray(installed)
    block = max(range(*CONFIG, BLOCK), key=lambda b: live(data, b))
    data[block:block + BLOCK] = b'\xff' * BLOCK
    flash.write_bytes(data)
    with boot(name, flash) as (con, key):
        wait(con, PROMPT + 'damaged')
        key('f2')
        switched_off(name)
    require(but_exit(flash.read_bytes()) == but_exit(data), 'the flash changed')
    print(f'refused: block {block:07x} with files erased: damaged, nothing written', flush=True)


def power_off(con):
    """Stops the machine and waits for the emulator's own end: on a busy disk saving the flash can
    outlast the limits of emu.py stop, which then kills it."""
    pid = emu.read_pid(con.log.parent / 'pid')
    emu.monitor(con.name, 'stop', timeout=120)
    try:
        emu.monitor(con.name, 'quit', timeout=120)
    except OSError:
        pass
    for _ in range(600):
        if not emu.pid_alive(pid):
            return
        time.sleep(.1)
    raise ValueError('the emulator did not end')


def cuts(name, installed, flash, directory, count):
    flash.write_bytes(installed)
    home = directory / 'sieobex'
    file = directory / 'FW89CUT.BIN'
    contents = [bytes((i * 31 + j * 7 + (j >> 8)) & 255 for j in range(9000)) for i in range(count + 3)]

    bystander = contents[-1]

    def pull(con, what):
        if what not in names(client(con, 'ls', '/Cache')):
            return None
        copy = directory / 'copy.bin'
        copy.unlink(missing_ok=True)
        client(con, 'pull', f'/Cache/{what}', copy)
        return copy.read_bytes()

    def client(con, *args, **kwargs):
        return sieobex(con, home, *args, **kwargs)

    def push(con, i):
        file.write_bytes(contents[i])
        client(con, 'push', file, '/Cache/FW89CUT.BIN')

    def first(con):
        client(con, 'connect', con.log.parent / 'serial.pty')
        push(con, 0)
        file.write_bytes(bystander)
        client(con, 'push', file, '/Cache/FW89KEEP.BIN')
        client(con, 'disconnect', ok=None)

    start(name, flash, first)
    held, repaired, broken = contents[0], 0, 0
    for i in range(1, count + 2):
        cut = i <= count
        seen = {}

        def quietly(con):
            try:
                push(con, i)
            except Exception:  # noqa: BLE001 (the phone is gone: that is the test)
                seen['broken'] = True

        def body(con):
            client(con, 'connect', con.log.parent / 'serial.pty')
            require(pull(con, 'FW89KEEP.BIN') == bystander, f'start {i}: another file changed')
            seen['file'] = pull(con, 'FW89CUT.BIN')
            if not cut:
                client(con, 'disconnect', ok=None)
                return
            pushing = threading.Thread(target=quietly, args=(con,))
            pushing.start()
            # Another point of the upload every time. The machine stops at one instant and the
            # emulator saves the flash as it is then: killed, it would lose its own late writes.
            time.sleep(CUT_FIRST + CUT_STEP * (i - 1))
            power_off(con)
            pushing.join()

        log = start(name, flash, body)
        found = repairs(log)
        repaired += any(found.values())
        now = seen['file']
        what = ('gone' if now is None else 'old' if now == held else
                'new' if now == contents[i - 1] else f'{len(now)} bytes of the new')
        print(f'cuts: start {i}: repaired {found}, file {what}, '
              f'upload {"cut" if seen.get("broken") else "done"}', flush=True)
        require(now is None or now == held or contents[i - 1].startswith(now),
                f'start {i}: the file is not what was sent')
        held = now
        broken += bool(seen.get('broken'))
    require(broken, 'no upload was cut')
    print(f'cuts: {broken} of {count} uploads cut, {repaired} starts repaired',
          flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--image', type=Path, help='another build of the S66 image')
    parser.add_argument('--cuts', type=int, default=8)
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold')
    base = Path(os.environ['FW89_FULLFLASH_S66']).read_bytes()
    image = (args.image or ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package('s66', base, image, flash)
        installed = flash.read_bytes()
        damage(args.name, installed, flash)
        refused(args.name, installed, flash)
        if args.cuts:
            cuts(args.name, installed, flash, Path(tmp), args.cuts)
    print('PASS S66 stock volumes after cuts of power')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
