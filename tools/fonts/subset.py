#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes FW89's font sources, assets/fonts/*.ttf, from the pinned upstream Noto fonts.

  tools/fonts/subset.py [--cache DIR]

For each [[instance]] in tools/fonts/sources.toml: downloads the upstream font into the cache
(default build/fonts-src/) unless it is there with the right SHA-256, makes the static instance
at the given axis values (fontTools varLib.instancer), keeps only the characters of the enabled
ranges of its family in tools/fonts/fonts.toml, drops hinting, and saves it. An instance with
"split = N" is saved as <name>-1.ttf, <name>-2.ttf, ... with at most N characters each, so no file
reaches the repository's 512 KiB blob limit. Run it after changing the ranges; the build itself
never downloads anything.

Needs fontTools (tools/requirements.txt).
"""

import argparse
import hashlib
import sys
import urllib.request
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fontcfg  # noqa: E402

LIMIT = 512 * 1024


def fetch(up, cache):
    name = up['url'].rsplit('/', 1)[1].replace('%5B', '[').replace('%5D', ']')
    path = cache / name
    if path.exists() and hashlib.sha256(path.read_bytes()).hexdigest() == up['sha256']:
        return path
    print(f'subset: downloading {up["url"]}', flush=True)
    cache.mkdir(parents=True, exist_ok=True)
    data = urllib.request.urlopen(up['url']).read()
    digest = hashlib.sha256(data).hexdigest()
    if digest != up['sha256']:
        sys.exit(f'subset: {name}: SHA-256 {digest}, expected {up["sha256"]}')
    path.write_bytes(data)
    return path


def make(src, axes, cps, out):
    font = instancer.instantiateVariableFont(TTFont(src), axes)
    opt = subset.Options()
    opt.hinting = False
    opt.layout_features = ['kern']
    opt.name_IDs = [0, 1, 2, 3, 4, 5, 6, 13, 14]
    opt.notdef_outline = True
    opt.glyph_names = False
    s = subset.Subsetter(opt)
    s.populate(unicodes=cps)
    s.subset(font)
    font.save(out)
    size = out.stat().st_size
    if size >= LIMIT:
        sys.exit(f'subset: {out.name} is {size} bytes, over the blob limit; lower its split')
    print(f'subset: {out.relative_to(fontcfg.ROOT)}: {len(cps)} characters, {size} bytes',
          flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--cache', type=Path, default=fontcfg.ROOT / 'build/fonts-src')
    a = p.parse_args()
    cfg, src = fontcfg.config(), fontcfg.sources()
    fontcfg.ASSETS.mkdir(parents=True, exist_ok=True)
    for inst in src['instance']:
        path = fetch(src['upstream'][inst['upstream']], a.cache)
        have = set(TTFont(path).getBestCmap())
        cps = [c for c in fontcfg.family_codepoints(cfg, inst['family']) if c in have]
        for old in fontcfg.instance_files(inst['name']):
            old.unlink()
        split = inst.get('split')
        if not split:
            make(path, inst['axes'], cps, fontcfg.ASSETS / f'{inst["name"]}.ttf')
            continue
        for n, i in enumerate(range(0, len(cps), split), 1):
            make(path, inst['axes'], cps[i:i + split], fontcfg.ASSETS / f'{inst["name"]}-{n}.ttf')


if __name__ == '__main__':
    main()
