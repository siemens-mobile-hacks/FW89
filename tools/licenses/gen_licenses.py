#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Firmware licence data (tools/licenses/README.md): fw89_licenses.[ch] from licenses.toml,
THIRD_PARTY.md and the licence files.

  gen_licenses.py --density regular --out DIR [--nuttx-libs DIR] [--telephony] [--java] [--helix]
                [--osmocom DIR] [--plain]
  gen_licenses.py --check

The texts are stored as raw deflate. A standard licence text that components carry whole
(SHARED: Apache-2.0, the GPLs, LGPL-2.1, MPL-2.0) is stored once: a component's text keeps a
reference to it, and fw89_license_unpack (in the generated C, on fw89_inflate) puts it back.
Components with notice = false (their licences ask for no notice in a binary) are left out.
--plain also writes fw89_licenses_plain.c, the texts as shown, for the host test that compares.

Fails when a vendored directory has no licence file, when a listed licence file is missing,
when licenses.toml and THIRD_PARTY.md disagree about the components, or when a submodule's row
names a commit that is not the one git pins.
"""
import argparse
import os
import re
import subprocess
import sys
import tomllib
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MANIFEST = Path(__file__).resolve().parent / 'licenses.toml'
THIRD_PARTY = ROOT / 'THIRD_PARTY.md'
VENDORED_PARENTS = ('third_party', 'third_party/codecs')
VENDORED_DIRS = ('assets/fonts', 'assets/fonts/pixel', 'assets/icons/phosphor', 'assets/images/boot',
                 *(f'assets/icons/packs/{s}' for s in ('fluent-emoji', 'lucide', 'pixelarticons', 'tango')))
LICENSE_NAME = re.compile(r'^(licen[cs]e|copying|notice|ofl)', re.I)
LIST_ITEM = re.compile(r'^([-*\u2022]|\(?[0-9a-z]{1,3}[.)])\s')
SOURCE = re.compile(r'\.(c|S|s|cxx|cpp)$')
# The UI fonts cover ASCII; these are what the licence files use beyond it.
ASCII = {'\u00a9': '(c)', '\u2018': "'", '\u2019': "'", '\u201c': '"', '\u201d': '"',
         '\u2013': '-', '\u2014': '-', '\u00a0': ' ', '\u2026': '...', '\u00e9': 'e',
         '\u00f6': 'o', '\u00fc': 'u', '\u00e4': 'a', '\u00e8': 'e', '\u00ed': 'i',
         '\u00e1': 'a', '\u00f3': 'o', '\u00df': 'ss', '\u017e': 'z', '\u0161': 's'}


OTHER_SCRIPT = '[Text in another script: see the licence file in FW89\'s sources.]'


class Error(Exception):
    pass


def third_party_cells():
    """THIRD_PARTY.md's table rows, each a list of its cells."""
    rows = []
    for line in THIRD_PARTY.read_text().splitlines():
        if not line.startswith('| ') or line.startswith('| Component'):
            continue
        rows.append([c.strip() for c in line.strip().strip('|').split('|')])
    return rows


def third_party_rows():
    """THIRD_PARTY.md's table rows: first cell -> third cell ("Where")."""
    return {cells[0]: cells[2] if len(cells) > 2 else '' for cells in third_party_cells()}


def submodule_pins():
    """The commits git pins the submodules at (its index): path -> hash; none outside git."""
    r = subprocess.run(['git', 'ls-files', '-s', '--', 'third_party'], cwd=ROOT,
                       capture_output=True, text=True)
    pins = {}
    for line in r.stdout.splitlines() if r.returncode == 0 else ():
        meta, path = line.split('\t', 1)
        mode, sha = meta.split()[:2]
        if mode == '160000':
            pins[path] = sha
    return pins


def check_pins(pins):
    """A submodule's row names its commit (an abbreviated hash in its last cell) as pinned."""
    for cells in third_party_cells():
        for path, sha in pins.items():
            if f'`{path}`' not in cells[2]:
                continue
            for h in re.findall(r'`([0-9a-f]{7,40})`', cells[-1]):
                if not sha.startswith(h):
                    raise Error(f'THIRD_PARTY.md: {cells[0]!r} names {h}, but {path} is at '
                                f'{sha[:7]}')


def in_tree(where):
    return where.startswith('`third_party/') or where.startswith('`assets/')


def check(manifest):
    rows = third_party_rows()
    check_pins(submodule_pins())
    comps = manifest['component']
    named = {c['row'] for c in comps}
    for c in comps:
        if c['row'] != 'FW89' and c['row'] not in rows:
            raise Error(f"licenses.toml: {c['row']!r} is not a row of THIRD_PARTY.md")
        if c.get('notice', True) is False and not c.get('why'):
            raise Error(f"licenses.toml: {c['row']!r}: notice = false needs a why")
        if c.get('when', 'always') not in ('always', 'regular', 'compact', 'telephony', 'java', 'helix'):
            raise Error(f"licenses.toml: {c['row']!r}: unknown when {c['when']!r}")
        for f in c['files']:
            if not f.startswith('{') and not (ROOT / f).is_file():
                raise Error(f"{c['row']}: licence file {f} is missing")
    for row in manifest.get('excluded', {}):
        if row not in rows:
            raise Error(f"licenses.toml: excluded {row!r} is not a row of THIRD_PARTY.md")
    for row, where in rows.items():
        if in_tree(where) and row not in named and row not in manifest.get('excluded', {}):
            raise Error(f"THIRD_PARTY.md: {row!r} is in the tree but not in licenses.toml")
    covered = {str(Path(f).parent) for c in comps for f in c['files']}
    exempt = manifest.get('exempt', {})
    dirs = [d for p in VENDORED_PARENTS for d in sorted((ROOT / p).iterdir()) if d.is_dir()]
    dirs += [ROOT / d for d in VENDORED_DIRS]
    for d in dirs:
        rel = str(d.relative_to(ROOT))
        if rel in VENDORED_PARENTS or rel in exempt:
            continue
        if not any(LICENSE_NAME.match(f.name) for f in d.iterdir() if f.is_file()):
            raise Error(f'{rel}: vendored without a licence file')
        if rel not in covered:
            raise Error(f'{rel}: has a licence file that licenses.toml does not show')


def lib_members(libs_dir):
    """Source file names of the NuttX export's archive members, per library."""
    out = {}
    if not libs_dir:
        return out
    for lib in sorted(Path(libs_dir).glob('*.a')):
        r = subprocess.run(['arm-none-eabi-ar', 't', str(lib)], capture_output=True, text=True,
                           check=True)
        # "lib_crc32.o", or "mkfatfs.c.<path>.o" for the apps
        out[lib.name] = {re.sub(r'(\.(c|S|s|cxx|cpp))?\..*$|\.o$', '', m)
                         for m in r.stdout.split()}
    return out


def nuttx_license(text, linked):
    """NuttX's LICENSE: the Apache-2.0 text, then the sections for files that are linked (by
    their source names) or that name no files. A section is its title, the files it covers, a
    "====" line and the notice."""
    lines = text.splitlines()
    unders = [i for i, line in enumerate(lines) if re.fullmatch(r'={3,}', line.strip())]
    if not unders:
        return text

    def head_start(u):
        j = u - 1
        while j >= 0 and lines[j].strip():
            j -= 1
        return j + 1

    out = lines[:head_start(unders[0])]
    for k, u in enumerate(unders):
        start = head_start(u)
        end = head_start(unders[k + 1]) if k + 1 < len(unders) else len(lines)
        head = [line.strip() for line in lines[start:u]]
        names = head[1:] + ([head[0]] if head and ('/' in head[0] or '.' in head[0]) else [])
        sources = [n for n in names if SOURCE.search(n)]
        if not names or any(Path(s).stem in linked for s in sources):
            out += lines[start:end]
    return '\n'.join(out).rstrip() + '\n'


def apache_only(text):
    """A dual-licence file (Apache-2.0 OR another licence, the Apache-2.0 text first, then a
    line of "=" and the other one): the Apache-2.0 part, and FW89's choice of it."""
    rules = [m for m in re.finditer(r'^={3,}\s*$', text, re.M)]
    if rules:
        text = text[:rules[0].start()]
    return text.rstrip() + '\n\nFW89 takes this code under the Apache License 2.0.\n'


def unwrap(lines):
    """The paragraphs as single lines, since a phone's screen is narrower than the files' 70 to 80
    columns: a long line goes on in the next one when that one is at the same indent and doesn't
    start a list item or underline a heading. Leading spaces go."""
    out = []
    prev = None
    for line in lines:
        body = line.strip()
        indent = len(line) - len(line.lstrip())
        if (prev is not None and body and len(prev[1]) >= 50 and indent == prev[0] and
                not LIST_ITEM.match(body) and not re.fullmatch(r'[=\-*_ ]+', body) and
                not re.fullmatch(r'[=\-*_ ]+', prev[1])):
            out[-1] += ' ' + body
            prev = (indent, line)
            continue
        out.append(body)
        prev = (indent, line) if body else None
    return out


def plain(text):
    """The text in ASCII, which the UI's fonts have. Lines in other scripts (the Chinese and
    Japanese summaries in Cubic 11's licence) become one marker line each run."""
    text = text.replace('\r\n', '\n').replace('\f', '').replace('\t', '    ')
    out = []
    for line in unwrap(text.split('\n')):
        line = ''.join(ASCII.get(ch, ch) for ch in line)
        if all(' ' <= ch <= '~' for ch in line):
            out.append(line)
        elif not out or out[-1] != OTHER_SCRIPT:
            out.append(OTHER_SCRIPT)
    return re.sub(r'\n{3,}', '\n\n', '\n'.join(out)).strip() + '\n'


# With phoneME (GPL-2.0-only) in the image the firmware as a whole is under the GPL: the entry
# of FW89, whose own code is MIT, says so first (D61).
IMAGE_LICENSE = ("FW89's own code is under the MIT License below. This image also contains "
                 "phoneME, which is GPL-2.0-only, so the firmware as a whole is under the GNU "
                 "General Public License version 2 (D61 in doc/decisions.md); its text is the "
                 "entry of phoneME Feature.\n")
IMAGE_LICENSE_SHORT = 'MIT; this image: GPL-2.0'


def components(manifest, density, telephony, osmocom, members, java=False, helix=False,
               packaged=(), package=None, sgold=False):
    """The image's components, without those in PACKAGED packages; or PACKAGE's alone."""
    for c in manifest['component']:
        if c.get('notice', True) is False:
            continue
        homes = c.get('package', [])
        homes = [homes] if isinstance(homes, str) else homes
        if sgold and c.get('sgold_image'):
            homes = []
        if package is not None:
            if package not in homes:
                continue
        elif homes and not c.get('image') and all(h in packaged for h in homes):
            continue
        # A package that is built holds its components, whatever the image has.
        when = c.get('when', 'always') if package is None else 'always'
        if when in ('regular', 'compact') and when != density:
            continue
        if when == 'telephony' and not telephony:
            continue
        if when == 'helix' and not helix:
            continue
        if when == 'java' and not java:
            continue
        lib = c.get('lib')
        if lib and members and not (members.get(lib, set()) - {'dummy'}):
            continue
        linked = set().union(*members.values()) if members else set()
        texts = []
        for f in c['files']:
            path = Path(f.replace('{osmocom}', str(osmocom))) if f.startswith('{') else ROOT / f
            if not path.is_file():
                raise Error(f"{c['row']}: licence file {path} is missing")
            text = path.read_text(encoding='utf-8', errors='strict')
            if c.get('nuttx') and path.name == 'LICENSE':
                text = nuttx_license(text, linked)
            if c.get('apache_only'):
                text = apache_only(text)
            if not text.strip():
                raise Error(f"{c['row']}: licence file {path} is empty")
            texts.append(plain(text))
        if java and c['row'] == 'FW89':
            yield c['name'], IMAGE_LICENSE_SHORT, IMAGE_LICENSE + '\n'.join(texts)
            continue
        yield c['name'], c['license'], '\n'.join(texts)


def c_string(text):
    out = []
    for line in text.splitlines(keepends=True):
        s = line.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n')
        s = s.replace('??', '?\\?')
        out.append(f'\t"{s}"')
    return '\n'.join(out) if out else '\t""'


def packed(text):
    """The text's bytes as raw deflate (zlib's wbits -15), which fw89_inflate unpacks."""
    z = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    return z.compress(text.encode()) + z.flush()


def c_bytes(data):
    return '\n'.join('\t' + ', '.join(f'0x{b:02x}' for b in data[i:i + 16]) + ','
                     for i in range(0, len(data), 16))


def write_if_changed(path, text):
    if not path.exists() or path.read_text() != text:
        tmp = path.with_name(f'{path.name}.{os.getpid()}.tmp')
        tmp.write_text(text)
        tmp.replace(path)


# The standard licences stored once: where one starts and where it ends in a text. Two copies are
# the same licence when they match with whitespace ignored; the first copy is the one kept.
SHARED = (
    ('Apache-2.0', r'Apache License\s+Version 2\.0, January 2004', r'END OF TERMS AND CONDITIONS'),
    ('GPL-2.0', r'GNU GENERAL PUBLIC LICENSE\s+Version 2, June 1991', r'END OF TERMS AND CONDITIONS'),
    ('LGPL-2.1', r'GNU LESSER GENERAL PUBLIC LICENSE\s+Version 2\.1, February 1999',
     r'END OF TERMS AND CONDITIONS'),
    ('GPL-3.0', r'GNU GENERAL PUBLIC LICENSE\s+Version 3, 29 June 2007', r'END OF TERMS AND CONDITIONS'),
    ('AGPL-3.0', r'GNU AFFERO GENERAL PUBLIC LICENSE\s+Version 3, 19 November 2007',
     r'END OF TERMS AND CONDITIONS'),
    ('MPL-2.0', r'Mozilla Public License Version 2\.0',
     r'defined by the Mozilla Public License, v\. 2\.0\.'),
)
# A reference in a stored text: REF, the shared text's index as one byte + 1, REF. Licence texts
# are plain ASCII (ASCII above), so the byte never occurs in them.
REF = '\x01'


def split_shared(text, shared):
    """TEXT with each whole standard licence replaced by a reference into SHARED (a list of
    (name, norm, text), extended with new ones)."""
    out, at = [], 0
    while True:
        best = None
        for name, start, end in SHARED:
            m = re.compile(start, re.I).search(text, at)
            if not m:
                continue
            e = re.compile(end, re.I).search(text, m.end())
            if e and (best is None or m.start() < best[1]):
                best = (name, m.start(), e.end())
        if best is None:
            break
        name, a, b = best
        span = text[a:b]
        norm = ' '.join(span.split())
        idx = next((i for i, (_, n, _) in enumerate(shared) if n == norm), None)
        if idx is None:
            idx = len(shared)
            shared.append((name, norm, span))
        if idx > 250:
            raise Error('too many shared licence texts')
        out += [text[at:a], REF + chr(idx + 1) + REF]
        at = b
    out.append(text[at:])
    return ''.join(out)


def expand(text, shared):
    return re.sub(REF + '(.)' + REF, lambda m: shared[ord(m.group(1)) - 1][2], text)


def write(out, entries, plain=False):
    shared, bodies, index = [], [], []
    for name, lic, text in entries:
        text = split_shared(text, shared)
        if text not in bodies:
            bodies.append(text)
        index.append((name, lic, bodies.index(text)))
    h = ['/* Generated by tools/licenses/gen_licenses.py: packed test data. */', '#pragma once', '',
         '#include <stddef.h>', '',
         'struct fw89_license {', '\tconst char *name;    /* "LVGL" */',
         '\tconst char *license; /* "MIT" */',
         '\tconst unsigned char *text; /* raw deflate (fw89_inflate), with references to shared */',
         '\tunsigned packed;     /* bytes of text */',
         '\tunsigned stored;     /* bytes of text unpacked, references included */',
         '\tunsigned size;       /* bytes as shown (fw89_license_unpack), without a NUL */', '};', '',
         'extern const struct fw89_license fw89_licenses[];',
         'extern const unsigned fw89_license_count;', '',
         '/* Licence i as shown, the shared texts put back, into out (at least size bytes; no NUL).',
         '   Returns the bytes written; -EINVAL if out is too small or the data is bad, -ENOMEM. */',
         'long fw89_license_unpack(unsigned i, char *out, size_t out_len);', '']
    c = ['/* Generated by tools/licenses/gen_licenses.py from tools/licenses/licenses.toml. */',
         '#include "fw89_licenses.h"', '', '#include <errno.h>', '#include <stdlib.h>',
         '#include <string.h>', '', '#include <fw89/system/app.h>', '']
    sizes = []
    for i, (_, _, t) in enumerate(shared):
        data = packed(t)
        c += [f'static const unsigned char shared_{i}[{len(data)}] = {{', c_bytes(data), '};', '']
    c.append('static const struct { const unsigned char *text; unsigned packed, size; } shared[] = {')
    for i, (_, _, t) in enumerate(shared):
        c.append(f'\t{{shared_{i}, sizeof(shared_{i}), {len(t.encode())}}},')
    if not shared:
        c.append('\t{NULL, 0, 0},')
    c += ['};', '']
    for i, b in enumerate(bodies):
        data = packed(b)
        sizes.append((len(data), len(b.encode()), len(expand(b, shared).encode())))
        c += [f'static const unsigned char text_{i}[{len(data)}] = {{', c_bytes(data), '};', '']
    c.append('const struct fw89_license fw89_licenses[] = {')
    for name, lic, i in index:
        c.append(f'\t{{"{name}", "{lic}", text_{i}, {sizes[i][0]}, {sizes[i][1]}, {sizes[i][2]}}},')
    c += ['};', f'const unsigned fw89_license_count = {len(index)};', '', r"""long fw89_license_unpack(unsigned i, char *out, size_t out_len) {
	const struct fw89_license *l = &fw89_licenses[i];
	char *own = malloc(l->stored ? l->stored : 1u);
	size_t n = 0;
	long got;

	if (!own)
		return -ENOMEM;
	got = fw89_inflate(own, l->stored, l->text, l->packed);
	if (got != (long)l->stored) {
		free(own);
		return got < 0 ? got : -EINVAL;
	}
	for (size_t at = 0; at < l->stored;) {
		if (own[at] == '\x01' && at + 2 < l->stored && own[at + 2] == '\x01') {
			unsigned k = (unsigned char)own[at + 1] - 1u;
			if (k >= sizeof(shared) / sizeof(shared[0]) || shared[k].size > out_len - n) {
				free(own);
				return -EINVAL;
			}
			got = fw89_inflate(out + n, shared[k].size, shared[k].text, shared[k].packed);
			if (got != (long)shared[k].size) {
				free(own);
				return got < 0 ? got : -EINVAL;
			}
			n += shared[k].size;
			at += 3;
			continue;
		}
		if (n == out_len) {
			free(own);
			return -EINVAL;
		}
		out[n++] = own[at++];
	}
	free(own);
	return (long)n;
}
"""]
    out.mkdir(parents=True, exist_ok=True)
    write_if_changed(out / 'fw89_licenses.h', '\n'.join(h))
    write_if_changed(out / 'fw89_licenses.c', '\n'.join(c))
    if plain:
        p = ['/* Generated by tools/licenses/gen_licenses.py --plain: the texts as shown. */', '']
        for i, b in enumerate(bodies):
            p += [f'static const char plain_{i}[] =', c_string(expand(b, shared)) + ';', '']
        p.append('const char *const fw89_license_plain[] = {')
        p += [f'\tplain_{i},' for _, _, i in index]
        p += ['};', '']
        write_if_changed(out / 'fw89_licenses_plain.c', '\n'.join(p))


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--check', action='store_true', help='only check the manifest and the tree')
    p.add_argument('--density', choices=('regular', 'compact'))
    p.add_argument('--out', type=Path)
    p.add_argument('--nuttx-libs', type=Path, help="the NuttX export's libs/ (else no filter)")
    p.add_argument('--telephony', action='store_true')
    p.add_argument('--java', action='store_true')
    p.add_argument('--helix', action='store_true')
    p.add_argument('--sgold', action='store_true', help='an SGOLD image, or its package')
    p.add_argument('--osmocom', type=Path, default=ROOT / 'build/osmocom-src')
    p.add_argument('--text', action='store_true', help='write a separate firmware notice file')
    p.add_argument('--plain', action='store_true',
                   help='also fw89_licenses_plain.c, the texts unpacked (for the host test)')
    p.add_argument('--packaged', default='',
                   help='packages (comma-separated) whose components the image leaves out')
    p.add_argument('--package', help="write only this package's texts, as plain text, to --out")
    a = p.parse_args(argv)
    try:
        manifest = tomllib.loads(MANIFEST.read_text())
        check(manifest)
        if a.check:
            return 0
        if a.package:
            if not a.out:
                p.error('--package needs --out FILE')
            texts = [f'{name} ({lic})\n\n{text}' for name, lic, text in components(
                manifest, 'regular', False, a.osmocom, {}, package=a.package,
                sgold=a.sgold)]
            if not texts:
                raise Error(f'package {a.package}: no licence text (licenses.toml)')
            write_if_changed(a.out, '\n\n'.join(texts) + '\n')
            return 0
        if not a.density or not a.out:
            p.error('--density and --out are needed unless --check')
        members = lib_members(a.nuttx_libs)
        packaged = {x for x in a.packaged.split(',') if x}
        entries = list(components(manifest, a.density, a.telephony, a.osmocom, members,
                                  a.java, a.helix, packaged, sgold=a.sgold))
        if a.text:
            write_if_changed(a.out, '\n\n'.join(f'{n} ({lic})\n\n{body}'
                                                for n, lic, body in entries) + '\n')
        else:
            write(a.out, entries, a.plain)
    except Error as e:
        print(f'gen_licenses: {e}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
