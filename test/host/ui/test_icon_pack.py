#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""ui/theme/icon_pack.c: .7cicons files, valid, broken and randomly damaged, against what this file
expects of them; and the packs of the image, made by tools/ui/icon_packs.py into the DIRs.
test_icon_pack.py ICON_PACK_DUMP DIR...
"""
import json
import random
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from io import BytesIO
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile, ZipInfo

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'ui/icons'))
from make import packs, png, shape

EBADMSG, EFBIG, EPROTONOSUPPORT = -74, -27, -93
KEY = 'app.org.7cmos.files'
ROUNDS = 1500


def look(size):
    return shape('disc', (200, 100 + size, 7))


def pixels(size, mono):
    """The decoded picture as FW89 keeps it: RGB565 by truncation, then alpha."""
    at = look(size)
    px = [at((2 * x + 1) / size - 1, (2 * y + 1) / size - 1) for y in range(size) for x in range(size)]
    alpha = bytes(p[3] for p in px)
    rgb = b''.join(struct.pack('<H', p[0] >> 3 << 11 | p[1] >> 2 << 5 | p[2] >> 3) for p in px)
    return alpha if mono else rgb + alpha


def base(**changes):
    m = {'schema_version': 1, 'id': 'test.pack', 'name': 'Pack', 'version': '1.0', 'author': 'Ада',
         'license': 'MIT', 'type': 'application_icons', 'monochrome': False,
         'resources': {KEY: {'24': 'icons/24.png', '40': 'icons/40.png'}}}
    for key, value in changes.items():
        if value is KeyError:
            del m[key]
        else:
            m[key] = value
    return m


PICTURES = {f'icons/{n}.png': png(n, look(n)) for n in (12, 24, 40, 48, 96)}


def build(manifest, files=None, method=ZIP_DEFLATED, extra=(), comment=b''):
    out = BytesIO()
    with ZipFile(out, 'w', method) as z:
        z.writestr('manifest.json', manifest if isinstance(manifest, (bytes, str))
                   else json.dumps(manifest, ensure_ascii=False))
        for name, data in (PICTURES if files is None else files).items():
            z.writestr(name, data)
        for name, data in extra:
            z.writestr(name, data)
        z.comment = comment
    return out.getvalue()


def patched(data, name, offset, value):
    """data with value at offset in name's record of the directory."""
    at = data.index(b'PK\x01\x02')
    while True:
        n, x, c = struct.unpack_from('<HHH', data, at + 28)
        if data[at + 46:at + 46 + n] == name.encode():
            return data[:at + offset] + value + data[at + offset + len(value):]
        at += 46 + n + x + c


def frames(count=2, fps=8, size='40', path='icons/40.png'):
    return {KEY: {size: {'fps': fps, 'frames': [path] * count}}}


def bad():
    """(why, file, error)"""
    text = json.dumps(base())
    good = build(base())
    yield 'empty', b'', EBADMSG
    yield 'not a ZIP file', b'x' * 5000, EBADMSG
    yield 'cut', good[:-30], EBADMSG
    yield 'no manifest', build(base()).replace(b'manifest.json', b'manifesT.json'), EBADMSG
    yield 'manifest not JSON', build(text[:-1]), EBADMSG
    yield 'manifest an array', build('[]'), EBADMSG
    yield 'manifest not UTF-8', build(text.encode().replace(b'Pack', b'\xff\xfe')), EBADMSG
    yield 'manifest too long', build(text + ' ' * 128 * 1024), EBADMSG
    yield 'same name twice', build(text.replace('"name"', '"id": "a.b", "name"')), EBADMSG
    for version, error in ((0, EPROTONOSUPPORT), (3, EPROTONOSUPPORT), ('1', EBADMSG)):
        yield f'version {version!r}', build(base(schema_version=version)), error
    for key in ('schema_version', 'id', 'name', 'version', 'type', 'resources'):
        yield f'no {key}', build(base(**{key: KeyError})), EBADMSG
    for ident in ('', 'pack', '.a.b', 'a.b.', 'a..b', 'a/b.c', 'builtin.x', 'a.' + 'b' * 62, 'a.b c', 7):
        yield f'id {ident!r}', build(base(id=ident)), EBADMSG
    yield 'long name', build(base(name='n' * 96)), EBADMSG
    yield 'name with a line break', build(base(name='a\nb')), EBADMSG
    yield 'type', build(base(type='fonts')), EBADMSG
    for fallback in ('a..b', '', 5):
        yield f'fallback {fallback!r}', build(base(fallback=fallback)), EBADMSG
    yield 'no pictures', build(base(resources={})), EBADMSG
    yield 'icon without pictures', build(base(resources={KEY: {}})), EBADMSG
    yield 'icon not an object', build(base(resources={KEY: 'icons/24.png'})), EBADMSG
    yield 'key', build(base(resources={'a b': {'24': 'icons/24.png'}})), EBADMSG
    for size in ('13', '024', '48', '96', ''):
        yield f'size {size!r}', build(base(resources={KEY: {size: 'icons/48.png'}})), EBADMSG
    yield 'size 48 of system icons', build(base(schema_version=2, type='system_icons', resources={
        'system.x': {'48': 'icons/48.png'}})), EBADMSG
    for path in ('icons/none.png', '24.png', 'icons/24.jpg', '/icons/24.png', 7):
        yield f'path {path!r}', build(base(resources={KEY: {'24': path}})), EBADMSG
    for name in ('../x', '/x', 'a//b', './a', 'a/../b', 'a\\b'):
        data = build(base(), extra=[(name.replace('\\', '#'), b'x')])
        yield f'entry {name!r}', data.replace(b'a#b', b'a\\b'), EBADMSG
    yield 'entry twice', build(base(), extra=[('one', b'1'), ('two', b'2')]).replace(b'two', b'one'), EBADMSG
    link = ZipInfo('link')
    link.external_attr = 0o120777 << 16
    yield 'link', build(base(), extra=[(link, b'x')]), EBADMSG
    yield 'encrypted', patched(good, 'icons/24.png', 8, b'\1\0'), EBADMSG
    yield 'manifest damaged', patched(good, 'manifest.json', 16, b'abcd'), EBADMSG
    yield 'manifest packed as LZMA', patched(good, 'manifest.json', 10, b'\x0e\0'), EBADMSG
    yield 'entry too long', build(base(), extra=[('big', bytes(128 * 1024 + 1))]), EBADMSG
    yield 'too many entries', build(base(), extra=[(f'x{i}', b'') for i in range(4097)]), EBADMSG
    yield 'pictures too large', build(base(schema_version=2, resources={
        f'app.a{i}': {'96': 'icons/96.png'} for i in range(76)})), EFBIG
    for why, animations in (('one frame', frames(1)), ('13 frames', frames(13)), ('fps 5', frames(fps=5)),
                            ('fps 13', frames(fps=13)), ('frame size', frames(size='41')),
                            ('frame path', frames(path='icons/no.png')), ('array', []), ('empty', {KEY: {}}),
                            ('frames not an array', {KEY: {'40': {'fps': 8, 'frames': 'icons/40.png'}}})):
        yield f'animations: {why}', build(base(schema_version=2, animations=animations)), EBADMSG
    yield 'animated system icons', build(base(schema_version=2, type='system_icons',
                                              animations=frames())), EBADMSG


def good():
    """(why, file, first line, {(key, size, frame): (fps, frames, picture's size, mono)})"""
    def line(m, images=2, animations=0):
        kinds = ['application_icons', 'system_icons', 'statusbar_icons']
        return '|'.join(str(v) for v in (m['id'], m['name'], m['version'], m.get('author', ''),
                                         m.get('license', ''), m.get('fallback') or '',
                                         kinds.index(m['type']), int(bool(m.get('monochrome'))),
                                         images, animations))
    two = {(KEY, 24, 0): (0, 0, 24, False), (KEY, 40, 0): (0, 0, 40, False)}
    plain = base()
    yield 'deflated', build(plain), line(plain), two
    yield 'stored', build(plain, method=ZIP_STORED), line(plain), two
    yield 'comment', build(plain, comment=b'c' * 65535), line(plain), two
    yield 'folders', build(plain, extra=[('icons/', b''), ('LICENSE', b'MIT')]), line(plain), two
    for changes in ({'fallback': None}, {'fallback': 'builtin.classic'}, {'fallback': 'other.pack'},
                    {'future': {'a': [1, {'b': None}]}}, {'type': 'system_icons'}, {'type': 'statusbar_icons'},
                    {'animations': 'ignored in version 1'}, {'animations': frames(1)}, {'id': 'a.' + 'b' * 61}):
        m = base(**changes)
        yield str(changes), build(m), line(m), two
    mono = base(monochrome=True)
    yield 'mono', build(mono), line(mono), {k: (*v[:3], True) for k, v in two.items()}
    large = base(schema_version=2, resources={KEY: {'48': 'icons/48.png', '96': 'icons/96.png'}})
    yield 'large', build(large), line(large), {(KEY, n, 0): (0, 0, n, False) for n in (48, 96)}
    moving = base(schema_version=2, resources={}, animations=frames(3, 12))
    yield 'only an animation', build(moving), line(moving, 0, 1), {
        (KEY, 40, i): (12, 3, 40, False) for i in (1, 2, 3)}
    both = base(schema_version=2, animations=frames(12, 6))
    yield 'animated', build(both), line(both, 2, 1), {
        **two, **{(KEY, 40, i): (6, 12, 40, False) for i in range(1, 13)}}


def main():
    dump = sys.argv[1]
    failures = []

    def run(files, *lookups):
        with tempfile.TemporaryDirectory() as tmp:
            paths = []
            for i, data in enumerate(files):
                paths.append(str(Path(tmp, f'{i}.7cicons')))
                Path(paths[-1]).write_bytes(data)
            r = subprocess.run([dump, *paths, *lookups], capture_output=True, text=True, timeout=120)
        if r.returncode:
            sys.exit(f'{dump}: exit code {r.returncode}\n{r.stderr[-3000:]}')
        return [p.strip().split('\n') for p in re.split(r'^file ', r.stdout, flags=re.M)[1:]]

    cases = list(bad())
    for (why, _, error), got in zip(cases, run([c[1] for c in cases]), strict=True):
        if got != [str(error)]:
            failures.append(f'{why}: {got[:2]}, not {error}')

    cases = list(good())
    for (why, _, first, pictures), got in zip(cases, run([c[1] for c in cases]), strict=True):
        want = ['0', first] + [f'{key} {size} {frame} {fps} {count} {zlib.crc32(pixels(px, mono)):08X}'
                               for (key, size, frame), (fps, count, px, mono) in pictures.items()]
        if got != want:
            failures.append(f'{why}: {got}, not {want}')

    # Pictures are checked when they are read: a broken one doesn't spoil the others.
    broken = {'not a PNG': b'x' * 100, 'another size': PICTURES['icons/40.png'],
              'cut': PICTURES['icons/24.png'][:-40]}
    for why, data in broken.items():
        got = run([build(base(), files={**PICTURES, 'icons/24.png': data})])[0]
        if got[0] != '0' or not got[2].endswith(f' {EBADMSG}') or got[3].endswith(f' {EBADMSG}'):
            failures.append(f'picture {why}: {got}')
    got = run([patched(build(base()), 'icons/24.png', 16, b'abcd')])[0]
    if not got[2].endswith(f' {EBADMSG}'):
        failures.append(f'picture with a wrong CRC: {got}')

    # The largest up to the space; the key itself before its other name.
    names = base(schema_version=2, animations=frames(),
                 resources={'app.files': {'24': 'icons/24.png', '40': 'icons/40.png'},
                            KEY: {'24': 'icons/24.png'}})
    asked = {f'{KEY}@40': 'app.files 40 40', f'{KEY}@39': f'{KEY} 24 0', f'{KEY}@24': f'{KEY} 24 0',
             f'{KEY}@23': '- 0 0', 'app.files@24': 'app.files 24 0', 'app.org.7cmos.file@40': '- 0 0'}
    got = run([build(names)], *asked)[0][-len(asked):]
    want = [f'{k} {v}' for k, v in asked.items()]
    if got != want:
        failures.append(f'lookup: {got}, not {want}')

    for name, data in packs():
        kept = Path(__file__).resolve().parents[2] / f'ui/icons/{name}.7cicons'
        got = run([kept.read_bytes(), data])
        if got[0] != got[1] or got[0][0] != '0' or any(f' {EBADMSG}' in line for line in got[0][2:]):
            failures.append(f'{kept}: not what make.py draws')

    for folder in sys.argv[2:]:
        files = sorted(Path(folder).glob('*.7cicons'))
        if not files:
            failures.append(f'{folder}: no packs')
        for file, got in zip(files, run([f.read_bytes() for f in files]), strict=True):
            if got[0] != '0' or got[1].split('|')[0] != file.stem or len(got) < 10 or \
                    any(line.endswith(f' {EBADMSG}') for line in got[2:]):
                failures.append(f'{file}: {got[:3]}')

    # Damage anywhere: any answer, no crash (ASan, UBSan).
    rng = random.Random(1)
    seeds = [build(base()), build(base(), method=ZIP_STORED),
             build(base(schema_version=2, animations=frames()), method=ZIP_STORED)]
    damaged = []
    for _ in range(ROUNDS):
        data = bytearray(rng.choice(seeds))
        for _ in range(rng.choice((1, 2, 8))):
            tail = rng.random() < 0.6
            at = rng.randrange(max(0, len(data) - 400) if tail else 0, len(data))
            data[at] = rng.choice((0, 1, 0x7F, 0xFF, rng.randrange(256)))
        damaged.append(bytes(data[:rng.randrange(len(data))] if rng.random() < 0.1 else data))
    for i in range(0, ROUNDS, 300):
        run(damaged[i:i + 300])

    print('\n'.join(failures) or 'icon packs: ok')
    return bool(failures)


if __name__ == '__main__':
    sys.exit(main())
