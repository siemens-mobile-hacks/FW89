#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fails if the UI's own text uses a character its fonts don't have.

  tools/fonts/check_glyphs.py

The text: every string of assets/strings/*.toml and every string literal in ui/ and apps/. The
fonts: the enabled ranges of tools/fonts/fonts.toml, as far as the subset fonts in assets/fonts
have them (what tools/fonts/build_fonts.py puts into the LVGL fonts), plus the clock face's
symbols. Prints each missing character with where it is used; LVGL would draw a placeholder box.
"""

import re
import sys
import tomllib
from pathlib import Path

from fontTools.ttLib import TTFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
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
    have = covered(cfg)
    missing = {}
    for where, text in texts():
        for ch in text:
            cp = ord(ch)
            if cp < 0x20 or cp in have:
                continue
            missing.setdefault(cp, where)
    for cp, where in sorted(missing.items()):
        print(f'check_glyphs: U+{cp:04X} {chr(cp)!r} has no glyph (used in {where})')
    if missing:
        sys.exit(1)
    print(f'check_glyphs: OK, {len(have)} characters in the fonts')


if __name__ == '__main__':
    main()
