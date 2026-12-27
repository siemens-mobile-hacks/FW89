#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""E71 installed debug boot using a disposable copy of the original three FFS volumes.

FW89_FULLFLASH_E71=... CHECK_BOARDS=e71 CHECK_TESTS=e71 scripts/check.sh emu
"""

import argparse
import hashlib
import json
import os
import re
import sys
import tempfile
from pathlib import Path

from PIL import Image

from uidemo import EMU, FW89IMG, ROOT, Phone, emu_ok, run

# Fingerprint the clean v45 dump before asserting its exact file contents. A phone's
# own dump has different language files and settings, even with the same firmware.
CLEAN_V45 = '39a9e1edf510b1f8ab389afd87275f5f149c55a4e65d5c30cdf6444c57e91f37'
FILES = (
    ('/data/System/T9/t9da.ldb', 56033, 'FF3FDF2B'),
    ('/cache/default/setup.pd', 76, '3CBCC175'),
    ('/config/ctxinit/ctxinit-000.wbxml', 828, '531353CE'),
)


def prepare(base, out, dest):
    flashmap = out / 'gen/flashmap.json'
    flash = json.loads(flashmap.read_text())['flash']
    data = next(r for r in flash['region'] if r['kind'] == 'data')
    start = data['start'] - flash['base']
    with base.open('rb') as src:
        clean = hashlib.file_digest(src, 'sha256').hexdigest() == CLEAN_V45
        src.seek(start)
        stock = dest.parent / 'stock-data.bin'
        stock.write_bytes(src.read(data['size']))
    run([FW89IMG, 'build-flash', '--flashmap', flashmap, '--base', base,
         '--image', out / 'fw89-e71.img', '--data-image', stock, '--out', dest])
    return clean


def shot(p):
    path = p.log.parent / f'{p.path}.png'
    run(EMU + ['shot', p.name, path])
    with Image.open(path) as image:
        low, high = image.convert('L').getextrema()
        if image.size != (240, 320) or low == high:
            raise ValueError(f'blank or wrong size display in {path}')
        return image.convert('RGB').tobytes()


def check(p, clean):
    if not p.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 90):
        raise ValueError(f'UI did not start, see {p.log}')
    log = p.log.read_text(errors='replace')
    for expected in ('board=e71 hwid=413 cpu=208 os=nuttx',
                     'board: e71 image=sgold2-240x320, chip 1b00 rev 10, flash cs0 0020:8819 64M',
                     'hwid 413, bootcore BC85 0300', 'pmic: id 0x86', 'display: jbt6k71 240x320',
                     "data: /data /cache /config the phone's FFS", 'fw89_main: dsp 0',
                     'fw89_main: audiod 0', 'fw89_main: mediad 0'):
        if expected not in log:
            raise ValueError(f'missing {expected!r} in {p.log}')
    for blocks in (71, 20, 32):
        if f'sieffs: {blocks} blocks of 256 KiB,' not in log:
            raise ValueError(f'missing {blocks}-block volume')
    if 'data: FAIL' in log or 'sieffs: formatting' in log:
        raise ValueError('stock mount failed or formatted a volume')
    print('e71: board detection, display, DSP and three stock mounts OK')
    if 'input: END held at start' in log and not p.wait(re.compile(rb'input: END released'), 0):
        raise ValueError('END still held at startup')
    if clean:
        for path, size, crc in FILES:
            if not emu_ok('serial', p.name, '--send', f'fw89 card sum {path}\\r',
                          '--expect', f'card: sum {size} {crc} us ', '--timeout', 30):
                raise ValueError(f'failed read or wrong CRC-32 for {path}')
        print('e71: v45 file CRC-32 verified on /data, /cache and /config')
    else:
        print('e71: other dump, skipped v45-specific file CRCs')
    if err := p.command('test-cfg trace=1 noanim=1 hold=1'):
        raise ValueError(err)
    screens = {}
    for key, expected in ((None, 'home'), ('center', 'menu'), ('end', 'switcher'),
                          ('end', 'home'), ('1', 'dial'), ('end', 'switcher'), ('end', 'home'),
                          ('soft_right', 'home+sheet'), ('soft_right', 'home')):
        if key and (err := p.key(key)):
            raise ValueError(err)
        if p.path != expected:
            raise ValueError(f'after {key or "startup"} expected {expected}, saw {p.path}')
        if expected not in screens:
            screens[expected] = shot(p)
    if len(set(screens.values())) != len(screens):
        raise ValueError('identical screenshots of different UI screens')
    print('e71: Home, menu, switcher, dialler and Phone menu visible and responsive')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', default='e71', choices=['e71'])
    parser.add_argument('--name', default='e71-stock')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--base', type=Path, default=os.getenv('FW89_FULLFLASH_E71'))
    a = parser.parse_args()
    if not a.base:
        parser.error('set FW89_FULLFLASH_E71 or --base')
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', 'e71', '--debug'])
    with tempfile.TemporaryDirectory(prefix='e71-', dir=ROOT / 'build') as tmp:
        dest = Path(tmp) / 'flash.bin'
        clean = prepare(a.base.resolve(), ROOT / 'build/e71-debug', dest)
        run(EMU + ['start', a.name, '--device', 'siemens-e71', '--flash', dest, '--serial'])
        try:
            check(Phone(a.name, 'e71'), clean)
        finally:
            emu_ok('stop', a.name)
    print('PASS e71')


if __name__ == '__main__':
    try:
        main()
    except ValueError as exc:
        sys.exit(f'FAIL e71: {exc}')
