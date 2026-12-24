#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""ui/theme/scheme.c against tools/ui/theme_model.py: the built-in schemes, and .7cscheme files,
valid, broken and random. test_scheme.py SCHEME_DUMP
"""
import copy
import json
import random
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools/ui'))
from theme_model import ALPHA, MODES, low_contrast, resolve, schemes, tokens, user_palettes

EBADMSG, EINVAL, EPROTONOSUPPORT = -74, -22, -93
TERRA = {
    'schema_version': 1, 'id': 'user.terra', 'name': 'Terra', 'author': 'Ada', 'version': '1.0',
    'license': 'CC0-1.0', 'description': 'Земля "и" 🌍', 'inherits': 'builtin.nordic_mint',
    'common': {'terminal.background': '#101010', 'dialog.scrim': '#00000080'},
    'variants': {
        'dark': {'surface.primary': '#1B1511', 'text.primary': '#F5EBDD',
                 'accent.primary': '#E2A15C', 'accent.foreground': '#2A1704'},
        'light': {'surface.primary': '#FBF5EA', 'text.primary': '#2E2118',
                  'future.token': 17},
    },
}
NAMES = [*schemes()[0][2]['dark'][0], *sorted(tokens())]


def argb(color):
    return (color[7:9] or 'FF').upper() + color[1:7].upper()


def line(palette):
    return ' '.join(argb(palette[n]) for n in NAMES)


def changed(**fields):
    s = copy.deepcopy(TERRA)
    for key, value in fields.items():
        if value is KeyError:
            del s[key]
        else:
            s[key] = value
    return s


def broken():
    """(why, bytes, error)"""
    text = json.dumps(TERRA)
    yield 'empty', b'', EBADMSG
    yield 'not an object', b'[]', EBADMSG
    yield 'cut', text[:-1].encode(), EBADMSG
    yield 'trailing', (text + 'x').encode(), EBADMSG
    yield 'trailing comma', (text[:-1] + ',}').encode(), EBADMSG
    yield 'not UTF-8', text.replace('Ada', '@').encode().replace(b'@', b'\xff'), EBADMSG
    yield 'byte order mark', b'\xef\xbb\xbf' + text.encode(), EBADMSG
    yield 'NUL', text.encode() + b'\0', EBADMSG
    yield 'raw newline in a string', text.replace('Ada', 'A\nda').encode(), EBADMSG
    yield 'escape', text.replace('Ada', 'A\\xda').encode(), EBADMSG
    yield 'NaN', text.replace('17', 'NaN').encode(), EBADMSG
    yield 'leading zero', text.replace('17', '017').encode(), EBADMSG
    yield 'depth', b'[' * 60000, EBADMSG
    yield 'duplicate key', text.replace('"author"', '"name"').encode(), EBADMSG
    yield 'duplicate through an escape', text.replace('"author"', '"n\\u0061me"').encode(), EBADMSG
    yield 'NUL in a key', text.replace('"author"', '"a\\u0000"').encode(), EBADMSG
    for why, fields, error in (
            ('no version of the format', {'schema_version': KeyError}, EBADMSG),
            ('boolean version', {'schema_version': True}, EBADMSG),
            ('real version', {'schema_version': 1.0}, EBADMSG),
            ('later version', {'schema_version': 2}, EPROTONOSUPPORT),
            ('version -1', {'schema_version': -1}, EPROTONOSUPPORT),
            ('no id', {'id': KeyError}, EINVAL), ('built-in id', {'id': 'builtin.x'}, EINVAL),
            ('id characters', {'id': 'user.A'}, EINVAL), ('id path', {'id': 'user./x'}, EINVAL),
            ('bare id', {'id': 'user.'}, EINVAL), ('long id', {'id': 'user.' + 'a' * 43}, EINVAL),
            ('no name', {'name': KeyError}, EINVAL), ('empty name', {'name': ''}, EINVAL),
            ('control character', {'name': 'a\tb'}, EINVAL), ('DEL', {'name': 'a\x7f'}, EINVAL),
            ('long name', {'name': 'я' * 50}, EINVAL), ('long version', {'version': '1' * 32}, EINVAL),
            ('long author', {'author': 'a' * 100}, EINVAL), ('number author', {'author': 1}, EINVAL),
            ('no version', {'version': KeyError}, EINVAL),
            ('parent', {'inherits': 'user.terra'}, EINVAL),
            ('common', {'common': []}, EBADMSG), ('null common', {'common': None}, EBADMSG),
            ('no variants', {'variants': KeyError}, EBADMSG),
            ('empty variants', {'variants': {}}, EINVAL),
            ('variant name', {'variants': {'dark': {}, 'night': {}}}, EBADMSG),
            ('variant type', {'variants': {'dark': 1}}, EBADMSG),
            ('colour', {'common': {'text.primary': 'red'}}, EINVAL),
            ('short colour', {'common': {'text.primary': '#FFF'}}, EINVAL),
            ('colour type', {'common': {'text.primary': None}}, EINVAL),
            ('digit', {'common': {'text.primary': '#00000G'}}, EINVAL),
            ('alpha', {'common': {'text.primary': '#00000080'}}, EINVAL)):
        yield why, json.dumps(changed(**fields)).encode(), error


def valid():
    yield json.dumps(TERRA).encode()
    yield json.dumps(TERRA, ensure_ascii=False, indent='\t').encode()
    yield json.dumps(changed(author=None, license='', description=None, inherits=None)).encode()
    yield json.dumps(changed(id='user.' + 'a' * 42, name='я' * 49, version='1' * 31,
                             more={'any': [1.5e-3, {'thing': [None, True, False]}]})).encode()
    yield json.dumps(changed(variants={'light': {}}, inherits='builtin.base', common={})).encode()
    rng = random.Random(89)
    keys = list(tokens())
    parents = [ident for ident, _, _ in schemes()]

    def colors(most):
        return {k: '#' + ''.join(rng.choice('0123456789abcdefABCDEF')
                                 for _ in range(rng.choice((6, 8)) if k in ALPHA else 6))
                for k in rng.sample(keys, rng.randint(0, most))}

    for _ in range(300):
        most = rng.choice((3, 20, len(keys)))
        yield json.dumps(changed(
            inherits=rng.choice(parents), common=colors(most),
            variants={m: colors(most) for m in rng.sample(MODES, rng.randint(1, 2))})).encode()


def main():
    dump = sys.argv[1]
    lines = subprocess.run([dump], check=True, capture_output=True, text=True).stdout.splitlines()
    expected = [f'{ident} {MODES.index(m)} {line(resolve(*variants[m]))}'
                for ident, _, variants in schemes() for m in MODES]
    assert lines == expected, 'built-in schemes'

    files, want, near = [], [], 0
    for why, data, error in broken():
        try:
            user_palettes(data)
            raise SystemExit(f'the model accepts: {why}')
        except (ValueError, RecursionError):
            pass
        files.append((why, data))
        want.append((error, None))
    for i, data in enumerate(valid()):
        files.append((f'valid {i}', data))
        want.append((0, data))
    with tempfile.TemporaryDirectory() as d:
        paths = []
        for i, (_, data) in enumerate(files):
            paths.append(f'{d}/{i}')
            Path(paths[-1]).write_bytes(data)
        r = subprocess.run([dump, *paths], check=True, capture_output=True, text=True)
    out = iter(r.stdout.splitlines())
    for (why, _), (error, data) in zip(files, want):
        head = next(out).split()
        assert int(head[1]) == error, f'{why}: {head[1]}, not {error}'
        if error:
            continue
        palettes, unknown = user_palettes(data)
        s = json.loads(data)
        assert int(head[2]) == sum(1 << MODES.index(m) for m in palettes), why
        assert int(head[3]) == len(unknown), f'{why}: unknown tokens'
        # The phone counts in 16-bit luminance: a pair on the limit may fall on the other side.
        difference = abs(int(head[4]) - sum(len(low_contrast(p)) for p in palettes.values()))
        assert difference <= 1, f'{why}: low contrast {head[4]}'
        near += difference
        assert next(out) == '|'.join(
            s.get(k) or '' for k in ('id', 'name', 'version', 'author', 'license', 'description')), why
        for m in MODES:
            if m in palettes:
                assert next(out) == f'{MODES.index(m)} {line(palettes[m])}', f'{why}: {m}'
    assert near <= 5, f'{near} low contrast counts differ'
    print(f'{len(expected)} built-in variants, {len(files)} files')


if __name__ == '__main__':
    main()
