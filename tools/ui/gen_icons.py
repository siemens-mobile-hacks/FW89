#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Turns FW89's icons, Vinyl, into LVGL fonts, which draw them in the colour of the text.

  tools/ui/gen_icons.py --density compact|regular --large FILE --out DIR
                                       ui_font_icon_<key>.c for every token icon size, the hero one
                                       with the icons of FILE (tools/ui/large_icons.py);
                                       ui_font_icon_app_<px>.c with the apps' own pictures, and
                                       ui_app_icons.h, which finds them
  tools/ui/gen_icons.py --density D --list   print the C files
  tools/ui/gen_icons.py --sdk-header   rewrite sdk/include/fw89/icons.h (committed)
  tools/ui/gen_icons.py --check        fail if a drawing is missing or icons.h is not current

The drawings are text grids, assets/icons/vinyl/<group>/<px>.txt (doc/ui/README.md, "Icons"). A size
is never scaled from another: a place shows the largest drawing that fits it, in its middle. The
glyphs are 4 bpp at U+E000 + n and, filled, U+E100 + n, where n is the icon's line in
assets/icons/phosphor/ICONS; an app's is at U+E200 + its place among the apps' names.
"""

import argparse
import json
import re
import sys
from pathlib import Path

from icon_names import ADD, FIRST, LIST, ROOT, WEIGHTS, constant, icon_names
from large_icons import codepoints

sys.path.insert(0, str(ROOT / 'tools/fonts'))
import bdf  # noqa: E402
import lvgl_bitmap_font  # noqa: E402

SDK_HEADER = ROOT / 'sdk/include/fw89/icons.h'
SRC = ROOT / 'assets/icons/vinyl'
TOKENS = ROOT / 'doc/ui/tokens.json'
ICON_SIZES = ['status', 'inline', 'list', 'menu', 'hero']
APP_SIZES = {'compact': [12, 14, 24], 'regular': [16, 20, 40]}
SMALLEST = 12  # the smallest drawings; a smaller place grows to it (UI_ICON_ART_MIN)
APP_FIRST = 0xE200
INK = {'.': 0, '#': 15} | {c: int(c, 16) for c in '123456789abcde'}


def sources(group):
    return sorted((SRC / group).glob('*.txt'), key=lambda f: int(f.stem))


def parse(path):
    """{(name, weight): rows of 0 to 15}."""
    size, out, cur, rows = int(path.stem), {}, None, []

    def close(n):
        if cur is None:
            return
        if len(rows) != size:
            sys.exit(f'{path}:{n}: {cur[0]} has {len(rows)} rows, not {size}')
        for w in cur[1]:
            if (cur[0], w) in out:
                sys.exit(f'{path}:{n}: {cur[0]} {w} drawn twice')
            out[cur[0], w] = [[INK[ch] for ch in r] for r in rows]

    text = path.read_text().splitlines()
    for n, line in enumerate(text, 1):
        if line.startswith('# ') or not line.strip():
            continue
        if line.startswith('== '):
            close(n)
            parts = line[3:].split()
            weights = parts[1:] or list(WEIGHTS)
            if len(parts) > 2 or any(w not in WEIGHTS for w in weights):
                sys.exit(f'{path}:{n}: bad header {line!r}')
            cur, rows = (parts[0], weights), []
            continue
        if cur is None or len(line) != size or set(line) - set(INK):
            sys.exit(f'{path}:{n}: expected a row of {size} of ".", "1" to "e" and "#"')
        rows.append(line)
    close(len(text))
    return out


def load(group, px):
    """A size's drawings. The status bar's are only those that differ from the system's."""
    path = SRC / group / f'{px}.txt'
    grids = parse(path)
    where = path.relative_to(ROOT)
    names = app_names() if group == 'apps' else icon_names()
    missing = [f'{n} {w}' for n in names for w in WEIGHTS if (n, w) not in grids]
    extra = sorted({n for n, _ in grids} - set(names))
    if missing and group != 'status':
        sys.exit(f'{where}: no drawing of {", ".join(missing)}' + ('' if group == 'apps' else
                 f': run {ADD}, which appends a draft to edit'))
    if extra:
        sys.exit(f'{where}: {", ".join(extra)}: not ' + ('drawn at every size' if group == 'apps'
                                                         else f'in {LIST.relative_to(ROOT)}'))
    return grids


def app_names():
    return sorted({n for n, _ in parse(sources('apps')[0])})


def fitting(group, box):
    return max(int(f.stem) for f in sources(group) if int(f.stem) <= max(box, SMALLEST))


def pictures(key, box):
    """{(name, weight): the drawing} for a token's size."""
    out = load('system', fitting('system', box))
    if key == 'status':
        out |= load('status', fitting('status', box))
    return out


def glyph(rows, box):
    """The drawing in the middle of a place of BOX pixels."""
    edge = (box - len(rows)) // 2
    g = bdf.trim(bdf.Glyph(len(rows), 0, 0, rows))
    return bdf.Glyph(box, g.x + edge, g.y + edge, g.rows)


def in_image(large, grids):
    """The hero icons of the image: those of LARGE, and the other weight where it is the same."""
    names = icon_names()
    used = {(names[cp - FIRST[w]], w) for cp in codepoints(large) for w in WEIGHTS
            if 0 <= cp - FIRST[w] < len(names)}
    return used | {(n, w) for n, _ in used for w in WEIGHTS if grids[n, 'bold'] == grids[n, 'fill']}


def icon_font(out, key, box, large):
    grids, names = pictures(key, box), icon_names()
    box = max(box, SMALLEST)
    want = {(n, w) for n in names for w in WEIGHTS}
    if key == 'hero':
        want = in_image(large, grids)
    glyphs, same = {}, {}
    for n, w in want:
        cp = FIRST[w] + names.index(n)
        if w == 'fill' and (n, 'bold') in want and grids[n, 'bold'] == grids[n, w]:
            same[cp] = FIRST['bold'] + names.index(n)
        else:
            glyphs[cp] = glyph(grids[n, w], box)
    name = f'ui_font_icon_{key}'
    return (name, *lvgl_bitmap_font.write(out / f'{name}.c', name, glyphs, box, 0, bpp=4, same=same))


def app_font(out, px):
    grids = load('apps', px)
    glyphs = {APP_FIRST + i: glyph(grids[n, 'bold'], px) for i, n in enumerate(app_names())}
    name = f'ui_font_icon_app_{px}'
    return (name, *lvgl_bitmap_font.write(out / f'{name}.c', name, glyphs, px, 0, bpp=4))


def app_header(density):
    sizes = APP_SIZES[density]
    lines = ['/* Generated by tools/ui/gen_icons.py from assets/icons/vinyl/apps; do not edit. */',
             '#pragma once', '', '#include "lvgl.h"', '',
             *(f'extern const lv_font_t ui_font_icon_app_{px};' for px in sizes), '',
             '/* By size. */', 'static const lv_font_t *const app_fonts[] = {',
             *(f'\t&ui_font_icon_app_{px},' for px in sizes), '};', '',
             f'#define UI_APP_ICON_FIRST 0x{APP_FIRST:X}u', '',
             '/* By glyph, sorted: the apps as icon packs name them. */',
             'static const char *const app_icon_names[] = {',
             *(f'\t"{n}",' for n in app_names()), '};', '']
    return '\n'.join(lines)


def files(density):
    return [f'ui_font_icon_{k}.c' for k in ICON_SIZES] + \
           [f'ui_font_icon_app_{px}.c' for px in APP_SIZES[density]]


def build(density, large, out):
    sizes = json.loads(TOKENS.read_text())['density'][density]['icon']
    out.mkdir(parents=True, exist_ok=True)
    report = [icon_font(out, key, sizes[key], large) for key in ICON_SIZES]
    report += [app_font(out, px) for px in APP_SIZES[density]]
    (out / 'ui_app_icons.h').write_text(app_header(density))
    for name, cnt, bm, tot in report:
        print(f'{name:28} {cnt:6} glyphs {bm:9} bitmap bytes {tot:9} bytes')


def keep_numbers(names):
    """Apps are built with the numbers of the committed header."""
    now = {constant(name): n for n, name in enumerate(names)}
    for name, n in re.findall(r'^\t(FW89_ICON_\w+) = (\d+),', SDK_HEADER.read_text(), re.M):
        if name != 'FW89_ICON_COUNT' and now.get(name) != int(n):
            raise SystemExit(f'gen_icons: {name} is {n} in built apps, and '
                             f'{now.get(name, "gone")} by assets/icons/phosphor/ICONS: keep the '
                             'lines that are there and add new icons at the end')


def sdk_header(names):
    lines = ['/* SPDX-License-Identifier: MIT */',
             '/* Generated by tools/ui/gen_icons.py from assets/icons/phosphor/ICONS; do not edit. */',
             '/*', ' * Icons, with Phosphor\'s names where it has the icon: FW89_ICON_<NAME>, combined with',
             ' * FW89_ICON_FILL for the filled one, which most icons draw the same. The values follow ICONS;',
             ' * new icons go at its end.',
             ' */', '#pragma once', '', 'enum fw89_icon {']
    lines += [f'\t{constant(name)} = {n},' for n, name in enumerate(names)]
    lines += [f'\tFW89_ICON_COUNT = {len(names)},', '\tFW89_ICON_NONE = 0x3FF,', '};', '',
              '#define FW89_ICON_FILL 0x400', '']
    return '\n'.join(lines)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--density', choices=list(APP_SIZES))
    p.add_argument('--large', type=Path)
    p.add_argument('--out', type=Path)
    p.add_argument('--list', action='store_true')
    p.add_argument('--sdk-header', action='store_true')
    p.add_argument('--check', action='store_true')
    a = p.parse_args()
    names = icon_names()
    keep_numbers(names)
    if a.list or a.out:
        if not a.density or (a.out and not a.large):
            p.error('--list needs --density, --out also --large')
        if a.list:
            print(';'.join(files(a.density)))
        else:
            build(a.density, a.large, a.out)
    text = sdk_header(names)
    if a.check:
        for group in ('system', 'status', 'apps'):
            for path in sources(group):
                load(group, int(path.stem))
        if SDK_HEADER.read_text() != text:
            raise SystemExit(f'gen_icons: {SDK_HEADER.relative_to(ROOT)} is out of date; run '
                             'tools/ui/add_icon.py')
    if a.sdk_header:
        SDK_HEADER.write_text(text)


if __name__ == '__main__':
    main()
