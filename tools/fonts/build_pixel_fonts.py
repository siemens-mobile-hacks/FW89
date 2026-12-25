#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Converts FW89's pixel fonts to LVGL C sources, 1 bpp at their native size (D35).

  tools/fonts/build_pixel_fonts.py --out DIR [--report] [--ram-boot]
  tools/fonts/build_pixel_fonts.py --list

The config (tools/fonts/pixel.toml) names the faces (BDF files in assets/fonts/pixel/) and, per
type style of doc/ui/tokens.json, the faces it takes glyphs from in order. The characters are the
enabled ranges of tools/fonts/fonts.toml: ranges with cjk = true go into the CJK fallback font
that the style names, the others into the style's own font; the clock (display) holds
clock_symbols. Writes into DIR what build_fonts.py writes for the regular density: ui_font_<style>.c,
ui_font_cjk_<n>.c, ui_fonts.h (which also declares the icon fonts of tools/ui/gen_pixel_icons.py)
and fonts.txt. No anti-aliasing: 1 bit per pixel, no kerning, no scaling. --list prints the C
files of both tools, for CMake. --ram-boot leaves fonts.toml's flash_only ranges out, as
build_fonts.py does.
"""

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bdf  # noqa: E402
import fontcfg  # noqa: E402
import lvgl_bitmap_font  # noqa: E402

STYLES = ['caption', 'captionStrong', 'body', 'bodyStrong', 'title', 'headline', 'display']
ICON_SIZES = ['status', 'inline', 'list', 'menu', 'hero']


def c_ident(style):
    return ''.join('_' + ch.lower() if ch.isupper() else ch for ch in style)


class Faces:
    def __init__(self, cfg):
        self.cfg = cfg
        self.cache = {}

    def get(self, name):
        if name not in self.cache:
            src = self.cfg['source'][name]
            fonts = []
            for n in src['files']:
                files = fontcfg.pixel_files(n)
                if not files:
                    sys.exit(f'build_pixel_fonts: no assets/fonts/pixel/{n}*.bdf; run '
                             'tools/fonts/subset.py --pixel')
                fonts += [bdf.read_bdf(f) for f in files]
            f = bdf.merge(*fonts)
            if src.get('embolden'):
                f = bdf.embolden(f)
            self.cache[name] = f
        return self.cache[name]


def pick(faces, names, cps, embolden):
    out, missing = {}, []
    fonts = [faces.get(n) for n in names]
    for cp in cps:
        for f in fonts:
            if cp in f.glyphs:
                out[cp] = f.glyphs[cp]
                break
        else:
            missing.append(cp)
    if embolden:
        tmp = bdf.Font(glyphs=out)
        out = bdf.embolden(tmp).glyphs
    return out, missing


def baseline(glyphs, line, explicit=None):
    """Centres the capital height in the line, unless the config gives the baseline."""
    if explicit is not None:
        return explicit
    h = glyphs.get(ord('H')) or glyphs.get(ord('0'))
    cap = h.y + h.h if h else line * 2 // 3
    top = (line - cap + 1) // 2
    return line - top - cap


def overflow(glyphs, line, base):
    """Glyphs whose ink leaves the line box: (codepoint, rows above, rows below)."""
    out = []
    for cp, g in glyphs.items():
        if not g.rows:
            continue
        above = g.y + g.h - (line - base)
        below = -g.y - base
        if above > 0 or below > 0:
            out.append((cp, max(above, 0), max(below, 0)))
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--config', type=Path, default=fontcfg.HERE / 'pixel.toml')
    p.add_argument('--fonts', type=Path, default=fontcfg.HERE / 'fonts.toml')
    p.add_argument('--tokens', type=Path, default=fontcfg.ROOT / 'doc/ui/tokens.json')
    p.add_argument('--density', default='compact')
    p.add_argument('--out', type=Path)
    p.add_argument('--report', action='store_true', help='print missing and overflowing glyphs')
    p.add_argument('--list', action='store_true', help='print the C files and stop')
    p.add_argument('--ram-boot', action='store_true',
                   help="leave fonts.toml's flash_only ranges out (RAM-boot payloads)")
    p.add_argument('--cjk-base', action='store_true',
                   help='also write ui_font_cjk_<n>_base.c: the CJK fallback without the '
                        'flash_only ranges, the image\'s part when the cjkfont package has the '
                        'rest (D131)')
    a = p.parse_args()
    cfg = fontcfg.load(a.config)
    if a.list:
        names = [f'ui_font_cjk_{k}' for k in cfg.get('cjk', {})]
        names += [f'ui_font_{c_ident(s)}' for s in STYLES]
        names.append('ui_font_terminal')
        names += [f'ui_font_icon_{k}' for k in ICON_SIZES]
        print(';'.join(f'{n}.c' for n in names))
        return
    if not a.out:
        p.error('--out is required')
    fcfg = fontcfg.config(a.fonts, a.ram_boot)
    dens = json.loads(a.tokens.read_text())['density'][a.density]
    faces = Faces(cfg)
    main_cps = sorted({c for r in fcfg['range'] if r['enabled'] and not r['cjk'] for c in r['cps']})
    cjk_cps = sorted({c for r in fcfg['range'] if r['enabled'] and r['cjk'] for c in r['cps']})
    clock_cps = fontcfg.family_codepoints(fcfg, 'clock')
    a.out.mkdir(parents=True, exist_ok=True)
    for old in a.out.glob('ui_font_*.c'):
        if not old.name.startswith('ui_font_icon_'):
            old.unlink()
    report, decls, table, notes = [], [], [], []

    cjk_names = {}
    for key, c in cfg.get('cjk', {}).items():
        glyphs, missing = pick(faces, c['faces'], cjk_cps, False)
        name = f'ui_font_cjk_{key}'
        line = c['line']
        base = c['base']
        report.append((name,) + lvgl_bitmap_font.write(a.out / f'{name}.c', name, glyphs, line, base))
        decls.append(name)
        cjk_names[key] = name
        if missing:
            notes.append(f'{name}: {len(missing)} CJK characters missing')
        if a.cjk_base:
            base_cps = sorted({c for r in fcfg['range']
                               if r['enabled'] and r['cjk'] and not r['flash_only']
                               for c in r['cps']})
            glyphs, _ = pick(faces, c['faces'], base_cps, False)
            report.append((name + '_base',) + lvgl_bitmap_font.write(
                a.out / f'{name}_base.c', name + '_base', glyphs, line, base))

    shared = {}  # the bold styles have the regular ones' metrics, some styles all of another's
    for style in STYLES:
        t = dens['type'][style]
        s = cfg['style'][style]
        cps = clock_cps if style == 'display' else main_cps
        glyphs, missing = pick(faces, s['faces'], cps, s.get('embolden', False))
        base = baseline(glyphs, t['line'], s.get('base'))
        fb = cjk_names.get(str(s['cjk'])) if 'cjk' in s else None
        name = f'ui_font_{c_ident(style)}'
        report.append((name,) + lvgl_bitmap_font.write(a.out / f'{name}.c', name, glyphs, t['line'],
                                                        base, fb, shared=shared))
        decls.append(name)
        table.append((style, name, t['size'], t['line']))
        if missing:
            notes.append(f'{name}: missing ' + ''.join(chr(c) for c in missing))
        over = overflow(glyphs, t['line'], base)
        if over and a.report:
            notes.append(f'{name}: {len(over)} glyphs leave the {t["line"]} px line, e.g. ' +
                         ' '.join(f'{chr(c)}+{u}/-{d}' for c, u, d in over[:12]))

    terminal = faces.get('terminal')
    name = 'ui_font_terminal'
    if any(g.adv != 5 for g in terminal.glyphs.values()) or terminal.pixel_size != 8:
        sys.exit('Terminal requires a 5x8 fixed-width font')
    report.append((name,) + lvgl_bitmap_font.write(a.out / f'{name}.c', name, terminal.glyphs,
                                                   terminal.pixel_size, terminal.descent))
    decls.append(name)

    h = ['/* Generated by tools/fonts/build_pixel_fonts.py; do not edit. */', '#pragma once', '',
         '#include "lvgl.h"', '']
    h += [f'extern const lv_font_t {d};' for d in decls]
    h += [f'extern const lv_font_t ui_font_icon_{k};' for k in ICON_SIZES]
    h += ['', f'#define UI_FONTS_DENSITY "{a.density}"', '']
    for key in ICON_SIZES:
        h.append(f'#define UI_FONT_ICON_{key.upper()} (&ui_font_icon_{key})')
    for style, name, size, line in table:
        h.append(f'#define UI_FONT_{c_ident(style).upper()} (&{name}) /* {size}/{line} */')
    h.append('#define UI_FONT_SMALL (&ui_font_terminal) /* 8/8 */')
    (a.out / 'ui_fonts.h').write_text('\n'.join(h) + '\n')
    lines = [f'{n:28} {g:6} glyphs {b:9} bitmap bytes {t:9} bytes' for n, g, b, t in report]
    lines.append(f'{"total":28} {sum(r[1] for r in report):6} glyphs '
                 f'{sum(r[2] for r in report):9} bitmap bytes {sum(r[3] for r in report):9} bytes')
    (a.out / 'fonts.txt').write_text('\n'.join(lines + notes) + '\n')
    if a.report:
        print('\n'.join(lines + notes))


if __name__ == '__main__':
    main()
