#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The SDK's function table for loadable apps (D16, T7.3): sdk/fw89_api_table.h.

  gen_api_table.py              write the table from sdk/include/fw89/*.h
  gen_api_table.py --check      fail (exit 1) if the table isn't what the headers give: a public
                                function missing from it, one it has that the headers dropped, a
                                changed prototype, or a declaration it can't place
  gen_api_table.py --self-test  check that --check catches new functions (also ones returning a
                                struct pointer) and declarations it can't place
  gen_api_table.py --exports-c OUT.c --exports-txt OUT.txt
                                the firmware's export table for modules (D111): every SDK
                                function and every name of sdk/exports-libc.txt, sorted by name,
                                with the shared structures each function passes; and the list of
                                those names for tools/sdk/fw89pkg.py

The headers' structures carry versions (FW89_STRUCT_V_<NAME> right before "struct fw89_<name> {",
fw89/version.h); --check fails for a structure without one. sdk/include/fw89/abi.h, generated
with the table, lists them for a module's manifest (FW89_ABI_STRUCTS, fw89/package.h), each with a
hash of its text: a structure that changed at the same version is an error, here and in --check.

Every function declared in the SDK headers (not the static inline ones) is a member of
struct fw89_api, in a fixed order: the order already in the table, then new functions in header
order. A loaded app gets a pointer to such a table; the firmware's instance is
FW89_API_TABLE_INIT (sdk/src/api_table.c, compiled by every build, so a prototype that doesn't
match its function fails the build). The headers are expected in FW89's style: one declaration
per statement, functions named fw89_*, no function-pointer return types, nothing after the
parameter list. Any other statement with parentheses that isn't a typedef, a static function or
a static assertion is an error, both here and in --check: the table must never silently miss a
public function.
"""
import argparse
import hashlib
import re
import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = ROOT / 'sdk/include/fw89'
TABLE = ROOT / 'sdk/fw89_api_table.h'
ABI = INCLUDE / 'abi.h'
LIBC = ROOT / 'sdk/exports-libc.txt'
FIRMWARE = ROOT / 'sdk/exports-firmware.txt'
MEMBER = re.compile(r'^\t.*\(\*(fw89_\w+)\)\(.*\);$', re.M)


def VERSION():
    """The SDK's version, "major.minor" (fw89/version.h)."""
    text = (INCLUDE / 'version.h').read_text()
    major = re.search(r'FW89_SDK_VERSION_MAJOR (\d+)', text).group(1)
    minor = re.search(r'FW89_SDK_VERSION_MINOR (\d+)', text).group(1)
    return f'{major}.{minor}'


def strip(text):
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    text = re.sub(r'//[^\n]*', ' ', text)
    text = re.sub(r'\\\n', ' ', text)
    text = re.sub(r'(?m)^#ifdef __cplusplus\s*\n(?:extern "C" \{|\})\s*\n#endif\s*$', '', text)
    return '\n'.join(line for line in text.splitlines() if not line.lstrip().startswith('#'))


def statements(text):
    """Top-level statements without bodies; function definitions (static inline) are dropped."""
    out, cur, i = [], '', 0
    while i < len(text):
        c = text[i]
        if c == '{':
            depth, j = 0, i
            while j < len(text):
                depth += {'{': 1, '}': -1}.get(text[j], 0)
                if depth == 0:
                    break
                j += 1
            if cur.rstrip().endswith(')'):
                cur = ''  # a function definition: no ';' follows
            else:
                cur += ' {} '
            i = j + 1
            continue
        if c == ';':
            out.append(' '.join(cur.split()))
            cur = ''
        else:
            cur += c
        i += 1
    return out


def declaration(st):
    """(name, member declaration) for a function declaration, None for a statement that declares
    no function; raises ValueError for a function declaration the table can't hold."""
    if (not st or '(' not in st or '{' in st or st.startswith(('typedef ', 'static '))
            or re.match(r'(_Static_assert|static_assert)\b', st)):
        return None
    st = re.sub(r'^extern\s+', '', st)
    m = re.match(r'^([^()]*?)\b([A-Za-z_]\w*)\s*\(', st)
    if not m:
        raise ValueError
    ret, name = m.group(1).strip(), m.group(2)
    depth, end = 0, m.end() - 1
    for end in range(m.end() - 1, len(st)):
        depth += {'(': 1, ')': -1}.get(st[end], 0)
        if depth == 0:
            break
    if not ret or not name.startswith('fw89_') or depth or st[end + 1:].strip():
        raise ValueError
    params = st[m.end():end].strip()
    sep = '' if ret.endswith('*') else ' '
    return name, f'{ret}{sep}(*{name})({params});'


def prototypes(include):
    """[(name, member declaration, header)] in header order, and an error for every function
    declaration that can't be placed in the table."""
    found, errors = [], []
    for header in sorted(include.glob('*.h')):
        for st in statements(strip(header.read_text())):
            try:
                d = declaration(st)
            except ValueError:
                errors.append(f'{rel(header)}: error: "{st};" is not a declaration the table can '
                              'hold (one function named fw89_*, no function-pointer return type, '
                              'nothing after the parameters)')
                continue
            if d:
                found.append((d[0], d[1], header.name))
    return found, errors


def render(protos, old_order):
    by_name = {name: decl for name, decl, _ in protos}
    order = [n for n in old_order if n in by_name]
    order += [name for name, _, _ in protos if name not in order]
    lines = [
        '/* SPDX-License-Identifier: MIT */',
        '/*',
        ' * Generated by tools/sdk/gen_api_table.py from the headers in sdk/include/fw89; do not edit.',
        ' *',
        ' * The SDK as one table of functions, for loadable apps (D16, T7.3; unused in v1). Members',
        ' * keep their place: new functions are added at the end. The build checks that the table',
        ' * matches the headers (--check) and compiles FW89_API_TABLE_INIT against the functions.',
        ' */',
        '#pragma once',
        '',
        '#include <fw89/fw89.h>',
        '',
        f'#define FW89_API_COUNT {len(order)}',
        '',
        'struct fw89_api {',
        '\tunsigned version; /* FW89_SDK_VERSION */',
        '\tunsigned count;   /* FW89_API_COUNT */',
    ]
    lines += ['\t' + by_name[n] for n in order]
    lines += ['};', '', '/* The firmware\'s table (sdk/src/api_table.c). */',
              '#define FW89_API_TABLE_INIT \\', '\t{ \\',
              '\t\tFW89_SDK_VERSION, \\', '\t\tFW89_API_COUNT, \\']
    lines += [f'\t\t{n}, \\' for n in order]
    lines += ['\t}', '']
    return '\n'.join(lines)


def contract_headers(include):
    yield from sorted(include.glob('*.h'))
    for name in ('camera', 'attributes', 'screenrec', 'java'):
        header = include / 'system' / (name + '.h')
        if header.exists():
            yield header


def struct_versions(include):
    """[(struct name, macro suffix, version, minimum)] in header order, and an error for every
    public structure without a version."""
    found, errors = [], []
    for header in contract_headers(include):
        text = header.read_text()
        defines = dict(re.findall(r'^#define FW89_STRUCT_V_(\w+)[ \t]+(\d+)$', text, re.M))
        mins = dict(re.findall(r'^#define FW89_STRUCT_MIN_(\w+)[ \t]+(\d+)$', text, re.M))
        for m in re.finditer(r'^(#define FW89_STRUCT_V_(\w+)[ \t]+(\d+)\n)?struct (fw89_\w+) \{', text,
                             re.M):
            name = m.group(4)
            suffix = name[len('fw89_'):].upper()
            if not m.group(1) or m.group(2) != suffix:
                errors.append(f'{rel(header)}: error: struct {name} has no '
                              f'"#define FW89_STRUCT_V_{suffix} <version>" right before it')
                continue
            version = int(defines[suffix])
            found.append((name, suffix, version, int(mins.get(suffix, version))))
    return found, errors


def struct_hashes(include):
    """{structure: hash of its text}, comments and spacing left out and the constants it names
    replaced by their values (an array's size is part of the layout)."""
    texts = [h.read_text() for h in contract_headers(include)]
    constants = {}
    for text in texts:
        constants.update(re.findall(r'^#define (FW89_\w+)[ \t]+([^\n/]*[^\n/\s])', text, re.M))
    out = {}
    for text in map(strip, texts):
        for m in re.finditer(r'^struct (fw89_\w+) \{(.*?)^\}', text, re.M | re.S):
            body = m.group(2)
            for _ in range(4):  # constants made of constants
                body = re.sub(r'\bFW89_\w+', lambda w: constants.get(w.group(), w.group()), body)
            out[m.group(1)] = hashlib.sha256(' '.join(body.split()).encode()).hexdigest()[:12]
    return out


def unversioned_changes(abi, structs, hashes):
    """An error for every structure whose text isn't the one its version had in ABI."""
    if not abi.exists():
        return []
    was = {name: (int(v), h) for name, v, h in
           re.findall(r'^ \*   (fw89_\w+) (\d+) ([0-9a-f]{12})$', abi.read_text(), re.M)}
    return [f'{name}: error: the structure changed and FW89_STRUCT_V_{suffix} is still {version}: '
            'raise it (fw89/version.h)' for name, suffix, version, _ in structs
            if name in was and was[name][0] == version and was[name][1] != hashes[name]]


def render_abi(structs, hashes):
    lines = ['/* SPDX-License-Identifier: MIT */', '/*',
             ' * Generated by tools/sdk/gen_api_table.py from the headers in sdk/include/fw89; '
             'do not edit.', ' *',
             ' * The versions of the SDK\'s shared structures a module is built with, for its '
             'manifest', ' * (fw89/package.h, fw89/version.h), and a hash of each one\'s text at that '
             'version:']
    lines += [f' *   {name} {version} {hashes[name]}' for name, _, version, _ in structs]
    lines += [' */', '#pragma once', '',
             '#include <fw89/fw89.h>', '', '#define FW89_STR_(x) #x', '#define FW89_STR(x)  FW89_STR_(x)', '',
             f'#define FW89_ABI_COUNT {len(structs)}', '#define FW89_ABI_STRUCTS \\']
    for i, (name, suffix, version, _) in enumerate(structs):
        sep = ',' if i + 1 < len(structs) else ''
        # Internal structures have no public header in the distributed SDK.
        token = str(version) if name.startswith(('fw89_screenrec_', 'fw89_java_')) else f'FW89_STRUCT_V_{suffix}'
        lines.append(f'\t"{name}:" FW89_STR({token}) "{sep}"'
                     + (' \\' if i + 1 < len(structs) else ''))
    return '\n'.join(lines) + '\n'


def struct_refs(text):
    """The struct names and typedef names a declaration mentions."""
    return set(re.findall(r'\bstruct (fw89_\w+)', text)), set(re.findall(r'\b(fw89_\w+)\b', text))


def struct_uses(include, structs):
    """{function: set of versioned structures it passes}, following typedefs and the members of
    the structures themselves."""
    versioned = {name for name, _, _, _ in structs}
    typedefs, members, protos = {}, {}, {}
    for header in contract_headers(include):
        text = strip(header.read_text())
        for st in statements(text):
            m = re.match(r'^typedef\b(.*)$', st)
            if m:
                names = re.findall(r'\b(fw89_\w+)\b', st)
                if names:
                    typedefs[names[-1] if '(*' not in st else re.search(r'\(\*\s*(\w+)\)', st).group(1)] = st
                continue
            d = None
            try:
                d = declaration(st)
            except ValueError:
                pass
            if d:
                protos[d[0]] = st
        for m in re.finditer(r'\bstruct (fw89_\w+) \{', text):
            depth, i = 0, m.end() - 1
            for i in range(m.end() - 1, len(text)):
                depth += {'{': 1, '}': -1}.get(text[i], 0)
                if depth == 0:
                    break
            members[m.group(1)] = text[m.end():i]

    def closure(text, seen):
        structs_, words = struct_refs(text)
        out = set()
        for w in words:
            if w in typedefs and w not in seen:
                seen.add(w)
                out |= closure(typedefs[w], seen)
        for st in structs_:
            if st in versioned:
                out.add(st)
            if st in members and st not in seen:
                seen.add(st)
                out |= closure(members[st], seen)
        return out

    return {name: closure(re.sub(r'\b' + name + r'\s*\(', '(', st, count=1), set())
            for name, st in protos.items()}


def libc_names(path):
    return [line.split('#')[0].strip() for line in path.read_text().splitlines()
            if line.split('#')[0].strip()]


def render_exports(include, libc, firmware=None, slots=False):
    protos, errors = prototypes(include)
    structs, serrors = struct_versions(include)
    if errors or serrors:
        raise ValueError('\n'.join(errors + serrors))
    if len(structs) > 64:
        raise ValueError('more than 64 versioned structures: widen the export mask')
    # Packages link to a function's fixed slot, not to where this image has it (slots.py).
    prefix = 'fw89_slot_' if slots else ''
    index = {name: i for i, (name, _, _, _) in enumerate(structs)}
    uses = struct_uses(include, structs)
    names = sorted({n for n, _, _ in protos} | set(libc_names(libc)), key=lambda n: n.encode())
    lines = ['/* SPDX-License-Identifier: MIT */',
             '/* Generated by tools/sdk/gen_api_table.py --exports-c; do not edit. */',
             '#include <stdint.h>', '', '#include "exports.h"', '']
    for n in names:
        lines.append(f'extern char fw89_x_{n} __asm__("{prefix}{n}");')
    lines += ['', 'const struct fw89_export fw89_exports[] = {']
    for n in names:
        mask = 0
        for st in uses.get(n, ()):
            mask |= 1 << index[st]
        lines.append(f'\t{{"{n}", &fw89_x_{n}, {mask:#x}ull}},')
    lines += ['};', f'const unsigned fw89_exports_count = {len(names)};', '',
              'const struct fw89_abi_struct fw89_abi_structs[] = {']
    for name, _, version, minimum in structs:
        lines.append(f'\t{{"{name}", {version}, {minimum}}},')
    lines += ['};', f'const unsigned fw89_abi_structs_count = {len(structs)};', '']
    # Internal calls share the public linker's structure checks.
    fw = sorted(set(libc_names(firmware)) if firmware and firmware.exists() else set(),
                key=lambda n: n.encode())
    both = set(fw) & set(names)
    if both:
        raise ValueError(f'{", ".join(sorted(both))}: in both the SDK and exports-firmware.txt')
    lines += [f'extern char fw89_x_{n} __asm__("{prefix}{n}");' for n in fw]
    lines += ['', 'const struct fw89_export fw89_fw_exports[] = {']
    for n in fw:
        mask = sum(1 << index[st] for st in uses.get(n, ()))
        lines.append(f'\t{{"{n}", &fw89_x_{n}, {mask:#x}ull}},')
    if not fw:
        lines.append('\t{"", 0, 0},')
    lines += ['};', f'const unsigned fw89_fw_exports_count = {len(fw)};', '']
    return '\n'.join(lines), names, fw


def rel(path):
    return path.relative_to(ROOT) if path.is_relative_to(ROOT) else path


def old_order(table):
    return MEMBER.findall(table.read_text()) if table.exists() else []


def check(include, table, abi=None):
    protos, errors = prototypes(include)
    structs, serrors = struct_versions(include)
    errors += serrors
    abi = abi or include / 'abi.h'
    hashes = struct_hashes(include)
    changed = [] if serrors else unversioned_changes(abi, structs, hashes)
    errors += changed
    if not serrors and not changed and (
            not abi.exists() or abi.read_text() != render_abi(structs, hashes)):
        errors.append(f'{rel(abi)}: error: the structure list differs from the headers; run '
                      'tools/sdk/gen_api_table.py')
    want = render(protos, old_order(table))
    have = table.read_text() if table.exists() else ''
    if want == have:
        return errors
    names = {n for n, _, _ in protos}
    listed = set(old_order(table))
    stale = [f'{n} ({h}) is missing from the table' for n, _, h in protos if n not in listed]
    stale += [f'{n} is in the table but in no header' for n in sorted(listed - names)]
    stale = stale or ['the table differs from the headers (a changed prototype?)']
    return errors + [f'{rel(table)}: error: {e}; run tools/sdk/gen_api_table.py' for e in stale]


def self_test():
    def fail(what, errors=None):
        print(f'self-test: FAIL {what}', *([errors] if errors is not None else []))
        return 1

    if 'fw89_surface_create' not in old_order(TABLE):
        return fail('fw89_surface_create (returns a struct pointer) is not in the table')
    with tempfile.TemporaryDirectory() as tmp:
        inc = Path(tmp) / 'fw89'
        shutil.copytree(INCLUDE, inc)
        table = Path(tmp) / 'fw89_api_table.h'
        table.write_text(render(prototypes(inc)[0], old_order(TABLE)))
        if check(inc, table):
            return fail('a fresh table does not pass --check', check(inc, table))
        new = ('int fw89_self_test_new(int a,\n        int b);\n',
               'const struct fw89_app_definition *fw89_self_test_struct(void);\n')
        with (inc / 'app.h').open('a') as f:
            f.write('\n/* New public functions. */\n' + ''.join(new))
        errors = check(inc, table)
        for name in ('fw89_self_test_new', 'fw89_self_test_struct'):
            if not any(name in e for e in errors):
                return fail(f'--check missed the new function {name}:', errors)
        table.write_text(render(prototypes(inc)[0], old_order(table)))
        if check(inc, table) or old_order(table)[-2:] != ['fw89_self_test_new',
                                                          'fw89_self_test_struct']:
            return fail('the new functions are not appended at the end')
        for bad in ('void (*fw89_self_test_fp(int a))(void);',
                    'int self_test_unprefixed(void);',
                    'int fw89_self_test_attr(void) __attribute__((deprecated));',
                    'int (*fw89_self_test_var)(void);'):
            text = (inc / 'app.h').read_text()
            (inc / 'app.h').write_text(text + bad + '\n')
            errors = check(inc, table)
            (inc / 'app.h').write_text(text)
            if not any(bad in e for e in errors):
                return fail(f'--check passed an unplaceable declaration "{bad}":', errors)
        abi = inc / 'abi.h'
        text = (inc / 'audio.h').read_text()
        grown = text.replace('uint32_t position_ms;', 'uint32_t position_ms, new_field;')
        for changed in (grown, text.replace('int32_t error;', 'int16_t error;')):
            (inc / 'audio.h').write_text(changed)
            errors = check(inc, table)
            if changed == text or not any('FW89_STRUCT_V_PLAYBACK is still' in e for e in errors):
                return fail('--check passed a structure that changed at its version:', errors)
        (inc / 'audio.h').write_text(re.sub(
            r'(FW89_STRUCT_V_PLAYBACK)[ \t]+(\d+)', lambda m: f'{m.group(1)} {int(m.group(2)) + 1}', grown))
        abi.write_text(render_abi(struct_versions(inc)[0], struct_hashes(inc)))
        if check(inc, table):
            return fail('a structure that changed with its version does not pass:', check(inc, table))
        (inc / 'audio.h').write_text(text)
    print('self-test: OK')
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--check', action='store_true')
    p.add_argument('--self-test', action='store_true')
    p.add_argument('--exports-c', type=Path)
    p.add_argument('--exports-txt', type=Path)
    p.add_argument('--slots', action='store_true',
                   help='the exports are the fixed slots of sdk/slots.txt')
    p.add_argument('--firmware-txt', type=Path,
                   help="the firmware-only exports' names, for fw89pkg.py elf --firmware")
    a = p.parse_args()
    if a.self_test:
        return self_test()
    if a.exports_c or a.exports_txt:
        try:
            text, names, fw = render_exports(INCLUDE, LIBC, FIRMWARE, a.slots)
        except ValueError as exc:
            print(exc, file=sys.stderr)
            return 1
        for path, data in ((a.exports_c, text),
                           (a.exports_txt, f'core {VERSION()}\n' + '\n'.join(names) + '\n'),
                           (a.firmware_txt, ''.join(f'{n}\n' for n in fw))):
            if path and (not path.exists() or path.read_text() != data):
                path.write_text(data)
        return 0
    if a.check:
        errors = check(INCLUDE, TABLE)
        for e in errors:
            print(e, file=sys.stderr)
        return 1 if errors else 0
    protos, errors = prototypes(INCLUDE)
    for e in errors:
        print(e, file=sys.stderr)
    if errors:
        return 1
    structs, serrors = struct_versions(INCLUDE)
    for e in serrors:
        print(e, file=sys.stderr)
    if serrors:
        return 1
    hashes = struct_hashes(INCLUDE)
    changed = unversioned_changes(ABI, structs, hashes)
    for e in changed:
        print(e, file=sys.stderr)
    if changed:
        return 1
    TABLE.write_text(render(protos, old_order(TABLE)))
    ABI.write_text(render_abi(structs, hashes))
    print(f'{TABLE.relative_to(ROOT)}: {len(old_order(TABLE))} functions')
    return 0


if __name__ == '__main__':
    sys.exit(main())
