#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Turns FW89's pixel-art icons into LVGL icon fonts for the compact density (D35).

  tools/ui/gen_pixel_icons.py --out DIR     ui_font_icon_<key>.c for every token icon size
  tools/ui/gen_pixel_icons.py --check       validate the sources only

The sources are text grids, one file per size: assets/icons/pixel/<size>.txt. Each icon of
assets/icons/phosphor/ICONS has a block "== name" (one drawing for both weights) or the two
blocks "== name bold" and "== name fill", followed by exactly <size> rows of <size> characters,
"#" for ink and "." for none; comment lines start with "# ". The glyphs are 1 bpp at U+E000 + n
(bold) and U+E100 + n (fill), n being the icon's line in ICONS, as tools/ui/gen_icons.py numbers
them for the regular density; LVGL tints them with the text colour. Each size is drawn on its own,
never scaled from another.
"""

import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/fonts'))
import bdf  # noqa: E402
import lvgl_bitmap_font  # noqa: E402

SRC = ROOT / 'assets/icons/pixel'
ICON_SIZES = ['status', 'inline', 'list', 'menu', 'hero']
BOLD, FILL = 0xE000, 0xE100


def icon_names():
    lines = (ROOT / 'assets/icons/phosphor/ICONS').read_text().splitlines()
    return [x.strip() for x in lines if x.strip() and not x.startswith('#')]


def parse(path, size):
    """{(name, weight): rows} with weight 'bold' or 'fill'."""
    out, cur, rows = {}, None, []
    text = path.read_text().splitlines()

    def close(n):
        if cur is None:
            return
        if len(rows) != size:
            sys.exit(f'{path}:{n}: {cur[0]} has {len(rows)} rows, not {size}')
        for w in cur[1]:
            if (cur[0], w) in out:
                sys.exit(f'{path}:{n}: {cur[0]} {w} drawn twice')
            out[(cur[0], w)] = [[1 if ch == '#' else 0 for ch in r] for r in rows]

    for n, line in enumerate(text, 1):
        if line.startswith('# ') or not line.strip():
            continue
        if line.startswith('== '):
            close(n)
            parts = line[3:].split()
            weights = parts[1:] or ['bold', 'fill']
            if len(parts) > 2 or any(w not in ('bold', 'fill') for w in weights):
                sys.exit(f'{path}:{n}: bad header {line!r}')
            cur, rows = (parts[0], weights), []
            continue
        if cur is None or len(line) != size or set(line) - set('#.'):
            sys.exit(f'{path}:{n}: expected a row of {size} "#" or "."')
        rows.append(line)
    close(len(text))
    return out


def load(size):
    grids = parse(SRC / f'{size}.txt', size)
    names = icon_names()
    missing = [f'{n} {w}' for n in names for w in ('bold', 'fill') if (n, w) not in grids]
    extra = sorted({n for n, _ in grids} - set(names))
    if missing or extra:
        sys.exit(f'gen_pixel_icons: {size}.txt: missing {missing}, unknown {extra}')
    return names, grids


def glyphs(size):
    names, grids = load(size)
    out = {}
    for i, name in enumerate(names):
        for w, base in (('bold', BOLD), ('fill', FILL)):
            g = bdf.trim(bdf.Glyph(size, 0, 0, [list(r) for r in reversed(grids[(name, w)])][::-1]))
            out[base + i] = g
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--out', type=Path)
    p.add_argument('--tokens', type=Path, default=ROOT / 'doc/ui/tokens.json')
    p.add_argument('--check', action='store_true')
    a = p.parse_args()
    sizes = json.loads(a.tokens.read_text())['density']['compact']['icon']
    report = []
    for key in ICON_SIZES:
        n = sizes[key]
        g = glyphs(n)
        if a.out:
            a.out.mkdir(parents=True, exist_ok=True)
            name = f'ui_font_icon_{key}'
            report.append((name,) + lvgl_bitmap_font.write(a.out / f'{name}.c', name, g, n, 0))
    for name, cnt, bm, tot in report:
        print(f'{name:28} {cnt:6} glyphs {bm:9} bitmap bytes {tot:9} bytes')


if __name__ == '__main__':
    main()
