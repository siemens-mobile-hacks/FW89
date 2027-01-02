#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Firmware updates that bring the apps area too (doc/updates.md "With the apps area"), for a phone
whose installed apps the new firmware can't run or update, as at SDK 1.0.

  full_update.py -o DIR CORE.upd89...

CORE.upd89 is a kit's firmware update, with its .release.json, .exports.json and packages/ beside it.
Every installed app is replaced by the default ones. Keep the files out of the kit and of the Store's
uploads, where every .upd89 has to be a release.
"""
import argparse
import json
import sys
import tomllib
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/appstore')]
import appstore  # noqa: E402
import upd89  # noqa: E402
from sgold import update as sgold_update  # noqa: E402
from sgold.universal import APPS_B_PHONES, APPS_PHONES  # noqa: E402

BASE = 0xA0000000
SGOLD_SECTOR = 0x20000
# Where layouts B's apps go (doc/hw/sgold-flash.md): most phones leave out A0000-200000, whose flash
# partition has something FW89 writes, and cut at 400000, where no app may lie across.
SGOLD_B_SPANS = [(0x220000, 0x400000), (0x400000, 0x800000), (0xE00000, 0x1200000)]
SGOLD2 = {'sgold2-132x176': ('s75', 's68', 'c81'), 'sgold2-240x320': ('e71', 'el71')}
# The updater writes nothing above apps_min, where the user's /data may start, and there is no room
# below it for every default package.
SGOLD2_WITHOUT = ('ffmpeg-extra',)
TEXT = 'Firmware and the default apps. All installed apps are replaced; install others again from the Store. Your files stay.'


def read_core(path):
    with zipfile.ZipFile(path) as z:
        files = [line.split()[1:] for line in z.read(upd89.MANIFEST).decode().splitlines()
                 if line.startswith('File: ')]
        return [(int(at, 0), z.read(name)) for at, name in files]


def core_text(release, exports):
    """appstore.core_description()'s text, from the release's tables (tools/appstore/release.py)."""
    lines = [f'core-version {release["sdk"]}', f'core-id {appstore.CORE_ID}',
             'data-window {:#x} {:#x}'.format(*appstore.DATA_WINDOW),
             'hot-window {:#x} {:#x}'.format(*appstore.HOT_WINDOW)]
    for tag, table in (('abi', 'structures'), ('export', 'exports'), ('fwexport', 'internalExports')):
        lines += [' '.join(map(str, [tag, *row])) for row in exports[table]]
    return '\n'.join(lines) + '\n'


def apps_parts(core, runs, block, packages, spans=None):
    """[(flash offset, bytes)] of the whole RUNS ([(start, end)], flash offsets) with PACKAGES in
    SPANS, by default the same; the rest is erased."""
    low = runs[0][0]
    data = bytearray(b'\xff' * (runs[-1][1] - low))
    appstore.install(data, BASE + low, [(BASE + a, b - a, block, False) for a, b in spans or runs],
                     core, packages, managed=True)
    return [(a, bytes(data[a - low:b - low])) for a, b in runs]


def sgold(core, packages):
    """(phones, parts, layouts) of each file: the apps area differs by layout."""
    areas = sgold_update.full.stock_volumes._boardgen().SGOLD_APPS
    for phones, layouts, spans in (
            (APPS_PHONES, ['a'], None), (APPS_B_PHONES, [x for x in areas if x != 'a'], SGOLD_B_SPANS)):
        runs = areas[layouts[0]]
        if any(areas[x] != runs for x in layouts):
            raise ValueError(f'{layouts}: different apps areas')
        yield phones, apps_parts(core, runs, SGOLD_SECTOR, packages, spans), layouts


def sgold2(core, packages, phones, image_end):
    flash = tomllib.loads((ROOT / f'boards/{phones[0]}.toml').read_text())['flash']
    block = flash['block']
    start = min(r['start'] for r in flash['region'] if r['kind'] == 'apps') - BASE
    run = (max(start, -(-image_end // block) * block), flash['apps_min'] - BASE)
    yield '-'.join(p.upper() for p in phones), apps_parts(core, [run], block, packages), ()


def make(path, out):
    release, exports = (json.loads(path.with_suffix(f'.{x}.json').read_text()) for x in ('release', 'exports'))
    platform, version = release['platform'], release['commit']
    without = () if platform == 'sgold' else SGOLD2_WITHOUT
    packages = [path.parent / f'packages/{p["sha256"]}.pkg89'
                for p in sorted(release['packages'], key=lambda p: p['id']) if p['id'] not in without]
    firmware, core = read_core(path), core_text(release, exports)
    files = (sgold(core, packages) if platform == 'sgold' else
             sgold2(core, packages, SGOLD2[platform], firmware[-1][0] + len(firmware[-1][1])))
    for phones, parts, layouts in files:
        name = out / f'FW89-{version}_{phones}_with_apps.upd89'
        upd89.pack(name, 'FW89', version, TEXT, [], firmware + parts, layouts, release['sdk'])
        print(f'{name}: {name.stat().st_size} bytes')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('core', type=Path, nargs='+', metavar='CORE.upd89')
    p.add_argument('-o', '--out', type=Path, required=True)
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    try:
        for path in a.core:
            make(path, a.out)
    except (upd89.UpdateError, ValueError, KeyError, OSError, RuntimeError, zipfile.BadZipFile) as exc:
        p.error(str(exc))


if __name__ == '__main__':
    main()
