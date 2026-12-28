#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The icon packs built into FW89 (doc/ui/icon-packs.md), from assets/icons/packs/packs.toml.

  icon_packs.py --vendor SET DIR    copies the set's pictures that packs.toml names from its unpacked
                                    package into assets/icons/packs/SET/svg
  icon_packs.py --render [SET...]   draws them (rsvg-convert, librsvg2-bin) into the sheets
                                    assets/icons/packs/SET/PIXELS.png, which are committed: the build
                                    needs no SVG renderer, and every machine makes the same packs
  icon_packs.py --check             the sheets and the SVGs are those packs.toml asks for
  icon_packs.py --density regular|compact --list
  icon_packs.py --density regular|compact --out DIR    the density's fw89.SET.GROUP.7cicons

A sheet has the set's pictures of one size in rows of COLUMNS, sorted by name (its text "names"):
RGBA for style "colour", else the mask in grey. Needs Pillow and numpy.
"""
import argparse
import io
import json
import shutil
import struct
import subprocess
import sys
import tomllib
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile, ZipInfo

import numpy as np
from PIL import Image
from PIL.PngImagePlugin import PngInfo

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import image_files  # noqa: E402
import large_icons  # noqa: E402
from icon_names import icon_names  # noqa: E402

PACKS = ROOT / 'assets/icons/packs'
CONFIG = PACKS / 'packs.toml'
TYPES = {'apps': 'application_icons', 'system': 'system_icons', 'status': 'statusbar_icons'}
COLUMNS = 16
SS = 8         # supersampling
LEVELS = 16    # of a mask
COLOURS = 64   # of a coloured picture
FILL = 1.12    # a coloured picture grows into its margin by this much at most


def key_of(group, icon):
    if group == 'apps':
        return icon if icon.startswith('menu.') else f'app.org.7cmos.{icon}'
    return f'{group}.{icon}'


def groups(spec):
    return [g for g in TYPES if g in spec]


def sizes(cfg, density, group, icon):
    """A sheet's pictures of the icon; a pack leaves out the hero ones that FW89 doesn't draw."""
    dims = cfg['sizes'][density]
    return dims[group] + ([dims['hero']] if group == 'system' else [])


def sheets(cfg, spec):
    """Pixels -> the sorted names of the set's pictures of that size."""
    out = {}
    for density in cfg['sizes']:
        for group in groups(spec):
            for icon, name in spec[group].items():
                for px in sizes(cfg, density, group, icon):
                    out.setdefault(px, set()).add(name)
    return {px: sorted(names) for px, names in sorted(out.items())}


# --- Drawing ---------------------------------------------------------------------------------

def raster(svg, px):
    data = svg.read_bytes().replace(b'currentColor', b'#000')
    r = subprocess.run(['rsvg-convert', '-w', str(px), '-h', str(px)], input=data,
                       stdout=subprocess.PIPE, check=True)
    return np.asarray(Image.open(io.BytesIO(r.stdout)).convert('RGBA'), dtype=np.float64) / 255


def extent(alpha):
    ys, xs = np.nonzero(alpha > 0.02)
    return xs.min(), ys.min(), xs.max() + 1, ys.max() + 1


def shrink(big, px):
    """Area averages, with the colours weighted by their alpha."""
    p = big.copy()
    p[..., :3] *= p[..., 3:]
    p = p.reshape(px, SS, px, SS, 4).mean(axis=(1, 3))
    p[..., :3] /= np.maximum(p[..., 3:], 1e-9)
    return p


def placed(img, box, px, dx, dy):
    """IMG's part BOX in the middle of px * SS pixels, moved by (dx, dy); None if it doesn't fit."""
    x0, y0, x1, y1 = box
    n = px * SS
    x, y = (n - (x1 - x0)) // 2 + dx, (n - (y1 - y0)) // 2 + dy
    if x < 0 or y < 0 or x + x1 - x0 > n or y + y1 - y0 > n:
        return None
    out = np.zeros((n, n, 4))
    out[y:y + y1 - y0, x:x + x1 - x0] = img[y0:y1, x0:x1]
    return out


def draw_colour(svg, px):
    n = px * SS
    box = extent(raster(svg, n)[..., 3])
    grow = min(FILL, n / max(box[2] - box[0], box[3] - box[1]))
    img = raster(svg, int(n * grow))
    x0, y0, x1, y1 = extent(img[..., 3])
    return shrink(placed(img, (x0, y0, min(x1, x0 + n), min(y1, y0 + n)), px, 0, 0), px)


def draw_line(svg, px):
    """The scale and the part of a pixel to move by that leave the least grey."""
    best = None
    for margin in (0, 1, 2):
        img = raster(svg, round(px * SS * 24 / (24 - margin)))
        box = extent(img[..., 3])
        for dy in range(-SS // 2, SS // 2):
            for dx in range(-SS // 2, SS // 2):
                big = placed(img, box, px, dx, dy)
                if big is None:
                    continue
                small = big[..., 3].reshape(px, SS, px, SS).mean(axis=(1, 3))
                grey = (small * (1 - small)).sum() / small.sum() + 0.002 * (abs(dx) + abs(dy))
                if best is None or grey < best[0]:
                    best = grey, small
    return mask(best[1])


def squeeze(a, want):
    """Drops rows until WANT are left, those most like a neighbour first."""
    while a.shape[0] > want:
        diff = (a[1:] != a[:-1]).sum(axis=1)
        middle = np.abs(np.arange(len(diff)) - (len(diff) - 1) / 2)
        a = np.delete(a, np.lexsort((middle, diff))[0], axis=0)
    return a


def draw_pixel(svg, px):
    """Every stroke of the set is 2 of its 24 units wide, on odd or even units: each second unit
    makes it one pixel, each unit two, and every even unit twice three."""
    a = raster(svg, 24)[..., 3] > 0.5
    x0, y0, x1, y1 = extent(a)
    if px >= 36:
        unit = np.sort(np.concatenate([np.arange(24), np.arange(0, 24, 2)]))
    elif px >= 20:
        unit = np.arange(24)
    else:
        unit = None
    if unit is not None:
        a = a[np.ix_(unit, unit)]
    else:
        # The half that keeps more of the picture.
        a = max((a[oy::2, ox::2] for oy in (0, 1) for ox in (0, 1)), key=np.sum)
    x0, y0, x1, y1 = extent(a)
    a = squeeze(squeeze(a[y0:y1, x0:x1], px).T, px).T
    out = np.zeros((px, px))
    y, x = (px - a.shape[0]) // 2, (px - a.shape[1]) // 2
    out[y:y + a.shape[0], x:x + a.shape[1]] = a
    return mask(out)


def mask(alpha):
    return np.dstack([np.zeros((*alpha.shape, 3)), alpha])


DRAW = {'colour': draw_colour, 'line': draw_line, 'pixel': draw_pixel}


def render(cfg, ident):
    spec = cfg['set'][ident]
    for px, names in sheets(cfg, spec).items():
        with ThreadPoolExecutor(4) as pool:
            pictures = list(pool.map(
                lambda name: DRAW[spec['style']](PACKS / ident / 'svg' / f'{name}.svg', px), names))
        rows = -(-len(names) // COLUMNS)
        sheet = np.zeros((rows * px, COLUMNS * px, 4))
        for i, picture in enumerate(pictures):
            y, x = i // COLUMNS * px, i % COLUMNS * px
            sheet[y:y + px, x:x + px] = picture
        img = Image.fromarray((sheet * 255).round().astype(np.uint8))
        if spec['style'] != 'colour':
            img = img.getchannel('A')
        info = PngInfo()
        info.add_text('names', ' '.join(names))
        img.save(PACKS / ident / f'{px}.png', optimize=True, pnginfo=info)
        print(f'{ident}: {len(names)} pictures of {px} pixels')


# --- The packs -------------------------------------------------------------------------------

def cut(cfg, ident):
    """(name, pixels) -> the picture, from the sheets."""
    out = {}
    for px, names in sheets(cfg, cfg['set'][ident]).items():
        with Image.open(PACKS / ident / f'{px}.png') as f:
            sheet, drawn = f.copy(), f.info.get('names')
        want = 'RGBA' if cfg['set'][ident]['style'] == 'colour' else 'L'
        rows = -(-len(names) // COLUMNS)
        if drawn != ' '.join(names) or sheet.mode != want or \
                sheet.size != (COLUMNS * px, rows * px):
            sys.exit(f'assets/icons/packs/{ident}/{px}.png has other pictures than packs.toml asks '
                     f'for: run tools/ui/icon_packs.py --render {ident}')
        for i, name in enumerate(names):
            x, y = i % COLUMNS * px, i // COLUMNS * px
            out[name, px] = np.asarray(sheet.crop((x, y, x + px, y + px)))
    return out


def palette_png(index, palette):
    """An indexed PNG of the fewest bits: PALETTE's rows are RGBA."""
    h, w = index.shape
    bits = next(b for b in (1, 2, 4, 8) if len(palette) <= 1 << b)
    padded = np.pad(index, ((0, 0), (0, -w % (8 // bits))))
    rows = np.zeros((h, padded.shape[1] * bits // 8), dtype=np.uint8)
    for i in range(8 // bits):
        rows |= (padded[:, i::8 // bits] << (8 - bits * (i + 1))).astype(np.uint8)
    raw = b''.join(b'\0' + r.tobytes() for r in rows)

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, bits, 3, 0, 0, 0)) +
            chunk(b'PLTE', palette[:, :3].tobytes()) + chunk(b'tRNS', palette[:, 3].tobytes()) +
            chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def encode(picture):
    if picture.ndim == 2:
        level = (picture.astype(np.uint16) * (LEVELS - 1) + 127) // 255
        used, index = np.unique(level, return_inverse=True)
        palette = np.zeros((len(used), 4), dtype=np.uint8)
        palette[:, 3] = used * 255 // (LEVELS - 1)
        return palette_png(index.reshape(picture.shape).astype(np.uint8), palette)
    few = Image.fromarray(picture).quantize(COLOURS, Image.Quantize.FASTOCTREE, kmeans=3)
    colours = np.asarray(few.convert('RGBA')).copy()
    colours[colours[..., 3] == 0] = 0
    palette, index = np.unique(colours.reshape(-1, 4), axis=0, return_inverse=True)
    # The clear ones first: tRNS ends with the last that isn't solid.
    return palette_png(index.reshape(picture.shape[:2]).astype(np.uint8), palette)


def pack(cfg, ident, group, density, pictures, large):
    spec = cfg['set'][ident]
    hero = cfg['sizes'][density]['hero']
    files, paths, resources = {}, {}, {}
    for icon, name in sorted(spec[group].items()):
        for px in sizes(cfg, density, group, icon):
            if group == 'system' and px == hero and icon not in large:
                continue
            data = encode(pictures[name, px])
            if data not in paths:
                paths[data] = f'icons/{len(paths):x}.png'
                files[paths[data]] = data
            resources.setdefault(key_of(group, icon), {})[str(px)] = paths[data]
    manifest = {'schema_version': 1, 'id': f'fw89.{ident}.{group}', 'type': TYPES[group],
                'name': spec['name'], 'version': spec['version'], 'author': spec['author'],
                'license': spec['licence'], 'monochrome': spec['style'] != 'colour',
                'resources': resources}
    out = io.BytesIO()
    with ZipFile(out, 'w') as z:
        # A PNG is deflated already; the manifest shrinks to a tenth.
        text = json.dumps(manifest, separators=(',', ':')).encode()
        for path, data, method in [('manifest.json', text, ZIP_DEFLATED),
                                   *((p, d, ZIP_STORED) for p, d in files.items())]:
            info = ZipInfo(path, (2026, 1, 1, 0, 0, 0))
            info.compress_type = method
            z.writestr(info, data, compresslevel=9)
    return out.getvalue()


def file_names(cfg):
    return [f'fw89.{ident}.{group}.7cicons' for ident, spec in cfg['set'].items()
            for group in groups(spec)]


def build(cfg, density, out):
    outputs = [out / name for name in file_names(cfg)]
    try:
        image_files.check_outputs(outputs, [PACKS])
    except ValueError as e:
        sys.exit(f'icon_packs: {e}')
    large = {name for name, _ in large_icons.used_or_exit()}
    out.mkdir(parents=True, exist_ok=True)
    for ident, spec in cfg['set'].items():
        pictures = cut(cfg, ident)
        for group in groups(spec):
            (out / f'fw89.{ident}.{group}.7cicons').write_bytes(
                pack(cfg, ident, group, density, pictures, large))


# --- The sources -----------------------------------------------------------------------------

def used(cfg, ident):
    spec = cfg['set'][ident]
    return {name for group in groups(spec) for name in spec[group].values()}


def vendor(cfg, ident, package):
    to = PACKS / ident / 'svg'
    to.mkdir(parents=True, exist_ok=True)
    for name in sorted(used(cfg, ident)):
        found = [p for n in (f'{name}.svg', f'{name}_flat.svg') for p in package.rglob(n)]
        if len(found) != 1:
            sys.exit(f'icon_packs: {len(found)} files for {name} in {package}')
        shutil.copyfile(found[0], to / f'{name}.svg')


def check(cfg):
    icons, bad = set(icon_names()), []
    for ident, spec in cfg['set'].items():
        for group in groups(spec):
            bad += [f'packs.toml [set.{ident}.{group}] {i}: not in assets/icons/phosphor/ICONS'
                    for i in spec[group] if group != 'apps' and i not in icons]
        have = {p.stem for p in (PACKS / ident / 'svg').glob('*.svg')}
        bad += [f'{ident}/svg/{n}.svg: missing: run tools/ui/icon_packs.py '
                f'--vendor {ident} DIR, then --render {ident}'
                for n in sorted(used(cfg, ident) - have)]
        bad += [f'{ident}/svg/{n}.svg: no icon uses it' for n in sorted(have - used(cfg, ident))]
        have = {p.name for p in (PACKS / ident).glob('*.png')}
        bad += [f'{ident}/{n}: not a size of packs.toml'
                for n in sorted(have - {f'{px}.png' for px in sheets(cfg, spec)})]
        if not bad:
            pictures = cut(cfg, ident)
            bad += [f'{ident}: {name} is empty at {px} pixels' for (name, px), p in pictures.items()
                    if not (p if p.ndim == 2 else p[..., 3]).any()]
    if bad:
        sys.exit('\n'.join(f'icon_packs: {b}' for b in bad))


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    what = p.add_mutually_exclusive_group(required=True)
    what.add_argument('--vendor', nargs=2, metavar=('SET', 'DIR'))
    what.add_argument('--render', nargs='*', metavar='SET')
    what.add_argument('--check', action='store_true')
    what.add_argument('--density', choices=['regular', 'compact'])
    p.add_argument('--out', type=Path)
    p.add_argument('--list', action='store_true')
    a = p.parse_args()
    cfg = tomllib.loads(CONFIG.read_text())
    if a.vendor:
        vendor(cfg, a.vendor[0], Path(a.vendor[1]))
    elif a.render is not None:
        for ident in a.render or cfg['set']:
            render(cfg, ident)
    elif a.check:
        check(cfg)
    elif a.list:
        print(';'.join(file_names(cfg)))
    elif a.out:
        build(cfg, a.density, a.out)
    else:
        p.error('--density needs --list or --out')


if __name__ == '__main__':
    main()
