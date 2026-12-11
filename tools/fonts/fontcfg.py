# SPDX-License-Identifier: MIT
"""Reads tools/fonts/fonts.toml, sources.toml and pixel.toml (shared by the font tools)."""

import tomllib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ASSETS = ROOT / 'assets/fonts'
PIXEL = ASSETS / 'pixel'


def load(path):
    with open(path, 'rb') as f:
        return tomllib.load(f)


def named_set(name):
    """Codepoints of a named set, computed from Python's codecs."""
    def rows(codec, first, last):
        out = []
        for r in range(first, last + 1):
            for c in range(0xA1, 0xFF):
                try:
                    out.append(ord(bytes([r, c]).decode(codec)))
                except UnicodeDecodeError:
                    pass
        return out
    if name == 'jisx0208-level1':
        return rows('euc_jp', 0xB0, 0xCF)
    if name == 'ksx1001-hangul':
        return rows('euc_kr', 0xB0, 0xC8)
    raise ValueError(f'unknown codepoint set {name}')


def parse_codepoints(spec):
    if not spec.startswith('0x'):
        return named_set(spec)
    out = []
    for part in spec.split(','):
        part = part.strip()
        if '-' in part:
            a, b = (int(x, 16) for x in part.split('-'))
            out.extend(range(a, b + 1))
        else:
            out.append(int(part, 16))
    return out


def config(path=HERE / 'fonts.toml', ram_boot=False):
    """The ranges with their codepoints; ram_boot leaves the flash_only ones out (disabled)."""
    cfg = load(path)
    for r in cfg['range']:
        r['cps'] = parse_codepoints(r['codepoints'])
        r.setdefault('cjk', False)
        r.setdefault('flash_only', False)
        if ram_boot and r['flash_only']:
            r['enabled'] = False
    return cfg


def family_codepoints(cfg, family):
    if family == 'clock':
        return sorted({ord(c) for c in cfg['clock_symbols']})
    cps = set()
    for r in cfg['range']:
        if r['enabled'] and r['family'] == family:
            cps.update(r['cps'])
    return sorted(cps)


def sources(path=HERE / 'sources.toml'):
    return load(path)


def instance_files(name):
    """The assets/fonts files of an instance, in order (one, or the parts of a split one)."""
    one = ASSETS / f'{name}.ttf'
    if one.exists():
        return [one]
    return sorted(ASSETS.glob(f'{name}-[0-9].ttf'))


def pixel(path=HERE / 'pixel.toml'):
    return load(path)


def pixel_files(name):
    """The assets/fonts/pixel BDF files of a name, in order (one, or the parts of a split one)."""
    one = PIXEL / f'{name}.bdf'
    if one.exists():
        return [one]
    return sorted(PIXEL.glob(f'{name}-[0-9].bdf'))
