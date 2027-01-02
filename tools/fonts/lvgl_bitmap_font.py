# SPDX-License-Identifier: MIT
"""Writes bitmap glyphs (tools/fonts/bdf.py Glyph) as an LVGL font in C, 1 bit per pixel or 4.

The layout is lv_font_conv's (lv_font_fmt_txt, plain bitmaps packed continuously, MSB first,
no kerning). At 1 bit, LVGL draws each pixel either fully in the text colour or not at all; at 4 a
pixel is an opacity from 0 to 15.
"""

TINY_RUN = 8


def _cmaps(cps):
    """Splits sorted codepoints into FORMAT0_TINY runs and SPARSE_TINY lists (span < 65536)."""
    runs, i = [], 0
    while i < len(cps):
        j = i
        while j + 1 < len(cps) and cps[j + 1] == cps[j] + 1:
            j += 1
        runs.append(cps[i:j + 1])
        i = j + 1
    out, sparse = [], []

    def flush():
        if sparse:
            out.append(('sparse', list(sparse)))
            sparse.clear()

    for r in runs:
        if len(r) >= TINY_RUN:
            flush()
            out.append(('range', r))
        else:
            for c in r:
                if sparse and c - sparse[0] > 0xFFFF:
                    flush()
                sparse.append(c)
    flush()
    return out


def _pack(rows, bpp):
    bits = [v >> k & 1 for r in rows for v in r for k in range(bpp - 1, -1, -1)]
    out = []
    for k in range(0, len(bits), 8):
        chunk = bits[k:k + 8] + [0] * (8 - len(bits[k:k + 8]))
        v = 0
        for b in chunk:
            v = (v << 1) | b
        out.append(v)
    return out


def _char(cp):
    if cp < 0x20 or cp in (0x22, 0x5C) or 0xD800 <= cp <= 0xDFFF or cp >= 0xE000 and cp < 0xF900:
        return f'U+{cp:04X}'
    return f'U+{cp:04X} "{chr(cp)}"'


def _table(kind, ctype, name, body, shared):
    """A table's definition, or the declaration of the same one in an earlier font of SHARED
    ({table: its symbol}): (C, its symbol, whether it is new)."""
    if shared is None:
        return f'static const {ctype} {kind}[] = {{\n{body}\n}};', kind, True
    known = shared.get((kind, body))
    if known:
        return f'extern const {ctype} {known}[];', known, False
    shared[kind, body] = symbol = f'{name}_{kind}'
    declared = f'extern const {ctype} {symbol}[];\n'
    return f'{declared}const {ctype} {symbol}[] = {{\n{body}\n}};', symbol, True


def write(path, name, glyphs, line, base, fallback=None, comment='', shared=None, bpp=1,
          same=None):
    """glyphs: {codepoint: Glyph}. SHARED: one dictionary for all fonts linked together, which then
    have equal tables once. SAME: {codepoint: the one in glyphs that it is drawn as}. Returns (glyph count, bitmap bytes, total const bytes)."""
    cps = sorted(glyphs)
    bitmap, dsc, offset = [], [], 0
    for cp in cps:
        g = glyphs[cp]
        if g.adv * 16 > 0xFFF or g.w > 0xFF or g.h > 0xFF:
            raise ValueError(f'{name}: glyph U+{cp:04X} too large')
        packed = _pack(g.rows, bpp) if g.rows else []
        dsc.append((offset, g.adv * 16, g.w, g.h, g.x, g.y, cp))
        bitmap.append((cp, packed))
        offset += len(packed)
    flat = []
    lines = []
    for cp, packed in bitmap:
        lines.append(f'    /* {_char(cp)} */')
        if packed:
            for k in range(0, len(packed), 16):
                lines.append('    ' + ', '.join(f'0x{v:02x}' for v in packed[k:k + 16]) + ',')
        flat += packed
    lists, cmap_src = [], []
    groups = [(1, cps)]
    for cp in sorted(same or {}):
        gid = 1 + cps.index(same[cp])
        start, run = groups[-1]
        if len(groups) > 1 and gid == start + len(run):
            run.append(cp)
        else:
            groups.append((gid, [cp]))
    maps = []
    for gid, run in groups:
        for kind, group in _cmaps(run):
            maps.append((gid, kind, group))
            gid += len(group)
    for n, (gid, kind, group) in enumerate(maps):
        start = group[0]
        if kind == 'range':
            cmap_src.append(f'    {{.range_start = {start}, .range_length = {len(group)}, '
                            f'.glyph_id_start = {gid}, .unicode_list = NULL, .glyph_id_ofs_list = '
                            'NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},')
        else:
            body = ', '.join(f'0x{c - start:x}' for c in group)
            lists.append(f'static const uint16_t unicode_list_{n}[] = {{{body}}};')
            cmap_src.append(f'    {{.range_start = {start}, .range_length = '
                            f'{group[-1] - start + 1}, .glyph_id_start = {gid}, .unicode_list = '
                            f'unicode_list_{n}, .glyph_id_ofs_list = NULL, .list_length = '
                            f'{len(group)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY}},')
    dsc_src = ['    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},']
    for idx, adv, w, h, x, y, cp in dsc:
        dsc_src.append(f'    {{.bitmap_index = {idx}, .adv_w = {adv}, .box_w = {w}, .box_h = {h}, '
                       f'.ofs_x = {x}, .ofs_y = {y}}}, /* U+{cp:04X} */')
    fb = f'extern const lv_font_t {fallback};\n\n' if fallback else ''
    bitmap_c, bitmap_name, bitmap_new = _table(
        'glyph_bitmap', 'LV_ATTRIBUTE_LARGE_CONST uint8_t', name, '\n'.join(lines), shared)
    dsc_c, dsc_name, dsc_new = _table(
        'glyph_dsc', 'lv_font_fmt_txt_glyph_dsc_t', name, '\n'.join(dsc_src), shared)
    text = f'''/* Generated by tools/fonts; do not edit. {comment} */
/* {name}: {len(cps)} glyphs, {bpp} bpp, line {line}, baseline {base} */
#include "lvgl.h"

{bitmap_c}

{dsc_c}

{chr(10).join(lists)}

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
{chr(10).join(cmap_src)}
}};

static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = {bitmap_name},
    .glyph_dsc = {dsc_name},
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = {len(cmap_src)},
    .bpp = {bpp},
    .kern_classes = 0,
    .bitmap_format = 0,
}};

{fb}const lv_font_t {name} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {line},
    .base_line = {base},
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = -1,
    .underline_thickness = 1,
    .dsc = &font_dsc,
    .fallback = {'&' + fallback if fallback else 'NULL'},
    .user_data = NULL,
}};
'''
    with open(path, 'w') as f:
        f.write(text)
    cmap_bytes = sum(2 * len(g) for _, k, g in maps if k == 'sparse') + 16 * len(cmap_src)
    size = len(flat) if bitmap_new else 0
    return len(cps), size, size + (8 * (len(cps) + 1) if dsc_new else 0) + cmap_bytes
