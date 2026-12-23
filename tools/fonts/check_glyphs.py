#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fails if the UI's own text uses a character its fonts don't have.

  tools/fonts/check_glyphs.py

The text: every string of assets/strings/*.toml and every string literal in the .c files of
ui/ and apps/ (ui/widgets/emoji_page.h is drawn by the emoji library). The fonts, per density: the enabled ranges of tools/fonts/fonts.toml, as far as the fonts the density
is built from (its fontSource in doc/ui/tokens.json) have them. "noto": the subset fonts in
assets/fonts, what tools/fonts/build_fonts.py converts. "pixel": the faces of tools/fonts/pixel.toml that
build_pixel_fonts.py converts, a character counting when every text style's faces have it (CJK:
the fallback's faces). Prints each missing character with the density and where it is used;
LVGL would draw a placeholder box.
"""

import json
import re
import sys
import tomllib
from pathlib import Path

from fontTools.ttLib import TTFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_pixel_fonts  # noqa: E402
import fontcfg  # noqa: E402

ROOT = fontcfg.ROOT
LITERAL = re.compile(r'"((?:[^"\\\n]|\\.)*)"')


def covered(cfg):
    cmaps = {}
    out = set()
    for r in cfg['range']:
        if not r['enabled']:
            continue
        fam = r['family']
        if fam not in cmaps:
            cps = set()
            for f in fontcfg.instance_files(f'{fam}-regular'):
                cps |= set(TTFont(f).getBestCmap())
            cmaps[fam] = cps
        out |= set(r['cps']) & cmaps[fam]
    return out


def covered_pixel(cfg):
    pcfg = fontcfg.pixel()
    faces = build_pixel_fonts.Faces(pcfg)
    main = {c for r in cfg['range'] if r['enabled'] and not r['cjk'] for c in r['cps']}
    cjk = {c for r in cfg['range'] if r['enabled'] and r['cjk'] for c in r['cps']}

    def has(names):
        return set().union(*(faces.get(n).glyphs for n in names))
    for style, s in pcfg['style'].items():
        if style != 'display':
            main &= has(s['faces'])
    cjk_faces = {n for c in pcfg.get('cjk', {}).values() for n in c['faces']}
    return main | (cjk & has(cjk_faces))


def texts():
    for f in sorted((ROOT / 'assets/strings').glob('*.toml')):
        def walk(v, key):
            if isinstance(v, dict):
                for k, x in v.items():
                    yield from walk(x, f'{key}.{k}' if key else k)
            elif isinstance(v, list):
                for i, x in enumerate(v):
                    yield from walk(x, f'{key}.{i}')
            else:
                yield f'{f.relative_to(ROOT)} {key}', str(v)
        yield from walk(tomllib.loads(f.read_text()), '')
    for d in ('ui', 'apps'):
        for f in sorted((ROOT / d).rglob('*.c')):
            for n, line in enumerate(f.read_text().splitlines(), 1):
                if line.lstrip().startswith(('#include', '*', '/*')):
                    continue
                for m in LITERAL.finditer(line):
                    yield f'{f.relative_to(ROOT)}:{n}', m.group(1)


def main():
    cfg = fontcfg.config()
    dens = json.loads((ROOT / 'doc/ui/tokens.json').read_text())['density']
    have = {d: covered_pixel(cfg) if v['fontSource'] == 'pixel' else covered(cfg)
            for d, v in dens.items()}
    missing = {}
    for where, text in texts():
        for ch in text:
            cp = ord(ch)
            if cp < 0x20:
                continue
            for d, cps in have.items():
                if cp not in cps:
                    missing.setdefault((cp, d), where)
    for (cp, d), where in sorted(missing.items()):
        print(f'check_glyphs: U+{cp:04X} {chr(cp)!r} has no glyph in the {d} fonts (used in {where})')
    if missing:
        sys.exit(1)
    print('check_glyphs: OK, ' + ', '.join(f'{len(c)} characters in the {d} fonts'
                                           for d, c in have.items()))


if __name__ == '__main__':
    main()
