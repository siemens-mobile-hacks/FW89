#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generates the UI theme constants from the approved design tokens (doc/ui/tokens.json, D21).

  tools/ui/gen_theme.py (--board el71|s75|s68 | --density compact|regular) --out DIR

Writes DIR/ui_tokens.h for one density, the one whose "board" (or "boards") has the given board:
  - UI_DENSITY, the screen size, and every size of the density (bars, rows, icons, spacing,
    radii, tile, covers, boot image, scroll bar, progress bar, segment gap, type sizes and
    lines) as UI_* macros;
  - enum ui_color: the roots of doc/ui/tokens.json "color", then the semantic tokens of
    doc/ui/themes/tokens.json in the order of their names;
  - with UI_THEME_TABLES defined, the tables ui/theme/scheme.c resolves schemes with: the tokens'
    names and fallbacks, and the built-in schemes (theme_model.py);
  - the motion timings as UI_MOTION_*;
  - with UI_ICON_NAMES defined, the icons' names, which icon packs use (ui/theme/icons.c).
ui/theme/ reads only this file; no colour or size is written in the UI code.
"""

import argparse
import json
import re
from pathlib import Path

from theme_model import ALPHA, CHECKS, MODES, PLAIN, ROOT_TOKENS, luminance, schemes, tokens

ROOT = Path(__file__).resolve().parents[2]
ICONS = ROOT / 'assets/icons/phosphor/ICONS'


def macro(*parts):
    return 'UI_' + '_'.join(re.sub(r'([a-z])([A-Z])', r'\1_\2', p).upper() for p in parts)


def color(name):
    return macro('c', name.replace('.', '_'))


def argb(hexstr):
    h = hexstr.lstrip('#')
    a = int(h[6:8], 16) if len(h) == 8 else 0xFF
    return f'0x{a:02X}{h[0:6].upper()}'


def tables(roots):
    aliases = tokens()
    names = sorted(aliases)
    out = ['enum ui_color {']
    out += [f'\t{color(c)} = {i},' for i, c in enumerate([*roots, *names])]
    out += [f'\tUI_C_COUNT = {len(roots) + len(names)},',
            f'\tUI_C_ROOTS = {len(roots)}, /* the tokens follow the roots */', '};', '',
            '#ifdef UI_THEME_TABLES',
            '#define NO_COLOR 0xFF', '',
            '/* The tokens by name, sorted: token i is colour UI_C_ROOTS + i. */',
            'static const char *const token_names[UI_C_COUNT - UI_C_ROOTS] = {']
    out += [f'\t"{n}",' for n in names]
    out += ['};', '', '/* The colour a token without a value of its own takes. */',
            'static const uint8_t token_fallbacks[UI_C_COUNT - UI_C_ROOTS] = {']
    fixed = [n for n in names if aliases[n].startswith('#')]
    out += [f'\t{"NO_COLOR" if n in fixed else color(aliases[n])}, /* {n} */' for n in names]
    out += ['};', '', '/* The token a root follows when a file sets it. */',
            'static const uint8_t root_tokens[UI_C_ROOTS] = {']
    out += [f'\t{color(ROOT_TOKENS[r]) if r in ROOT_TOKENS else "NO_COLOR"}, /* {r} */' for r in roots]
    out += ['};', '', 'struct set_color {', '\tuint8_t c;', '\tuint32_t argb;', '};', '',
            '/* The tokens that fall back to no other. */',
            'static const struct set_color fixed_tokens[] = {']
    out += [f'\t{{{color(n)}, {argb(aliases[n])}}},' for n in fixed]
    out += ['};', '', f'#define ALPHA_TOKEN(c) ({" || ".join(f"(c) == {color(n)}" for n in sorted(ALPHA))})',
            '', '/* Foreground, background, and ten times the least contrast between them. */',
            'static const struct {', '\tuint8_t fg, bg, ratio;', '} contrast_checks[] = {']
    out += [f'\t{{{color(fg)}, {color(bg)}, {round(least * 10)}}},' for fg, bg, least in CHECKS]
    out += ['};', '', '/* The luminance of a grey of each RGB565 level, of 65535. */']
    for bits in (5, 6):
        grey = [(i << (8 - bits)) | (i >> (2 * bits - 8)) for i in range(1 << bits)]
        luma = ', '.join(str(round(luminance(f'#{g:02X}{g:02X}{g:02X}') * 65535)) for g in grey)
        out.append(f'static const uint16_t luma{bits}[{1 << bits}] = {{{luma}}};')
    out += ['', '/* The built-in schemes: the roots, and the tokens set besides them. */']
    entries = []
    for i, (ident, name, variants) in enumerate(schemes()):
        for m in MODES:
            out.append(f'static const struct set_color scheme_{i}_{m}[] = {{')
            out += [f'\t{{{color(c)}, {argb(v)}}},' for c, v in variants[m][1].items()]
            out.append('};')
        entries.append(f'\t{{"{ident}", "{name}",\n\t\t{{')
        entries += [f'\t\t\t{{{", ".join(argb(variants[m][0][r]) for r in roots)}}},' for m in MODES]
        entries.append(f'\t\t}}, {{{", ".join(f"scheme_{i}_{m}" for m in MODES)}}},')
        counts = ', '.join(str(len(variants[m][1])) for m in MODES)
        entries.append(f'\t\t{{{counts}}}}},')
    out += ['', 'static const struct {', '\tconst char *id, *name; /* a name with a dot is a string\'s key */',
            '\tuint32_t roots[2][UI_C_ROOTS]; /* dark, light */',
            '\tconst struct set_color *set[2];', '\tuint8_t set_count[2];',
            '} builtin_schemes[] = {', *entries, '};',
            f'#define PLAIN_SCHEMES {PLAIN} /* the first ones: ui_scheme_plain() */', '#endif', '']
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument('--board')
    g.add_argument('--density', choices=['compact', 'regular'])
    p.add_argument('--tokens', type=Path, default=ROOT / 'doc/ui/tokens.json')
    p.add_argument('--out', type=Path, required=True)
    a = p.parse_args()
    tok = json.loads(a.tokens.read_text())
    if a.board:
        names = [n for n, d in tok['density'].items() if a.board in [d['board'], *d.get('boards', [])]]
        if not names:
            raise SystemExit(f'gen_theme: no density for board {a.board} in {a.tokens}')
        name = names[0]
    else:
        name = a.density
    d = tok['density'][name]

    out = ['/* Generated by tools/ui/gen_theme.py from doc/ui/tokens.json; do not edit. */',
           '#pragma once', '', '#include <stdint.h>', '',
           f'#define UI_DENSITY "{name}"',
           f'#define UI_DENSITY_COMPACT {1 if name == "compact" else 0}',
           f'#define UI_MAX_W {d["screen"]["width"]}',
           f'#define UI_MAX_H {d["screen"]["height"]}',
           '#if UI_DENSITY_COMPACT',
           'extern uint16_t ui_screen_width, ui_screen_height;',
           '#define UI_SCREEN_W ui_screen_width',
           '#define UI_SCREEN_H ui_screen_height',
           '#else',
           '#define UI_SCREEN_W UI_MAX_W',
           '#define UI_SCREEN_H UI_MAX_H',
           '#endif',
           '#define UI_SQUARE (UI_SCREEN_H == UI_SCREEN_W)']
    for key in ('space', 'radius', 'icon', 'bar', 'row', 'cover'):
        for k, v in d[key].items():
            out.append(f'#define {macro(key, k)} {v}')
    for k, v in d['type'].items():
        out.append(f'#define {macro("type", k, "size")} {v["size"]}')
        out.append(f'#define {macro("type", k, "line")} {v["line"]}')
    for key in ('pad', 'tile', 'bootImage', 'scrollbar', 'progress', 'segmentGap'):
        out.append(f'#define {macro(key)} {d[key]}')
    out.append('')
    for k, v in tok['motion'].items():
        out.append(f'#define {macro("motion", k)} {v}')
    out.append('')

    names = [n for n in (line.strip() for line in ICONS.read_text().splitlines())
             if n and not n.startswith('#')]
    out += ['#ifdef UI_ICON_NAMES /* by enum fw89_icon */',
            f'static const char *const icon_names[{len(names)}] = {{',
            *(f'\t"{n}",' for n in names), '};', '#endif', '']

    roots = list(tok['color']['dark'])
    out += tables(roots)
    a.out.mkdir(parents=True, exist_ok=True)
    (a.out / 'ui_tokens.h').write_text('\n'.join(out))


if __name__ == '__main__':
    main()
