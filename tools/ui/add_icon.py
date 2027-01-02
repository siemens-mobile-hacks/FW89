#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Adds icons to FW89 (doc/ui/README.md, "Adding an icon").

  tools/ui/add_icon.py NAME...   appends the names to assets/icons/phosphor/ICONS, then as without
  tools/ui/add_icon.py           makes what an icon of the list lacks:
      its SVGs, bold and fill, from the Phosphor package that PROVENANCE names;
      a draft of its pixel drawing at every size of assets/icons/pixel, to be looked at and edited;
      sdk/include/fw89/icons.h and the mockup page.

The names are Phosphor's (https://phosphoricons.com). An icon that isn't there needs
assets/icons/phosphor/{bold,fill}/NAME-{bold,fill}.svg first, on a 256x256 viewBox. Needs
rsvg-convert (librsvg2-bin).
"""

import argparse
import hashlib
import os
import re
import subprocess
import sys
import tarfile
import urllib.request
from importlib.util import find_spec
from pathlib import Path

VENV = Path(__file__).resolve().parents[2] / '.venv/bin/python'
if not all(map(find_spec, ('fontTools', 'numpy', 'PIL'))) and sys.prefix == sys.base_prefix:
    if not VENV.exists():
        sys.exit('add_icon: pip install -r tools/requirements.txt')
    os.execv(VENV, [VENV, *sys.argv])

import numpy as np  # noqa: E402

import gen_pixel_icons  # noqa: E402
from icon_names import LIST, PHOSPHOR, ROOT, WEIGHTS, icon_names  # noqa: E402
from icon_packs import draw_line  # noqa: E402

CACHE = ROOT / 'build/phosphor'


def package():
    text = (PHOSPHOR / 'PROVENANCE').read_text()
    url = re.search(r'^Tarball:\s+(\S+)', text, re.M)[1]
    want = re.search(r'^SHA-256:\s+(\S+)', text, re.M)[1]
    path = CACHE / url.rsplit('/', 1)[1]
    if not path.exists():
        print(f'fetching {url}')
        with urllib.request.urlopen(url, timeout=60) as r:
            data = r.read()
        CACHE.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    if hashlib.sha256(path.read_bytes()).hexdigest() != want:
        path.unlink()
        sys.exit(f'add_icon: {url} is not the package of {PHOSPHOR.relative_to(ROOT)}/PROVENANCE')
    return tarfile.open(path)


def fetch(names):
    missing = [(n, w) for n in names for w in WEIGHTS if not (PHOSPHOR / w / f'{n}-{w}.svg').exists()]
    if not missing:
        return []
    got = {}
    with package() as tar:
        for name, weight in missing:
            try:
                got[name, weight] = tar.extractfile(
                    f'package/assets/{weight}/{name}-{weight}.svg').read()
            except KeyError:
                sys.exit(f'add_icon: Phosphor has no icon "{name}" ({weight}). Look it up at '
                         f'https://phosphoricons.com, or draw {PHOSPHOR.relative_to(ROOT)}/{weight}/'
                         f'{name}-{weight}.svg and run this again')
    for (name, weight), data in got.items():
        (PHOSPHOR / weight / f'{name}-{weight}.svg').write_bytes(data)
    return missing


def draft(name, weight, px):
    alpha = draw_line(PHOSPHOR / weight / f'{name}-{weight}.svg', px)[..., 3]
    ink = alpha >= 0.5
    return np.where(ink if ink.any() else alpha > 0.2, '#', '.')


def drafts(names):
    """Appends a drawing to each size's file for the icons it lacks."""
    made = []
    for path in gen_pixel_icons.sources():
        px = int(path.stem)
        have = gen_pixel_icons.parse(path, px)
        text = path.read_text().rstrip('\n') + '\n'
        for name in names:
            lacks = [w for w in WEIGHTS if (name, w) not in have]
            rows = {w: '\n'.join(map(''.join, draft(name, w, px))) for w in lacks}
            if len(lacks) == 2 and rows['bold'] == rows['fill']:
                text += f'\n== {name}\n{rows["bold"]}\n'
            else:
                for w in lacks:
                    text += f'\n== {name} {w}\n{rows[w]}\n'
            made += [(path, name)] if lacks else []
        path.write_text(text)
    return made


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('names', nargs='*', metavar='NAME')
    a = p.parse_args()
    before = LIST.read_text()
    known = icon_names()
    new = [n for n in dict.fromkeys(a.names) if n not in known]
    if bad := [n for n in new if not re.fullmatch(r'[a-z][a-z0-9-]*', n)]:
        sys.exit(f'add_icon: {" ".join(bad)}: a name has small letters, digits and "-"')
    for n in a.names:
        if n in known:
            print(f'{n}: FW89 has it already')
    LIST.write_text(before.rstrip('\n') + '\n' + ''.join(f'{n}\n' for n in new))
    try:
        names = icon_names()
        fetched = fetch(names)
    except (SystemExit, OSError):
        LIST.write_text(before)
        raise
    made = drafts(names)
    for tool in (['gen_icons.py', '--sdk-header'], ['mockup_assets.py']):
        subprocess.run([sys.executable, ROOT / 'tools/ui' / tool[0], *tool[1:]], check=True,
                       stdout=subprocess.DEVNULL)
    for name, weight in fetched:
        print(f'{(PHOSPHOR / weight).relative_to(ROOT)}/{name}-{weight}.svg')
    for name in dict.fromkeys(n for _, n in made):
        files = ', '.join(sorted({p.name for p, n in made if n == name}, key=lambda n: int(n[:-4])))
        print(f'{name}: drafts at the end of {files} in {gen_pixel_icons.SRC.relative_to(ROOT)}: '
              'look at them and edit what isn\'t clear')


if __name__ == '__main__':
    main()
