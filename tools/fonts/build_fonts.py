#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Converts FW89's fonts to LVGL C sources for one density (doc/ui/tokens.json).

  tools/fonts/build_fonts.py --density compact|regular --icons ICONS.ttf --large FILE \
                                              --out DIR [--ram-boot]

Writes into DIR, with lv_font_conv (tools/fonts/node_modules, MIT):
  ui_font_<style>.c   one font per type style in the tokens (caption, captionStrong, body,
                      bodyStrong, title, headline, display): the enabled non-CJK ranges of
                      tools/fonts/fonts.toml at the style's size and weight, 4 bpp; display
                      (the clock) holds only clock_symbols from the condensed face
  ui_font_cjk_<n>.c   the CJK fallback at n px (cjk_bpp), one per size the cjk_styles use; the
                      style font names it as its LVGL fallback
  ui_font_icon_<n>.c  the icons (tools/ui/gen_icons.py) at each token icon size; at the hero size
                      those of FILE (tools/ui/large_icons.py)
  ui_fonts.h          declarations, and the type styles as a table
  fonts.txt           glyph counts and bitmap bytes per font
--ram-boot leaves fonts.toml's flash_only ranges out (kana, kanji, Hangul): a RAM-boot payload
holds its fonts in SDRAM. The CJK fallback fonts then hold only the arrows.

  tools/fonts/build_fonts.py --density compact|regular --cost --out SCRATCH

  tools/fonts/build_fonts.py --density compact|regular --source

prints where the density's fonts come from (its fontSource in doc/ui/tokens.json): "noto" (this
tool) or "pixel" (tools/fonts/build_pixel_fonts.py and tools/ui/gen_pixel_icons.py, which the
build runs instead, D35).

--cost prints the flash cost of each enabled range instead: the range converted alone, as the build
converts it (sizes, bpp, compression), in lv_font_conv's binary format (bitmaps, glyph table and
character map), summed over every font that holds it.
The vertical metrics are set to the tokens: line_height is the style's line, and the baseline
sits where a browser puts it (half the leading above the ascent), so text lines up with the
mockups. Icons are as tall as their size, with the baseline at the bottom.
"""

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

from fontTools.ttLib import TTFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ui'))
import fontcfg  # noqa: E402
from large_icons import codepoints  # noqa: E402

LV_FONT_CONV = fontcfg.HERE / 'node_modules/.bin/lv_font_conv'
STYLES = ['caption', 'captionStrong', 'body', 'bodyStrong', 'title', 'headline', 'display']
SMALL = (10, 12)  # size and line of the log font
ICON_SIZES = ['status', 'inline', 'list', 'menu', 'hero']
FAMILY_FILES = {'sans': 'sans', 'hebrew': 'hebrew', 'arabic': 'arabic', 'jp': 'jp', 'kr': 'kr'}


def c_ident(style):
    return re.sub(r'([A-Z])', lambda m: '_' + m.group(1).lower(), style)


def ranges(cps):
    cps = sorted(set(cps))
    out, i = [], 0
    while i < len(cps):
        j = i
        while j + 1 < len(cps) and cps[j + 1] == cps[j] + 1:
            j += 1
        out.append(f'0x{cps[i]:X}' if i == j else f'0x{cps[i]:X}-0x{cps[j]:X}')
        i = j + 1
    return out


class Sources:
    def __init__(self):
        self.cmaps = {}

    def cmap(self, path):
        if path not in self.cmaps:
            self.cmaps[path] = set(TTFont(path).getBestCmap())
        return self.cmaps[path]

    def args(self, instance, cps):
        """--font/-r arguments taking cps from an instance's files (all parts of a split one)."""
        files = fontcfg.instance_files(instance)
        if not files:
            sys.exit(f'build_fonts: no assets/fonts/{instance}*.ttf; run tools/fonts/subset.py')
        out, left = [], set(cps)
        for f in files:
            mine = left & self.cmap(f)
            if mine:
                out += ['--font', str(f)] + [x for r in ranges(mine) for x in ('-r', r)]
                left -= mine
        return out


def browser_baseline(size, line, upem, asc, desc):
    """base_line (from the bottom of the line) where Chromium puts the baseline."""
    a = round(asc * size / upem)
    d = round(-desc * size / upem)
    top = (line - (a + d)) // 2 + a
    return line - top


def convert(name, args, size, bpp, out, line=None, base=None, fallback=None, compress=False):
    path = out / f'{name}.c'
    cmd = [str(LV_FONT_CONV), '--size', str(size), '--bpp', str(bpp), '--format', 'lvgl',
           '--lv-include', 'lvgl.h', '--lv-font-name', name, '-o', str(path)] + args
    if not compress:
        cmd.append('--no-compress')
    if fallback:
        cmd += ['--lv-fallback', fallback]
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
    text = path.read_text()
    if line is not None:
        text = re.sub(r'\.line_height = \d+,', f'.line_height = {line},', text)
        text = re.sub(r'\.base_line = -?\d+,', f'.base_line = {base},', text)
    # lv_font_conv's header comment holds absolute paths; keep the output the same everywhere.
    text = re.sub(r' \* Opts: .*\n', ' * Opts: see tools/fonts/build_fonts.py\n', text)
    path.write_text(text)
    glyphs = text.count('.adv_w')
    m = re.search(r'glyph_bitmap\[\] = \{(.*?)\};', text, re.S)
    nbytes = len(re.findall(r'0x[0-9a-f]{2}', m.group(1))) if m else 0
    return glyphs, nbytes


def cost(dens, cfg, out):
    src = Sources()
    out.mkdir(parents=True, exist_ok=True)
    cjk_sizes = sorted({dens['type'][s].get('cjkSize', dens['type'][s]['size'])
                        for s in cfg['cjk_styles']})
    total = 0
    print(f'{"range":16} {"glyphs":>7} {"bytes":>9}  fonts')
    for r in cfg['range']:
        if not r['enabled']:
            continue
        if r['cjk']:
            jobs = [(n, 'regular', cfg['cjk_bpp'], True) for n in cjk_sizes]
        else:
            jobs = [(dens['type'][st]['size'], 'semibold' if dens['type'][st]['weight'] >= 600
                     else 'regular', cfg['bpp'], False) for st in STYLES if st != 'display']
        glyphs, size = 0, 0
        for n, weight, bpp, compress in jobs:
            args = src.args(f'{r["family"]}-{weight}', r['cps'])
            if not args:
                continue
            path = out / f'{r["name"]}-{n}-{weight}.bin'
            cmd = [str(LV_FONT_CONV), '--size', str(n), '--bpp', str(bpp), '--format', 'bin',
                   '-o', str(path)] + args + ([] if compress else ['--no-compress'])
            if r['cjk']:
                cmd.append('--no-kerning')
            subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
            size += path.stat().st_size
            glyphs = max(glyphs, sum(1 for c in r['cps'] if any(
                c in src.cmap(f) for f in fontcfg.instance_files(f'{r["family"]}-{weight}'))))
        total += size
        print(f'{r["name"]:16} {glyphs:7} {size:9}  {len(jobs)}')
    print(f'{"total":16} {"":7} {total:9}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--density', required=True, choices=['compact', 'regular'])
    p.add_argument('--tokens', type=Path, default=fontcfg.ROOT / 'doc/ui/tokens.json')
    p.add_argument('--config', type=Path, default=fontcfg.HERE / 'fonts.toml')
    p.add_argument('--icons', type=Path, help='icons.ttf from tools/ui/gen_icons.py')
    p.add_argument('--large', type=Path, help='the hero icons, from tools/ui/large_icons.py')
    p.add_argument('--out', type=Path)
    p.add_argument('--list', action='store_true', help='print the C files and stop')
    p.add_argument('--cost', action='store_true', help='print the flash cost per range and stop')
    p.add_argument('--source', action='store_true', help='print the density\'s font source and stop')
    p.add_argument('--ram-boot', action='store_true', help='leave the flash_only ranges out')
    p.add_argument('--cjk-base', action='store_true',
                   help='also write ui_font_cjk_<n>_base.c: the CJK fallback without the '
                        'flash_only ranges, the image\'s part when the cjkfont package has the '
                        'rest (D131)')
    a = p.parse_args()
    tok = json.loads(a.tokens.read_text())
    dens = tok['density'][a.density]
    cfg = fontcfg.config(a.config, a.ram_boot)
    if a.source:
        if dens['fontSource'] == 'pixel' and dens['iconSource'] != 'pixel':
            p.error('pixel fonts go with pixel icons (the build makes both or neither)')
        print(dens['fontSource'])
        return
    if dens['fontSource'] != 'noto':
        p.error(f'the {a.density} density uses {dens["fontSource"]} fonts; '
                'see tools/fonts/build_pixel_fonts.py')
    if a.list:
        cjk = any(r['enabled'] and r['cjk'] for r in cfg['range'])
        sizes = sorted({dens['type'][s].get('cjkSize', dens['type'][s]['size'])
                        for s in cfg['cjk_styles']}) if cjk else []
        names = [f'ui_font_cjk_{n}' for n in sizes] + [f'ui_font_{c_ident(s)}' for s in STYLES]
        names.append('ui_font_small')
        names += [f'ui_font_icon_{k}' for k in ICON_SIZES]
        print(';'.join(f'{n}.c' for n in names))
        return
    if a.cost:
        if not a.out:
            p.error('--cost needs --out')
        cost(dens, cfg, a.out)
        return
    if not a.icons or not a.large or not a.out:
        p.error('--icons, --large and --out are required')
    src = Sources()
    a.out.mkdir(parents=True, exist_ok=True)
    for old in a.out.glob('ui_font_*.c'):
        if not old.name.startswith('ui_font_icon_app_'):  # tools/ui/gen_app_icons.py's
            old.unlink()

    ref = TTFont(fontcfg.instance_files('sans-regular')[0])
    upem, asc, desc = ref['head'].unitsPerEm, ref['OS/2'].sTypoAscender, ref['OS/2'].sTypoDescender
    main_ranges = [r for r in cfg['range'] if r['enabled'] and not r['cjk']]
    cjk_ranges = [r for r in cfg['range'] if r['enabled'] and r['cjk']]

    cjk_sizes = sorted({dens['type'][s].get('cjkSize', dens['type'][s]['size'])
                        for s in cfg['cjk_styles']}) if cjk_ranges else []
    report, decls, table = [], [], []
    for n in cjk_sizes:
        args = []
        for fam in sorted({r['family'] for r in cjk_ranges}):
            cps = [c for r in cjk_ranges if r['family'] == fam for c in r['cps']]
            args += src.args(f'{fam}-regular', cps)
        name = f'ui_font_cjk_{n}'
        g, b = convert(name, args + ['--no-kerning'], n, cfg['cjk_bpp'], a.out, compress=True)
        report.append((name, g, b))
        decls.append(name)
        if a.cjk_base:
            args = []
            for fam in sorted({r['family'] for r in cjk_ranges if not r['flash_only']}):
                cps = [c for r in cjk_ranges if r['family'] == fam and not r['flash_only']
                       for c in r['cps']]
                args += src.args(f'{fam}-regular', cps)
            g, b = convert(name + '_base', args + ['--no-kerning'], n, cfg['cjk_bpp'], a.out,
                           compress=True)
            report.append((name + '_base', g, b))

    for style in STYLES:
        t = dens['type'][style]
        weight = 'semibold' if t['weight'] >= 600 else 'regular'
        if style == 'display':
            args = src.args('sans-condensed-semibold', fontcfg.family_codepoints(cfg, 'clock'))
        else:
            args = []
            for fam in dict.fromkeys(r['family'] for r in main_ranges):
                cps = [c for r in main_ranges if r['family'] == fam for c in r['cps']]
                args += src.args(f'{fam}-{weight}', cps)
        fb = None
        if style in cfg['cjk_styles'] and cjk_sizes:
            fb = f'ui_font_cjk_{t.get("cjkSize", t["size"])}'
        name = f'ui_font_{c_ident(style)}'
        base = browser_baseline(t['size'], t['line'], upem, asc, desc)
        g, b = convert(name, args, t['size'], cfg['bpp'], a.out, t['line'], base, fb)
        report.append((name, g, b))
        decls.append(name)
        table.append((style, name, t['size'], t['line']))

    # Logs (UI_T_SMALL): other characters come from the caption (ui/theme/theme.c).
    size, line = SMALL
    cps = [*range(0x20, 0x7F), *range(0x410, 0x450), 0x401, 0x451]
    g, b = convert('ui_font_small', src.args('sans-regular', cps), size, cfg['bpp'], a.out, line,
                   browser_baseline(size, line, upem, asc, desc))
    report.append(('ui_font_small', g, b))
    decls.append('ui_font_small')

    for key in ICON_SIZES:
        n = dens['icon'][key]
        name = f'ui_font_icon_{key}'
        want = ','.join(ranges(codepoints(a.large))) if key == 'hero' else '0xE000-0xE1FF'
        g, b = convert(name, ['--font', str(a.icons), '-r', want, '--no-kerning'], n, cfg['bpp'],
                       a.out, n, 0)
        report.append((name, g, b))
        decls.append(name)

    h = ['/* Generated by tools/fonts/build_fonts.py from doc/ui/tokens.json and '
         'tools/fonts/fonts.toml. */', '#pragma once', '', '#include "lvgl.h"', '']
    h += [f'extern const lv_font_t {d};' for d in decls]
    h += ['', f'#define UI_FONTS_DENSITY "{a.density}"', '']
    for key in ICON_SIZES:
        h.append(f'#define UI_FONT_ICON_{key.upper()} (&ui_font_icon_{key})')
    for style, name, size, line in table:
        h.append(f'#define UI_FONT_{c_ident(style).upper()} (&{name}) /* {size}/{line} */')
    h.append(f'#define UI_FONT_SMALL (&ui_font_small) /* {SMALL[0]}/{SMALL[1]} */')
    (a.out / 'ui_fonts.h').write_text('\n'.join(h) + '\n')
    lines = [f'{n:28} {g:6} glyphs {b:9} bitmap bytes' for n, g, b in report]
    lines.append(f'{"total":28} {sum(r[1] for r in report):6} glyphs '
                 f'{sum(r[2] for r in report):9} bitmap bytes')
    (a.out / 'fonts.txt').write_text('\n'.join(lines) + '\n')


if __name__ == '__main__':
    main()
