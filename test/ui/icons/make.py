#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Draws the icon packs of the tests, shapes.7cicons (apps, with an animation), more.7cicons (apps, the
rest from Shapes), masks.7cicons (system icons), bars.7cicons (status bar) and moving.7cicons
(test/host/ui/icon_art.c's), beside this file. make.py [DIR]
"""
import json
import struct
import sys
import zlib
from io import BytesIO
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo


def png(size, pixel):
    """An RGBA PNG of pixel(x, y), with x and y from -1 to 1."""
    rows = b''.join(b'\0' + b''.join(bytes(pixel((2 * x + 1) / size - 1, (2 * y + 1) / size - 1))
                                     for x in range(size)) for y in range(size))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


def shape(kind, color, scale=0.9):
    inside = {'disc': lambda x, y: x * x + y * y < scale * scale,
              'diamond': lambda x, y: abs(x) + abs(y) < scale,
              'square': lambda x, y: max(abs(x), abs(y)) < scale * 0.8}[kind]
    return lambda x, y: (*color, 255 if inside(x, y) else 0)


def pack(manifest, files):
    out = BytesIO()
    with ZipFile(out, 'w') as z:
        for name, data in [('manifest.json', json.dumps(manifest, indent=1).encode()), *files.items()]:
            info = ZipInfo(name, (2026, 1, 1, 0, 0, 0))
            info.compress_type = ZIP_DEFLATED
            z.writestr(info, data)
    return out.getvalue()


def manifest(ident, kind, resources, **more):
    return {'schema_version': 1, 'id': ident, 'name': more.pop('name', ident), 'version': '1.0',
            'author': 'FW89', 'license': 'MIT', 'type': kind, 'resources': resources, **more}


def packs():
    apps = {'contacts': ('disc', (240, 60, 60)), 'sms': ('square', (60, 160, 240)),
            'files': ('diamond', (250, 190, 40)), 'settings': ('disc', (90, 200, 90))}
    keys = {f'app.org.7cmos.{app}': look for app, look in apps.items()}
    keys['menu.extras'] = ('square', (180, 90, 220))
    files, resources = {}, {}
    for key, look in keys.items():
        for size in (16, 24, 40):
            path = f'icons/{size}/{key.split(".")[-1]}.png'
            files[path] = png(size, shape(*look))
            resources.setdefault(key, {})[str(size)] = path
    frames = {}
    for size in (24, 40):
        paths = [f'icons/{size}/settings-{i}.png' for i in range(1, 5)]
        for i, path in enumerate(paths):
            files[path] = png(size, shape('disc', (90, 200, 90), 0.3 + 0.15 * i))
        frames[str(size)] = {'fps': 8, 'frames': paths}
    yield 'shapes', pack(manifest('test.shapes', 'application_icons', resources, name='Shapes',
                                  schema_version=2,
                                  animations={'app.org.7cmos.settings': frames}), files)
    more = {f'icons/{size}/extras.png': png(size, shape('diamond', (250, 190, 40))) for size in (24, 40)}
    yield 'more', pack(manifest('test.more', 'application_icons', {'menu.extras': {
        str(size): f'icons/{size}/extras.png' for size in (24, 40)}}, name='More',
                                fallback='test.shapes'), more)
    for name, ident, kind, shapes in (
            ('masks', 'test.masks', 'system_icons',
             {'system.bell-ringing': 'diamond', 'system.images': 'square', 'system.check': 'disc'}),
            ('bars', 'test.bars', 'statusbar_icons', {'status.battery-high': 'square'})):
        files, resources = {}, {}
        for key, look in shapes.items():
            for size in (12, 16, 20):
                path = f'icons/{size}/{key.split(".")[-1]}.png'
                files[path] = png(size, shape(look, (0, 0, 0)))
                resources.setdefault(key, {})[str(size)] = path
        yield name, pack(manifest(ident, kind, resources, name=name.title(), monochrome=True), files)
    # Frame I is one colour, red 8 * I; a still picture's red is 8 * 31, or 8 * (20 + N) for a package.
    files, resources, moving = {}, {}, {}
    for app, count, fps in (('two', 2, 8), ('three', 3, 12), ('twelve', 12, 6), ('slow', 12, 8),
                            ('late', 6, 8), ('broken', 6, 8), ('late1', 6, 8), ('broken1', 6, 8),
                            *((f'pass{i}', 12, 6) for i in range(10))):
        key = f'app.org.7cmos.{app}'
        resources[key] = 31
        moving[key] = {'24': {'fps': fps, 'frames': [f'icons/{i}.png' for i in range(1, count + 1)]}}
    for n, key in enumerate(('app.com.foo', 'app.com.foo_bar', 'com.old-name', 'app.plain', 'menu.folder')):
        resources[key] = 20 + n
    for i in [*range(1, 13), *resources.values()]:
        files[f'icons/{i}.png'] = png(24, lambda x, y, red=8 * i: (red, 0, 0, 255))
    yield 'moving', pack(manifest('test.moving', 'application_icons',
                                  {key: {'24': f'icons/{i}.png'} for key, i in resources.items()},
                                  name='Moving', schema_version=2, animations=moving), files)


if __name__ == '__main__':
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent
    for name, data in packs():
        (out / f'{name}.7cicons').write_bytes(data)
