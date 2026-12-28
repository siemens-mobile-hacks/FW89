#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Turns FW89's pixel-art icons into LVGL icon fonts for the compact density (D35).

  tools/ui/gen_pixel_icons.py --out DIR --large FILE
                                            ui_font_icon_<key>.c for every token icon size; the
                                            hero one has the icons of FILE (tools/ui/large_icons.py)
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
from icon_names import ADD, FIRST, WEIGHTS, icon_names  # noqa: E402
from large_icons import codepoints  # noqa: E402

SRC = ROOT / 'assets/icons/pixel'
ICON_SIZES = ['status', 'inline', 'list', 'menu', 'hero']


def sources():
    return sorted(SRC.glob('*.txt'), key=lambda f: int(f.stem))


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
    where = (SRC / f'{size}.txt').relative_to(ROOT)
    missing = [f'{n} {w}' for n in names for w in WEIGHTS if (n, w) not in grids]
    extra = sorted({n for n, _ in grids} - set(names))
    if missing:
        sys.exit(f'{where}: no drawing of {", ".join(missing)}: run {ADD}, which appends a draft '
                 'to edit')
    if extra:
        sys.exit(f'{where}: {", ".join(extra)}: not in assets/icons/phosphor/ICONS')
    return names, grids


def glyphs(size):
    names, grids = load(size)
    out = {}
    for i, name in enumerate(names):
        for w in WEIGHTS:
            g = bdf.trim(bdf.Glyph(size, 0, 0, [list(r) for r in reversed(grids[(name, w)])][::-1]))
            out[FIRST[w] + i] = g
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--out', type=Path)
    p.add_argument('--tokens', type=Path, default=ROOT / 'doc/ui/tokens.json')
    p.add_argument('--large', type=Path)
    p.add_argument('--check', action='store_true')
    a = p.parse_args()
    if a.out and not a.large:
        p.error('--out needs --large')
    sizes = json.loads(a.tokens.read_text())['density']['compact']['icon']
    report = []
    for key in ICON_SIZES:
        n = sizes[key]
        g = glyphs(n)
        if a.out:
            if key == 'hero':
                g = {cp: g[cp] for cp in codepoints(a.large)}
            a.out.mkdir(parents=True, exist_ok=True)
            name = f'ui_font_icon_{key}'
            report.append((name,) + lvgl_bitmap_font.write(a.out / f'{name}.c', name, g, n, 0))
    for name, cnt, bm, tot in report:
        print(f'{name:28} {cnt:6} glyphs {bm:9} bitmap bytes {tot:9} bytes')


if __name__ == '__main__':
    main()
