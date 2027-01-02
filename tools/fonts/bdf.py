# SPDX-License-Identifier: MIT
"""Reads BDF bitmap fonts into glyph bitmaps, and cuts BDF files down to a set of characters.

A glyph is (advance, x offset, y offset, rows): rows are lists of 0/1 from the top, the offsets
place the bottom-left of the bitmap relative to the pen position on the baseline, as in BDF's
BBX. Empty rows and columns are trimmed.
"""

from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class Glyph:
    adv: int
    x: int
    y: int
    rows: list

    @property
    def w(self):
        return len(self.rows[0]) if self.rows else 0

    @property
    def h(self):
        return len(self.rows)


@dataclass
class Font:
    ascent: int = 0
    descent: int = 0
    pixel_size: int = 0
    props: dict = field(default_factory=dict)
    glyphs: dict = field(default_factory=dict)


def trim(g):
    rows = g.rows
    while rows and not any(rows[-1]):
        rows = rows[:-1]
        g.y += 1
    while rows and not any(rows[0]):
        rows = rows[1:]
    if not rows:
        return Glyph(g.adv, 0, 0, [])
    left = min(next(i for i, v in enumerate(r) if v) for r in rows if any(r))
    right = max(len(r) - next(i for i, v in enumerate(r[::-1]) if v) for r in rows if any(r))
    return Glyph(g.adv, g.x + left, g.y, [r[left:right] for r in rows])


def read_bdf(path):
    f = Font()
    lines = Path(path).read_text(encoding='latin-1').splitlines()
    i = 0
    in_props = False
    while i < len(lines):
        parts = lines[i].split(None, 1)
        i += 1
        if not parts:
            continue
        key, rest = parts[0], (parts[1] if len(parts) > 1 else '')
        if key == 'STARTPROPERTIES':
            in_props = True
        elif key == 'ENDPROPERTIES':
            in_props = False
        elif in_props:
            f.props[key] = rest.strip().strip('"')
        elif key == 'STARTCHAR':
            enc, adv, bbx, bitmap = None, 0, (0, 0, 0, 0), []
            while True:
                p = lines[i].split()
                i += 1
                if p[0] == 'ENCODING':
                    enc = int(p[1])
                elif p[0] == 'DWIDTH':
                    adv = int(p[1])
                elif p[0] == 'BBX':
                    bbx = tuple(int(v) for v in p[1:5])
                elif p[0] == 'BITMAP':
                    w, h, x, y = bbx
                    for _ in range(h):
                        v = int(lines[i].strip() or '0', 16)
                        nbits = len(lines[i].strip()) * 4
                        i += 1
                        bitmap.append([(v >> (nbits - 1 - k)) & 1 for k in range(w)])
                elif p[0] == 'ENDCHAR':
                    break
            if enc is not None and enc >= 0:
                w, h, x, y = bbx
                f.glyphs[enc] = trim(Glyph(adv, x, y, bitmap))
    f.ascent = int(f.props.get('FONT_ASCENT', 0))
    f.descent = int(f.props.get('FONT_DESCENT', 0))
    f.pixel_size = int(f.props.get('PIXEL_SIZE', f.ascent + f.descent))
    return f


def merge(*fonts):
    """The first font's glyphs, then those of the others it lacks."""
    out = Font(fonts[0].ascent, fonts[0].descent, fonts[0].pixel_size, dict(fonts[0].props), {})
    for fnt in fonts:
        for cp, g in fnt.glyphs.items():
            out.glyphs.setdefault(cp, g)
    return out


def embolden(font):
    """A one-pixel emboldening: each row ORed with itself shifted right, one pixel wider. A blank
    column between two parts (the dots of an ellipsis, the bar of a Yeru) would fill up, so it is
    doubled first."""
    out = Font(font.ascent, font.descent, font.pixel_size, dict(font.props), {})
    for cp, g in font.glyphs.items():
        width = len(g.rows[0]) if g.rows else 0
        ink = [any(r[k] for r in g.rows) for k in range(width)]
        cols = [k for k in range(width)
                for _ in range(2 if 0 < k < width - 1 and not ink[k] and ink[k - 1] and ink[k + 1]
                               else 1)]
        rows = [[r[k] for k in cols] for r in g.rows]
        rows = [[a | b for a, b in zip(r + [0], [0] + r)] for r in rows]
        out.glyphs[cp] = Glyph(g.adv + (len(cols) - width + 1 if g.rows else 0), g.x, g.y, rows)
    return out


def subset_text(text, keep):
    """A BDF's header lines and the glyph blocks whose ENCODING is in keep, copied unchanged."""
    lines = text.splitlines()
    first = next(i for i, ln in enumerate(lines) if ln.startswith('STARTCHAR'))
    header = [ln for ln in lines[:first] if not ln.startswith('CHARS ')]
    blocks, i = [], first
    while i < len(lines):
        if not lines[i].startswith('STARTCHAR'):
            i += 1
            continue
        j = i
        while not lines[j].startswith('ENDCHAR'):
            j += 1
        block = lines[i:j + 1]
        enc = next(int(ln.split()[1]) for ln in block if ln.startswith('ENCODING'))
        if enc in keep:
            blocks.append((enc, block))
        i = j + 1
    return header, blocks


def write_text(path, header, blocks, comment=None):
    out = [header[0]] + ([f'COMMENT {comment}'] if comment else []) + header[1:]
    out.append(f'CHARS {len(blocks)}')
    for _, block in blocks:
        out += block
    out.append('ENDFONT')
    Path(path).write_text('\n'.join(out) + '\n', encoding='latin-1')
