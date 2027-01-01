#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compiles the string catalogs, assets/strings/<lang>.toml, into C tables.

  tools/i18n/gen_strings.py --out DIR [--strings DIR]
  tools/i18n/gen_strings.py --check [--strings DIR]

Every [table] key becomes "<table>.<key>"; an array becomes "<key>.0", "<key>.1", ...; a plural
table (keys one, few, many, other) becomes "<key>.one", ... English (en.toml) is the reference
and comes first: every other catalog must have exactly its keys, except that plural forms
follow each language's rules (English one/other, Russian one/few/many). [meta] name is the
language's own name (also as the string meta.name).

Writes DIR/ui_strings.h (UI_LANG_*, UI_STR_COUNT, UI_STR_LONGEST) and DIR/ui_strings.c (sorted rows per
catalog table). --check only validates, also that every "<table>.<key>" in the C sources is in the
catalog.
"""

import argparse
import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PLURAL = {'one', 'few', 'many', 'other'}
FORMS = {'en': {'one', 'other'}, 'ru': {'one', 'few', 'many'}}


def flatten(table, prefix, out):
    for k, v in table.items():
        key = f'{prefix}.{k}' if prefix else k
        if isinstance(v, dict):
            flatten(v, key, out)
        elif isinstance(v, list):
            for i, x in enumerate(v):
                out[f'{key}.{i}'] = x
        else:
            out[key] = v


def load(path):
    data = tomllib.loads(path.read_text())
    meta = data['meta']
    out = {}
    flatten(data, '', out)
    return meta['name'], out


def base_key(key):
    head, _, last = key.rpartition('.')
    return head if last in PLURAL else key


SOURCES = ('ui', 'apps', 'sdk/src', 'services')
# "table.key", or its start when the code adds the rest: "terminal.cmd_", "world.%s".
LITERAL = re.compile(r'"([a-z][a-z0-9_]*\.(?:[a-z0-9_]+\.?)*)(["%])')
NOT_KEYS = ('.elf', '.pkg89')


def unknown_keys(strings, sources):
    """'FILE:LINE: no string KEY' for every key in the C sources that isn't in the catalog."""
    tables = {k.partition('.')[0] for k in strings}
    starts = {k[:i] for k in strings for i in range(len(k))}
    whole = set(strings) | {k.rpartition('.')[0] for k in strings}
    out = []
    for path in sorted(p for s in sources for p in s.rglob('*.[ch]')):
        for n, line in enumerate(path.read_text().splitlines(), 1):
            if line.lstrip().startswith('#include'):
                continue
            for key, end in LITERAL.findall(line):
                if key.partition('.')[0] not in tables or key.endswith(NOT_KEYS):
                    continue
                if key not in (starts if end == '%' or key[-1] in '._' else whole):
                    out.append(f'{path}:{n}: no string {key}')
    return out


def longest(strings):
    """The bytes of the longest string of any language."""
    return max(len(v.encode()) for f in strings.glob('*.toml') for v in load(f)[1].values())


def c_str(s):
    b = s.encode('utf-8')
    out = '"'
    for ch in b:
        c = chr(ch)
        if c in '"\\':
            out += '\\' + c
        elif 32 <= ch < 127:
            out += c
        else:
            out += f'\\{ch:03o}'
    return out + '"'


def pool(name, strings):
    """({key: a C expression for its string}, the C arrays of the strings): one array for each table of
    the catalog, so that a new string moves only that table's others in the flash
    (doc/image-layout.md)."""
    tables = {}
    for k in sorted(strings):
        tables.setdefault(k.partition('.')[0], []).append(k)
    where, out = {}, []
    for table, keys in tables.items():
        array, at = f'{name}_{table}', 0
        out.append(f'static const char {array}[] =')
        for k in keys:
            where[k] = f'{array} + {at}'
            at += len(strings[k].encode()) + 1
            out.append(f'\t{c_str(strings[k])} "\\0"')
        out[-1] = out[-1][:-len(' "\\0"')] + ';'
    return where, out


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--strings', type=Path, default=ROOT / 'assets/strings')
    p.add_argument('--out', type=Path)
    p.add_argument('--check', action='store_true')
    p.add_argument('--without', default='', metavar='TABLE,...',
                   help="tables whose screens the image doesn't have")
    a = p.parse_args()
    codes = ['en'] + sorted(f.stem for f in a.strings.glob('*.toml') if f.stem != 'en')
    langs = {c: load(a.strings / f'{c}.toml') for c in codes}
    errors = []
    ref = {base_key(k) for k in langs['en'][1]}
    for c in codes:
        if c not in FORMS:
            errors.append(f'{c}: no plural rule in tools/i18n/gen_strings.py and ui/i18n')
            continue
        keys = langs[c][1]
        have = {base_key(k) for k in keys}
        for k in sorted(ref - have):
            errors.append(f'{c}.toml: missing {k}')
        for k in sorted(have - ref):
            errors.append(f'{c}.toml: {k} is not in en.toml')
        for k in keys:
            head, _, last = k.rpartition('.')
            if last in PLURAL and last not in FORMS[c]:
                errors.append(f'{c}.toml: {head} has a "{last}" form, which {c} does not use')
        plurals = {base_key(k) for k in keys if base_key(k) != k}
        for k in plurals:
            for f in FORMS[c]:
                if f'{k}.{f}' not in keys:
                    errors.append(f'{c}.toml: {k} lacks the "{f}" form')
    if errors:
        sys.exit('\n'.join(f'gen_strings: {e}' for e in errors))
    without = set(filter(None, a.without.split(',')))
    if unknown := without - {k.partition('.')[0] for k in langs['en'][1]}:
        sys.exit(f'gen_strings: no table {", ".join(sorted(unknown))}')
    if a.check:
        if unknown := unknown_keys(langs['en'][1], [ROOT / s for s in SOURCES]):
            sys.exit('\n'.join(f'gen_strings: {u}' for u in unknown))
        return
    langs = {c: (name, {k: v for k, v in d.items() if k.partition('.')[0] not in without})
             for c, (name, d) in langs.items()}
    allkeys = sorted({k for _, d in langs.values() for k in d})
    tables = {}
    for k in allkeys:
        tables.setdefault(k.partition('.')[0], []).append(k)
    h = ['/* Generated by tools/i18n/gen_strings.py from assets/strings/; do not edit. */',
         '#pragma once', '', 'enum ui_lang {']
    h += [f'\tUI_LANG_{c.upper()} = {i},' for i, c in enumerate(codes)]
    h += [f'\tUI_LANG_COUNT = {len(codes)},', '};', '', f'#define UI_STR_COUNT {len(allkeys)}',
          f'#define UI_STR_LONGEST {longest(a.strings)} /* bytes, of any language */', '',
          'extern const char *const ui_lang_codes[UI_LANG_COUNT];',
          'extern const char *const ui_lang_names[UI_LANG_COUNT];',
          f'#define UI_STR_TABLES {len(tables)}',
          'struct ui_str_row {', '\tconst char *key;',
          '\tconst char *values[UI_LANG_COUNT]; /* NULL for absent plural forms */', '};',
          'struct ui_str_table {', '\tconst struct ui_str_row *rows;', '\tint count;', '};',
          'extern const struct ui_str_table ui_str_tables[UI_STR_TABLES];', '']
    c = ['/* Generated by tools/i18n/gen_strings.py from assets/strings/; do not edit. */',
         '#include <stddef.h>', '', '#include "ui_strings.h"', '',
         'const char *const ui_lang_codes[UI_LANG_COUNT] = {' +
         ', '.join(c_str(x) for x in codes) + '};',
         'const char *const ui_lang_names[UI_LANG_COUNT] = {' +
         ', '.join(c_str(langs[x][0]) for x in codes) + '};', '']
    pools = {'key': pool('key', {k: k for k in allkeys})}
    pools.update({code: pool(code, langs[code][1]) for code in codes})
    for _, arrays in pools.values():
        c += [*arrays, '']
    for table, keys in tables.items():
        c.append(f'static const struct ui_str_row rows_{table}[] = {{')
        for k in keys:
            values = ', '.join(pools[code][0].get(k, 'NULL') for code in codes)
            c.append(f'\t{{{pools["key"][0][k]}, {{{values}}}}},')
        c += ['};', '']
    c.append('const struct ui_str_table ui_str_tables[UI_STR_TABLES] = {')
    c += [f'\t{{rows_{table}, {len(keys)}}},' for table, keys in tables.items()]
    c += ['};', '']
    a.out.mkdir(parents=True, exist_ok=True)
    (a.out / 'ui_strings.h').write_text('\n'.join(h))
    (a.out / 'ui_strings.c').write_text('\n'.join(c))


if __name__ == '__main__':
    main()
