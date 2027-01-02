#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build FW89 modules and packages (D111, sdk/guide.md).

  fw89pkg.py new DIR [--console | --launcher]             start a project
  fw89pkg.py build [DIR] [--sdk DIR]         build a ready-to-install package
  fw89pkg.py check FILE [--sdk DIR]          verify the package and public imports
  fw89pkg.py flags --sdk DIR                 the compiler flags of a module (for a Makefile)
  fw89pkg.py cc --sdk DIR [GCC ARGS...]      arm-none-eabi-gcc with those flags
  fw89pkg.py elf --sdk DIR -o OUT.elf|OUT.so [--name N --version V --kind console|ui|library
                 --entry SYM --stack BYTES --requires P[>=V] --uses P --lib LIB.so --hot LIST --thumb
                 --firmware --title TEXT --hidden --extension EXT] INPUTS...
                                             a relocatable module (ld -r) from objects and
                                             archives, with its manifest and imports
  fw89pkg.py pkg -o OUT.pkg89 --name N --version V [--res NAME=FILE] [--title TEXT] [--description TEXT] [--icon ID] [--platforms IDS] [--screens SIZES] [--catalog FILE] MODULE...
                                             a package: a zip of modules and resources
  fw89pkg.py collect -o OUT.pkg89 --name N --version V [--title TEXT] [--description TEXT] [--icon ID] [--platforms IDS] [--screens SIZES] [--catalog FILE] FILE...
                                             many packages in one file: installing it installs
                                             each of them (a lone module as its own package)
  fw89pkg.py info FILE                       a module's or package's manifest, imports, exports
  fw89pkg.py hot --samples FILE --elf ELF [--budget BYTES] [--module M.elf|M.so] [-o LIST]
                                             choose hot functions from PC samples

DIR is a firmware build's OUT/sdk (tools/fw89.py build makes it): sdk.json with the include paths
and flags, and exports.txt with the names the firmware exports.

A module is ARM code linked with `ld -r` (sdk/elf/module.ld) into one section of each kind:
.text, .fw89.hot, .rodata, .data, .bss, plus .fw89.manifest (NUL-separated key=value records,
fw89/package.h), .fw89.exports (a library's exports) and .fw89.imports (for each name the module
imports, the name and its provider: "core" or a library). Only the entry point and the exports
stay global. The manifest comes from the sources (FW89_CONSOLE_PROGRAM, FW89_APP, FW89_LIBRARY) or,
for sources without one, from the options.

A module or package may have a friendly name for the phone's lists, in English: "title"
(FW89_TITLE or --title). The phone shows it in every language; without one, the name. A
package uses its first program or app in package order. A library-only package uses the library
named after the package, or the first library if none matches. pkg --title puts the title
there and into the package manifest.

A program or an app is an .elf, a library an .so. "hidden" (FW89_HIDDEN_IN_MENU or --hidden) keeps an app
that only other apps open out of the phone's Apps menu.
"""
import argparse
import hashlib
import struct
import zlib
import fnmatch
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import elf32  # noqa: E402
import layout  # noqa: E402
import project  # noqa: E402

ROOT = HERE.parents[1]
MODULE_LD = ROOT / 'sdk/elf/module.ld'
CROSS = os.environ.get('FW89_CROSS', 'arm-none-eabi-')
NAME = re.compile(r'^[a-z0-9][a-z0-9._-]{0,30}$')
VERSION = re.compile(r'^\d+(\.\d+){0,2}$')
KINDS = ('console', 'ui', 'library')
# What the phone's linker applies (lib/elfload); anything else is refused here first.
RELOCS = {'NONE', 'ABS32', 'TARGET1', 'REL32', 'PC24', 'CALL', 'JUMP24', 'THM_CALL', 'V4BX'}
STACK_MIN, STACK_MAX, STACK_DEFAULT = 4096, 1 << 20, 16384
PACKAGE_FORMAT = '2'
STORE_PAGE = 4096  # lib/appstore APPSTORE_PAGE
MEMBER_MAX = 95  # bytes of a member's name (sdk/src/store.c PKG_MEMBER_MAX)
TITLE_MAX = 95  # bytes of UTF-8
PACKAGE_MAX = 8 << 20  # sdk/src/store.c PKG_MAX


class Error(Exception):
    pass


def tool(name):
    return CROSS + name


def run(*cmd, **kw):
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)
    if p.returncode:
        raise Error(f'{Path(cmd[0]).name} failed:\n{p.stderr.strip() or p.stdout.strip()}')
    return p.stdout


def load_sdk(path):
    path = Path(path)
    try:
        sdk = json.loads((path / 'sdk.json').read_text())
        lines = (path / sdk['exports']).read_text().splitlines()
    except (OSError, ValueError, KeyError) as exc:
        raise Error(f'{path}: not an SDK directory (OUT/sdk of a firmware build): {exc}') from exc
    provider, _, version = lines[0].partition(' ')
    if provider != 'core' or not VERSION.match(version):
        raise Error(f'{path / sdk["exports"]}: bad first line "{lines[0]}"')
    sdk['core_version'] = version
    sdk['core_exports'] = set(lines[1:])
    fw = path / 'exports-firmware.txt'
    sdk['firmware_exports'] = set(fw.read_text().split()) if fw.exists() else set()
    sdk['include'] = [str(path / p) for p in sdk['include']]
    if len(sdk['include']) == 1 and sdk['include'][0] == str(path / 'include'):
        sdk['include'].append(run(tool('gcc'), '-print-file-name=include').strip())
    return sdk


def flags(sdk):
    return list(sdk['cflags']) + [f'-isystem{p}' for p in sdk['include']]


def parse_version(text):
    if not VERSION.fullmatch(text):
        raise Error(f'version "{text}" is not N[.N[.N]]')
    parts = tuple(int(x) for x in text.split('.'))
    return parts + (0,) * (3 - len(parts))


def parse_requires(text):
    provider, sep, version = text.partition('>=')
    if not NAME.match(provider) and provider != 'core':
        raise Error(f'requires "{text}": bad provider name')
    if sep:
        parse_version(version)
    return provider, version or None


def manifest_of(module):
    sec = module.section('.fw89.manifest')
    return elf32.records(sec.data) if sec else []


def check_title(value, where):
    if not value or len(value.encode()) > TITLE_MAX or any(ord(c) < 32 for c in value) or \
            value != value.strip():
        raise Error(f'{where}: title "{value}" must be 1-{TITLE_MAX} bytes of text on one line')


def title_records(title, where):
    """The record of --title."""
    if title is None:
        return []
    check_title(title, where)
    return [('title', title)]


def extension(man):
    return '.so' if man['kind'] == 'library' else '.elf'


def sdk_limits(low, high):
    """The package manifest's lines for the App store's SDK limits."""
    for version in (low, high):
        if version is not None and (not isinstance(version, str) or
                                    not re.fullmatch(r'[0-9]{1,5}\.[0-9]{1,5}', version) or
                                    max(parse_version(version)) > 65535):
            raise Error(f'SDK version "{version}" is not N.N')
    if low and high and parse_version(low) > parse_version(high):
        raise Error(f'--sdk-min {low} is newer than --sdk-max {high}')
    return [f'{k}={v}' for k, v in (('sdk-min', low), ('sdk-max', high)) if v]


def titles_of(man):
    return [('title', man['title'])] if 'title' in man else []


def check_manifest(recs, where):
    """The manifest as a dict (requires as a list); raises Error for a bad one."""
    out = {'requires': [], 'uses': [], 'extension': []}
    for key, value in recs:
        if key == 'requires':
            out['requires'].append(parse_requires(value))
        elif key == 'widget':
            ident, sep, rest = value.partition(':')
            size, _, label = rest.partition(':')
            widgets = out.setdefault('widget', [])
            if not sep or not re.fullmatch(r'[a-z0-9_-]{1,15}', ident) or size not in (
                    'small', 'large', 'both') or not 1 <= len(label.encode()) <= 47 or any(
                    ord(c) < 32 for c in label) or len(widgets) >= 8 or any(
                    w.split(':')[0] == ident for w in widgets):
                raise Error(f'{where}: invalid or duplicate widget "{value}"')
            widgets.append(value)
        elif key == 'extension':
            if not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_+-]{0,30}', value):
                raise Error(f'{where}: bad file extension "{value}" (omit the dot)')
            if value.lower() in out[key]:
                raise Error(f'{where}: duplicate file extension "{value}"')
            out[key].append(value.lower())
        elif key == 'uses':
            if not NAME.match(value):
                raise Error(f'{where}: uses "{value}": bad library name')
            out['uses'].append(value)
        elif key in ('title', 'hidden', 'launcher') and key in out:
            raise Error(f'{where}: manifest has "{key}" twice (FW89_{key.upper()} or --{key} once)')
        elif key in out:
            raise Error(f'{where}: manifest has "{key}" twice (one FW89_CONSOLE_PROGRAM, FW89_APP or '
                        'FW89_LIBRARY per module)')
        else:
            out[key] = value
    for key in ('name', 'version', 'kind', 'entry', 'sdk'):
        if key not in out:
            raise Error(f'{where}: manifest has no "{key}" (FW89_CONSOLE_PROGRAM, FW89_APP or '
                        'FW89_LIBRARY, or the --name, --version and --kind options)')
    if not NAME.match(out['name']):
        raise Error(f'{where}: name "{out["name"]}" must be 1-31 of a-z 0-9 . _ - ')
    parse_version(out['version'])
    sdk_limits(out['sdk'], None)
    sdk_limits(out.get('sdk-min'), out.get('sdk-max'))
    if out['kind'] not in KINDS:
        raise Error(f'{where}: kind "{out["kind"]}" is not one of {", ".join(KINDS)}')
    if (out['kind'] == 'library') != (out['entry'] == ''):
        raise Error(f'{where}: a library has no entry point; a program or app has one')
    if 'stack' in out:
        if out['kind'] != 'console' or not out['stack'].isdigit() or \
                not STACK_MIN <= int(out['stack']) <= STACK_MAX:
            raise Error(f'{where}: stack "{out["stack"]}" must be a console program\'s, '
                        f'{STACK_MIN}-{STACK_MAX} bytes')
    if 'title' in out:
        check_title(out['title'], where)
    if 'widget' in out and out['kind'] != 'ui':
        raise Error(f'{where}: widgets are for UI apps')
    if out['extension'] and out['kind'] != 'ui':
        raise Error(f'{where}: file extensions are for UI apps')
    if 'launcher' in out and (out['kind'] != 'ui' or out['launcher'] != '1'):
        raise Error(f'{where}: launcher=1 requires a UI app')
    if 'hidden' in out and (out['kind'] != 'ui' or out['hidden'] != '1'):
        raise Error(f'{where}: hidden is for a UI app')
    for item in out.get('abi', '').split(',') if out.get('abi') else []:
        name, sep, version = item.partition(':')
        if not sep or not name.startswith('fw89_') or not version.isdigit():
            raise Error(f'{where}: bad abi entry "{item}"')
    return out


def manifest_object(args, tmp, sdk):
    """An object with a manifest made from the options."""
    recs = [('name', args.name), ('version', args.version), ('kind', args.kind),
            ('entry', args.entry if args.entry is not None else
             {'console': 'main', 'ui': '', 'library': ''}[args.kind]),
            ('sdk', sdk['core_version'])]
    if args.stack:
        recs.append(('stack', str(args.stack)))
    for req in args.requires:
        parse_requires(req)
        recs.append(('requires', req))
    # Compiled against the SDK's headers, so the structure versions (abi=) are the ones the
    # sources were built with, as FW89_PACKAGE records them.
    src = tmp / 'manifest.c'
    body = ''.join(f'{k}={v}\\0' for k, v in recs)
    src.write_text('#include <fw89/package.h>\n'
                   f'FW89_MANIFEST_RECORD("{body}abi=" FW89_ABI_STRUCTS "\\0");\n')
    obj = tmp / 'manifest.o'
    run(tool('gcc'), *flags(sdk), '-c', '-o', obj, src)
    return obj


def library_exports(path):
    lib = elf32.Elf(Path(path).read_bytes())
    man = check_manifest(manifest_of(lib), path)
    if man['kind'] != 'library':
        raise Error(f'{path}: --lib needs a library module, this is a {man["kind"]}')
    sec = lib.section('.fw89.exports')
    return man['name'], man['version'], set(elf32.strings(sec.data) if sec else [])


def thumb_code(obj):
    """Whether a relocatable object holds Thumb code ($t mapping symbols)."""
    return any(s.name == '$t' or s.name.startswith('$t.') for s in obj.symbols)


def hot_rename(inputs, names, tmp):
    """Copies of the objects with the listed functions' sections renamed into .fw89.hot. An entry
    "obj:PATTERN" takes every code section of the objects that match (fnmatch): an object by its
    file name, an archive's member as ARCHIVE:MEMBER (libjvm.a:Interpreter_arm.o), as the
    image's linker script names the code it keeps in SDRAM."""
    objs = [n[4:] for n in names if n.startswith('obj:')]
    out = []
    for i, path in enumerate(inputs):
        obj = elf32.Elf(path.read_bytes())
        key = (f'{path.parent.name}:{path.name}' if path.parent.parent.name.startswith('ar') and
               path.parent.parent.parent == tmp else path.name)
        if any(fnmatch.fnmatch(key, o) for o in objs):
            renames = [f'--rename-section={x.name}=.fw89.hot{x.name[5:]}' for x in obj.sections
                       if x.name == '.text' or x.name.startswith('.text.')]
        else:
            renames = [f'--rename-section=.text.{n}=.fw89.hot.{n}' for n in names
                       if obj.section(f'.text.{n}')]
        if renames:
            copy = tmp / f'hot{i}-{path.name}'
            run(tool('objcopy'), *renames, path, copy)
            out.append(copy)
        else:
            out.append(path)
    return out


def objects_of(inputs, tmp, sort_members):
    """The objects of the inputs and, as a linker takes them, the archive members that define a
    name they need (each archive unpacked into its own directory)."""
    out, members = [], []
    for i, path in enumerate(inputs):
        path = Path(path)
        if path.suffix == '.a':
            where = tmp / f'ar{i}' / path.name
            where.mkdir(parents=True)
            names = run(tool('ar'), 't', path.resolve()).split()
            if sort_members:
                names.sort()
            run(tool('ar'), 'x', path.resolve(), cwd=where)
            members += [where / n for n in dict.fromkeys(names)]
        else:
            out.append(path)
    if not members:
        return out
    parsed = {m: elf32.Elf(m.read_bytes()) for m in members}
    defined, needed = set(), set()

    def take(elf):
        defined.update(elf.globals())
        needed.update(elf.undefined())
        # A library's exports are its roots: an archive may define them.
        sec = elf.section('.fw89.exports')
        if sec:
            needed.update(elf32.strings(sec.data))
    for path in out:
        take(elf32.Elf(path.read_bytes()))
    while True:
        more = [m for m, elf in parsed.items()
                if m not in out and (needed - defined) & set(elf.globals())]
        if not more:
            return out
        for m in more:
            out.append(m)
            take(parsed[m])


def build_elf(args):
    sdk = load_sdk(args.sdk)
    hot = [line.split()[0] for line in Path(args.hot).read_text().splitlines()
           if line.strip() and not line.startswith('#')] if args.hot else []
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        objs = objects_of(args.inputs, tmp, args.sort_members)
        for path in objs:
            obj = elf32.Elf(path.read_bytes())
            if obj.type != elf32.ET_REL:
                raise Error(f'{path}: not a relocatable object')
            if thumb_code(obj) and not args.thumb:
                raise Error(f'{path}: Thumb code; modules are ARM code (compile with -marm, '
                            'fw89pkg.py flags)')
            for s in obj.symbols:
                if s.type == elf32.STT_TLS:
                    raise Error(f'{path}: thread-local variable {s.name}: not supported')
            for s in obj.sections:
                if s.name.startswith(('.init_array', '.fini_array', '.ctors', '.dtors')):
                    raise Error(f'{path}: {s.name}: constructors are not supported')
        has_manifest = any(key != 'widget' for p in objs
                           for key, _ in manifest_of(elf32.Elf(p.read_bytes())))
        if args.name or args.kind or args.version:
            if has_manifest:
                raise Error('the sources have a manifest (fw89/package.h): no --name, --version '
                            'or --kind')
        if (args.stack or args.requires or args.entry) and not args.kind:
            raise Error('--stack, --requires and --entry go with --name, --version and --kind')
        if args.name or args.kind or args.version:
            if not (args.name and args.kind and args.version):
                raise Error('--name, --version and --kind go together')
            objs.append(manifest_object(args, tmp, sdk))
        named = [(p.parent.name, p.name, p) if p.is_relative_to(tmp) and p.parent != tmp else
                 ('-', '/'.join(p.parts[-3:]) if p.parent != tmp else p.name, p) for p in objs]
        objs = hot_rename(objs, hot, tmp)
        merged = tmp / 'merged.o'
        man = None
        for p in objs:
            recs = manifest_of(elf32.Elf(p.read_bytes()))
            if recs:
                man = (man or []) + recs
        man = check_manifest(man or [], 'module')
        if parse_version(man['sdk'])[0] != parse_version(sdk['core_version'])[0]:
            raise Error(f'module SDK {man["sdk"]} incompatible with core {sdk["core_version"]}')
        roots = [man['entry']] if man['entry'] else []
        exports = set()
        for p in objs:
            sec = elf32.Elf(p.read_bytes()).section('.fw89.exports')
            if sec:
                exports |= set(elf32.strings(sec.data))
        if exports and man['kind'] != 'library':
            raise Error('FW89_EXPORT in a module that is not a library')
        roots += sorted(exports)
        # --force-group-allocation: C++ COMDAT groups (inline functions) become plain input
        # sections, merged like the rest, as in a final link.
        flags = ['-r', '-d', '--force-group-allocation', '--gc-sections',
                 *[f'--undefined={r}' for r in roots]]
        if args.layout_out:
            old = args.layout.read_text() if args.layout and args.layout.exists() else ''
            try:
                places = layout.link_module(
                    tool('ld'), MODULE_LD, [(lib, member, p) for (lib, member, _), p in
                                            zip(named, objs)], flags, merged, old, tmp / 'layout',
                    compact=args.compact_layout)
            except layout.Error as e:
                raise Error(str(e)) from None
            args.layout_out.parent.mkdir(parents=True, exist_ok=True)
            args.layout_out.write_text(places)
        else:
            run(tool('ld'), *flags, '-T', MODULE_LD, '-o', merged, *objs)
        module = elf32.Elf(merged.read_bytes())
        defined = module.globals()
        for r in roots:
            if r not in defined:
                raise Error(f'{r} is not defined in the module')
        entry = defined.get(man['entry']) if man['entry'] else None
        if man['kind'] == 'console' and entry.type != elf32.STT_FUNC:
            raise Error(f'console entry {man["entry"]} is not a function')
        if man['kind'] == 'ui' and entry.type != elf32.STT_OBJECT:
            raise Error(f'UI entry {man["entry"]} is not a struct fw89_app_definition')
        # Providers: a library given with --lib, else the firmware.
        libs = [library_exports(p) for p in args.lib]
        imports = []
        # Names only sections --gc-sections dropped referred to are not imports.
        referenced = {sym.name for rs in module.relocations().values() for (_, _, sym) in rs
                      if not sym.defined and sym.name}
        unreferenced = [n for n in module.undefined() if n not in referenced]
        for name in sorted(referenced):
            provider = next((ln for ln, _, ex in libs if name in ex), None)
            if provider is None and (name in sdk['core_exports'] or
                                     args.firmware and name in sdk['firmware_exports']):
                provider = 'core'
            imports.append((name, provider))
        missing = [n for n, p in imports if p is None]
        if missing:
            raise Error(f'{", ".join(missing)}: exported neither by the firmware nor by a --lib '
                        'library')
        used = {p for _, p in imports if p != 'core'}
        requires = {p: v for p, v in man['requires']}
        for p in sorted(used - set(requires)):
            requires[p] = None
        for (_, rtype, sym) in (r for rs in module.relocations().values() for r in rs):
            kind = elf32.R_ARM.get(rtype, str(rtype))
            if kind not in RELOCS and not args.no_reloc_check:
                raise Error(f'relocation R_ARM_{kind} against {sym.name or "a section"} is not '
                            'supported by the phone\'s linker')
        tail = tmp / 'tail.o'
        imports_bin = b''.join(f'{n}\0{p}\0'.encode() for n, p in imports)
        (tmp / 'imports.bin').write_bytes(imports_bin)
        extra = [('requires', p + (f'>={v}' if v else '')) for p, v in sorted(requires.items())
                 if (p, v) not in man['requires']]
        if args.firmware:
            extra.append(('firmware', '1'))
        extra += [('uses', p) for p in args.uses]
        extra += title_records(args.title, 'module')
        extra += [('extension', ext) for ext in args.extension]
        if args.hidden:
            extra.append(('hidden', '1'))
        extra_bin = b''.join(f'{k}={v}\0'.encode() for k, v in extra)
        sec = module.section('.fw89.manifest')
        (tmp / 'manifest.bin').write_bytes(sec.data + extra_bin)
        keep = roots
        run(tool('objcopy'), '--strip-debug', '--discard-locals',
            *[f'--keep-global-symbol={k}' for k in keep],
            *[f'--strip-symbol={n}' for n in unreferenced],
            '--update-section', f'.fw89.manifest={tmp / "manifest.bin"}',
            '--add-section', f'.fw89.imports={tmp / "imports.bin"}',
            '--set-section-flags', '.fw89.imports=readonly,contents',
            merged, tail)
        result = elf32.Elf(tail.read_bytes())
        check_manifest(manifest_of(result), args.output)
        shutil.copyfile(tail, args.output)
    text = sum(s.size for s in result.sections if s.alloc and s.name in ('.text', '.fw89.hot',
                                                                         '.rodata'))
    print(f'{args.output}: {man["kind"]} {man["name"]} {man["version"]}, {text} bytes of code '
          f'and constants, {len(imports)} imports'
          + (f', {len(exports)} exports' if exports else ''))


def describe(module):
    man = check_manifest(manifest_of(module), 'module')
    sec = module.section('.fw89.imports')
    raw = sec.data.split(b'\0')[:-1] if sec else []
    imports = list(zip([r.decode() for r in raw[0::2]], [r.decode() for r in raw[1::2]]))
    ex = module.section('.fw89.exports')
    return man, imports, elf32.strings(ex.data) if ex else []


def package_manifest(data):
    out = {'bin': [], 'elf': [], 'res': [], 'pkg': [], 'length': []}
    for line in data.decode('utf-8').splitlines():
        key, sep, value = line.partition('=')
        if not sep:
            raise Error(f'package manifest line "{line}" is not key=value')
        if key == 'description' and key in out:
            out[key] += '\n' + value
        elif key in out and isinstance(out[key], list):
            out[key].append(value)
        elif key in out:
            raise Error(f'duplicate manifest field {key}')
        else:
            out[key] = value
    if not data.startswith(b'fw89-package=2\n') or out.get('fw89-package') != PACKAGE_FORMAT:
        raise Error('not a FW89 package manifest (fw89-package=2)')
    for key in ('name', 'version'):
        if key not in out:
            raise Error(f'package manifest has no {key}')
    return out


def installed_size(data, is_module):
    """What a member takes in the apps area, about: its record's head, then what it loads."""
    if is_module:
        data_size = sum(s.size for s in elf32.Elf(data).sections
                        if s.alloc and s.type != elf32.SHT_NOBITS)
    else:
        data_size = len(data)
    return (1 + -(-data_size // STORE_PAGE)) * STORE_PAGE


def retitle(data, titles):
    """The module DATA with TITLES in place of its own title records."""
    fields = dict(titles)
    recs = [(k, v) for k, v in manifest_of(elf32.Elf(data)) if k not in fields]
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        (tmp / 'in.elf').write_bytes(data)
        (tmp / 'manifest.bin').write_bytes(b''.join(f'{k}={v}\0'.encode()
                                                    for k, v in recs + titles))
        run(tool('objcopy'), '--update-section', f'.fw89.manifest={tmp / "manifest.bin"}',
            tmp / 'in.elf', tmp / 'out.elf')
        out = (tmp / 'out.elf').read_bytes()
    check_manifest(manifest_of(elf32.Elf(out)), 'module')
    return out


def catalog_fields(args):
    obj = {}
    if args.catalog is not None:
        try:
            obj = json.loads(args.catalog.read_text(encoding='utf-8'))
        except (ValueError, RecursionError) as exc:
            raise Error(f'{args.catalog}: invalid catalog JSON: {exc}') from exc
    keys = {'description', 'icon', 'platforms', 'screens', 'sdk_min', 'sdk_max'}
    if not isinstance(obj, dict) or obj.keys() - keys:
        raise Error('expected description, icon, platforms, screens, sdk_min or sdk_max')
    for key in keys:
        value = getattr(args, key)
        if value is not None:
            obj[key] = value
    lines = []
    if 'description' in obj:
        text = obj['description']
        if not isinstance(text, str) or '\0' in text:
            raise Error('expected a description string without NUL')
        # Preserve blank lines, including a final newline. Never emit a bare manifest key.
        text = re.sub(r'\r\n|[\r\v\f\x1c-\x1e\x85\u2028\u2029]', '\n', text)
        lines.extend('description=' + part for part in text.split('\n'))
    if 'icon' in obj:
        if type(obj['icon']) is not int or not 0 <= obj['icon'] < 100:
            raise Error('expected icon 0-99')
        lines.append(f'icon={obj["icon"]}')
    for key, allowed in (('platforms', ('sgold2-240x320', 'sgold2-132x176', 'sgold')),
                         ('screens', ('240x320', '132x176', '130x130', '128x160'))):
        if key in obj:
            values = obj[key]
            if not isinstance(values, list) or any(v not in allowed for v in values):
                raise Error(f'expected a list of supported {key}')
            lines.append(key + '=' + ','.join(values))
    low, high = obj.get('sdk_min'), obj.get('sdk_max')
    return sdk_limits(low, high), lines


def write_manifest(z, lines, listing):
    # Phone previews scan just the first KiB for title, size and app entries.
    try:
        data = ('\n'.join(lines + listing) + '\n').encode()
    except UnicodeEncodeError as exc:
        raise Error('invalid Unicode in package manifest') from exc
    if len(data) > 8192:
        raise Error('package manifest exceeds 8192 bytes')
    z.writestr(zipfile.ZipInfo('manifest'), data, zipfile.ZIP_STORED)


BLOCK = 32768


def check_lengths(members):
    blocks = 0
    for name, size in members:
        if size > PACKAGE_MAX:
            raise Error(f'{name}: uncompressed member exceeds {PACKAGE_MAX} bytes')
        blocks += (size + BLOCK - 1) // BLOCK
    if blocks * 32 > 16384:
        raise Error('block checksums exceed 16384 bytes')


def checksums(members):
    return b''.join(hashlib.sha256(data[i:i+BLOCK]).digest()
                    for _, data in members for i in range(0, len(data), BLOCK))


def prelink(bundle, data):
    """One canonical physical origin per module. The installer resolves every import."""
    sys.path.insert(0, str(ROOT / 'tools/appstore'))
    import appstore
    man, imports, _ = describe(elf32.Elf(data))
    sdk = man['sdk']
    if man.get('sdk-min') and parse_version(man['sdk-min'])[0] == parse_version(sdk)[0]:
        sdk = man['sdk-min']
    sdk = max([sdk] + [v for name, v in man['requires'] if name == 'core' and v], key=parse_version)
    if man.get('sdk-max') and parse_version(sdk) > parse_version(man['sdk-max']):
        sdk = man['sdk-max']
    if parse_version(sdk)[0] != parse_version(man['sdk'])[0]:
        raise Error(f'{man["name"]}: bounds exclude the build SDK generation')
    base = 0xa1000000
    core = (f'core-version {sdk}\ncore-id 1\ndata-window 0x9f000000 0x800000\n'
            'hot-window 0x9f800000 0x400000\n')
    core += ''.join(f'export {name} 0xa0080000 0\n' for name, provider in imports if provider == 'core')
    receipt = hashlib.sha256(b'\0' + hashlib.sha256(data).digest()).hexdigest()[:32]
    image = bytearray(b'\xff' * PACKAGE_MAX)
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'module.elf'
        src.write_bytes(data)
        try:
            appstore.install(image, base, [(base, len(image), 131072, False)], core, [],
                             extra=[('receipt', receipt), ('install', str(src), bundle)])
        except RuntimeError as exc:
            raise Error(str(exc)) from exc
    h = struct.unpack_from('<49I', image, 1032)
    meta, veneer = h[13], h[13] + h[18]
    return (struct.pack('<I', base) + image[1024:meta] + image[veneer:veneer+8*h[19]] +
            image[meta:h[2]]), h[1]


def binary_info(data, bundle=None):
    if len(data) < 208 or data[4:12] != b'FW89APP3':
        raise Error('bad binary header')
    h = struct.unpack_from('<49I', data, 12)
    if (zlib.crc32(data[4:204]) != h[48] or not 4096 <= h[13] <= h[2] <= h[1] <= PACKAGE_MAX
            or len(data) != h[2] - 1020 + h[19]*8):
        raise Error('invalid binary size or header checksum')

    def region(offset, size):
        if offset < 1280 or offset + size > h[13]:
            raise Error('invalid binary metadata')
        return data[offset-1020:offset-1020+size]

    fields = check_manifest(elf32.records(region(h[22], h[23])), 'binary')
    if bundle is not None:
        identity = [fields['name'], fields['version'], bundle]
        if region(h[20], h[21]).split(b'\0')[:3] != [v.encode() for v in identity]:
            raise Error('binary name, version or bundle does not match package')
    raw = region(h[26], h[27]).split(b'\0')[:2*h[19]]
    imports = list(zip([r.decode() for r in raw[::2]], [r.decode() for r in raw[1::2]]))
    exports = []
    for off, _, _ in struct.iter_unpack('<III', region(h[28], 12*h[29])):
        exports.append(region(off, h[13]-off).split(b'\0', 1)[0].decode())
    return fields, imports, exports


def build_pkg(args, quiet=False):
    if not NAME.match(args.name):
        raise Error(f'package name "{args.name}" must be 1-31 of a-z 0-9 . _ -')
    parse_version(args.version)
    titles = title_records(args.title, 'package')
    lines = [f'fw89-package={PACKAGE_FORMAT}', f'name={args.name}', f'version={args.version}']
    modules = []
    names = set()
    for path in args.elfs:
        data = Path(path).read_bytes()
        man, _, _ = describe(elf32.Elf(data))
        if man['name'] in names:
            raise Error(f'two modules named {man["name"]}')
        names.add(man['name'])
        modules.append([man, data])
    # A package's own providers must precede their users on a sequential reader.
    ordered = []
    while modules:
        pending = {m[0]['name'] for m in modules}
        ready = [m for m in modules if not any(k in pending for k, _ in m[0]['requires'])]
        if not ready:
            raise Error('cyclic library requirements')
        item = min(ready, key=lambda m: (m[0]['kind'] != 'library', m[0]['name']))
        ordered.append(item)
        modules.remove(item)
    # Pick the same title module when the installed package is exported again.
    main = next((m for m in ordered if m[0]['kind'] != 'library'), None)
    if not main and ordered:
        main = next((m for m in ordered if m[0]['name'] == args.name), ordered[0])
    if main and titles:
        main[1] = retitle(main[1], titles)
    elif main:
        titles = titles_of(main[0])
    limits, listing = catalog_fields(args)
    lines += [f'{k}={v}' for k, v in titles] + limits
    if main and main[0]['kind'] != 'library':
        lines.append('app=' + main[0]['name'])
    size_at = len(lines)
    size = 0
    members = []
    for man, data in ordered:
        bounds = [tuple(line.split('=', 1)) for line in limits if line.startswith('sdk-')]
        if bounds:
            for provider, required in man['requires']:
                if provider == 'core' and required:
                    minimum = dict(bounds).get('sdk-min', required)
                    maximum = dict(bounds).get('sdk-max')
                    if parse_version(minimum) < parse_version(required) or (
                            maximum and parse_version(maximum) < parse_version(required)):
                        raise Error(f'{man["name"]} requires core>={required}, incompatible SDK bounds')
            data = retitle(data, bounds)
        member = 'modules/' + man['name'] + '.bin'
        data, installed = prelink(args.name, data)
        size += installed
        lines.append(f'bin={member}')
        members.append((member, data))
    for spec in sorted(args.res):
        name, sep, src = spec.partition('=')
        if not sep or name.startswith('/') or '..' in name.split('/') or not name:
            raise Error(f'--res "{spec}": NAME=FILE with a relative NAME')
        if '/' in name:
            raise Error(f'--res "{name}": NAME can\'t have a "/": /app/share has no subfolders')
        if any(member == f'share/{name}' for member, _ in members):
            raise Error(f'duplicate resource {name}')
        lines.append(f'res={name}')
        members.append((f'share/{name}', Path(src).read_bytes()))
        if len(f'share/{name}'.encode()) > MEMBER_MAX:
            raise Error(f'--res "{name}": the name is over {MEMBER_MAX - 6} bytes, which the phone refuses')
    if not members or len(ordered) > 8 or len(args.res) > 32:
        raise Error('a package holds at least one file, up to 8 modules and 32 resources')
    check_lengths((name, len(data)) for name, data in members)
    if args.res:
        files = b''.join(data for name, data in members if name.startswith('share/'))
        size += installed_size(files, False)
    lines.insert(size_at, f'size={size}')
    lines += [f'length={len(data)}' for _, data in members]
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w', zipfile.ZIP_DEFLATED) as z:
        write_manifest(z, lines, listing)
        z.writestr(zipfile.ZipInfo('checksums'), checksums(members))
        for name, data in members:
            z.writestr(zipfile.ZipInfo(name), data, zipfile.ZIP_DEFLATED)
    if len(buf.getvalue()) > PACKAGE_MAX:
        raise Error(f'{len(buf.getvalue())} bytes, over the {PACKAGE_MAX} the phone installs')
    Path(args.output).write_bytes(buf.getvalue())
    if not quiet:
        print(f'{args.output}: {args.name} {args.version}, {len(members)} files')


def as_package(path, t):
    data = Path(path).read_bytes()
    if data[:4] != b'PK\x03\x04':
        man, _, _ = describe(elf32.Elf(data))
        single = Path(t) / 'single.pkg89'
        build_pkg(argparse.Namespace(output=single, name=man['name'], version=man['version'],
                                     title=None, res=[], elfs=[path],
                                     sdk_min=None, sdk_max=None, catalog=None,
                                     description=None, icon=None, platforms=None, screens=None), quiet=True)
        data = single.read_bytes()
    return data


def build_collection(args):
    """A .pkg89 of packages. The phone reads the whole file into RAM, and each member where it lies:
    stored, as a .pkg89 is packed already."""
    if not NAME.match(args.name):
        raise Error(f'package name "{args.name}" must be 1-31 of a-z 0-9 . _ -')
    parse_version(args.version)
    lines = [f'fw89-package={PACKAGE_FORMAT}', f'name={args.name}', f'version={args.version}']
    lines += [f'{k}={v}' for k, v in title_records(args.title, 'package')]
    limits, listing = catalog_fields(args)
    lines += limits
    members, libraries, sizes = {}, [], []
    with tempfile.TemporaryDirectory() as t:
        for path in args.files:
            data = as_package(path, t)
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                man = package_manifest(z.read('manifest'))
                kinds = {binary_info(z.read(n))[0]['kind'] for n in man['bin']}
            if man['pkg']:
                raise Error(f'{path}: is a collection of packages itself')
            if man['name'] in members:
                raise Error(f'two packages named {man["name"]}')
            members[man['name']] = data
            sizes.append(int(man.get('size', 0)))
            if kinds == {'library'}:
                libraries.append(man['name'])
    # Libraries first: an app's then links at once instead of waiting for them.
    members = dict(sorted(members.items(), key=lambda m: (m[0] not in libraries, m[0])))
    if all(sizes):
        lines.append(f'size={sum(sizes)}')
    lines += [f'pkg={name}.pkg89' for name in members]
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w', zipfile.ZIP_STORED) as z:
        write_manifest(z, lines, listing)
        for name, data in members.items():
            z.writestr(zipfile.ZipInfo(f'{name}.pkg89'), data)
    if len(buf.getvalue()) > PACKAGE_MAX:
        raise Error(f'{len(buf.getvalue())} bytes, over the {PACKAGE_MAX} the phone installs')
    Path(args.output).write_bytes(buf.getvalue())
    print(f'{args.output}: {args.name} {args.version}, {len(members)} packages')


def info(args):
    data = Path(args.file).read_bytes()
    if data[:4] == b'PK\x03\x04':
        show_package(data, '')
        return
    show(binary_info(data) if data[4:12] == b'FW89APP3' else elf32.Elf(data), '')


def show_package(data, indent):
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        man = package_manifest(z.read('manifest'))
        print(f'{indent}package {man["name"]} {man["version"]}')
        for key, value in titles_of(man):
            print(f'{indent}  {key}: {value}')
        for key in ('sdk-min', 'sdk-max', 'icon', 'platforms', 'screens', 'description'):
            if key in man:
                print(f'{indent}  {key}: {man[key]}')
        if 'catalog.json' in z.namelist():
            print(f'{indent}  catalog.json: {z.read("catalog.json").decode("utf-8", "replace")}')
        if 'size' in man:
            print(f'{indent}  installed: about {int(man["size"]) // 1024} KiB')
        for member in man['bin']:
            print(f'{indent}  {member}:')
            show(binary_info(z.read(member)), indent + '    ')
        for member in man['elf']:
            print(f'{indent}  {member}:')
            show(elf32.Elf(z.read(member)), indent + '    ')
        for res in man['res']:
            print(f'{indent}  share/{res}: {z.getinfo("share/" + res).file_size} bytes')
        for member in man['pkg']:
            show_package(z.read(member), indent + '  ')


def show(module, indent):
    man, imports, exports = module if isinstance(module, tuple) else describe(module)
    for key in ('name', 'version', 'kind', 'entry', 'stack', 'sdk', 'hidden', 'launcher'):
        if key in man:
            print(f'{indent}{key}: {man[key]}')
    for key, value in titles_of(man):
        print(f'{indent}{key}: {value}')
    for widget in man.get('widget', []):
        print(f'{indent}widget: {widget}')
    for ext in man['extension']:
        print(f'{indent}extension: {ext}')
    for p, v in man['requires']:
        print(f'{indent}requires: {p}' + (f' >= {v}' if v else ''))
    for p in man['uses']:
        print(f'{indent}uses: {p}')
    by = {}
    for n, p in imports:
        by.setdefault(p, []).append(n)
    for p, names in sorted(by.items()):
        print(f'{indent}imports from {p}: {" ".join(names)}')
    if exports:
        print(f'{indent}exports: {" ".join(exports)}')


def functions_of(elf):
    """[(start, end, name)] of the function symbols of an ELF, sorted."""
    funcs = []
    for s in elf.symbols:
        if s.type == elf32.STT_FUNC and s.defined and s.size:
            start = s.value & ~1
            funcs.append((start, start + s.size, s.name))
    return sorted(funcs)


def choose_hot(samples, image, module=None, budget=None):
    """[(name, samples, size)] of the hottest functions, hottest first, up to BUDGET bytes of
    code. A sample is an address in IMAGE (the ELF the samples were taken against) or a
    function name. Only functions of MODULE (if given) are chosen, and never one it keeps cold
    (FW89_COLD: .text.unlikely) or already marks hot (FW89_HOT)."""
    funcs = functions_of(image)
    starts = [f[0] for f in funcs]
    counts = {}
    import bisect
    for addr, n in samples:
        if isinstance(addr, str):
            counts[addr] = counts.get(addr, 0) + n
            continue
        i = bisect.bisect_right(starts, addr) - 1
        if i >= 0 and funcs[i][0] <= addr < funcs[i][1]:
            counts[funcs[i][2]] = counts.get(funcs[i][2], 0) + n
    size = {name: end - start for start, end, name in funcs}
    allowed = None
    if module is not None:
        allowed, cold = set(), set()
        for s in module.sections:
            if s.name.startswith('.text.unlikely.') or s.name.startswith('.text.cold.'):
                cold.add(s.name.split('.', 3)[-1])
            elif s.name.startswith('.text.') and s.alloc:
                allowed.add(s.name[len('.text.'):])
        allowed -= cold
        for f in functions_of(module):
            size.setdefault(f[2], f[1] - f[0])
    out, used = [], 0
    for name, n in sorted(counts.items(), key=lambda kv: (-kv[1], kv[0])):
        if allowed is not None and name not in allowed:
            continue
        bytes_ = size.get(name, 0)
        if budget is not None and used + bytes_ > budget:
            continue
        used += bytes_
        out.append((name, n, bytes_))
    return out


def read_samples(path):
    out = []
    for line in Path(path).read_text().splitlines():
        parts = line.split('#')[0].split()
        if not parts:
            continue
        count, what = (int(parts[0]), parts[1]) if len(parts) == 2 else (1, parts[0])
        try:
            out.append((int(what, 16), count))
        except ValueError:
            out.append((what, count))
    return out


def hot(args):
    image = elf32.Elf(Path(args.elf).read_bytes())
    module = None
    if args.module:
        module = elf32.Elf(Path(args.module).read_bytes())
    chosen = choose_hot(read_samples(args.samples), image, module, args.budget)
    total = sum(n for _, n in read_samples(args.samples))
    lines = ['# fw89pkg.py hot: function, samples, bytes (hottest first)']
    lines += [f'{name} {n} {size}' for name, n, size in chosen]
    text = '\n'.join(lines) + '\n'
    if args.output:
        Path(args.output).write_text(text)
    else:
        sys.stdout.write(text)
    share = sum(n for _, n, _ in chosen)
    print(f'hot: {len(chosen)} functions, {sum(s for _, _, s in chosen)} bytes, '
          f'{100 * share / max(total, 1):.1f} % of {total} samples', file=sys.stderr)


def project_sdk(path):
    if path:
        return Path(path)
    if os.getenv('FW89_SDK'):
        return Path(os.environ['FW89_SDK'])
    for candidate in [ROOT / 'sdk', ROOT / 'build/sgold2-240x320/sdk', ROOT / 'build/sgold/sdk']:
        if (candidate / 'sdk.json').exists():
            return candidate
    raise Error('SDK not found. Set FW89_SDK or use --sdk DIR')


def create_project(args):
    name = args.directory.name
    if not NAME.fullmatch(name) or name == 'core':
        raise Error('use a package name for the directory (1-31 lowercase letters, digits, dots, _ or -)')
    template, filename = ('console', 'hello.c') if args.console else ('ui-app', 'counter.c')
    if args.launcher:
        template, filename = 'launcher', 'src/main.c'
    (args.directory / 'src').mkdir(parents=True)
    shutil.copyfile(ROOT / 'sdk/templates' / template / filename, args.directory / 'src/main.c')
    manifest = dict(schema=1, name=name, version='1.0', title=name.title())
    if args.launcher:
        manifest['launcher'] = True
    (args.directory / 'fw89.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'Created {name}. Run fw89pkg.py build {args.directory}')


def compile_project_module(root, sdk, config, folder, name, version, title, build, libraries):
    options = [f'-DFW89_APP_NAME="{name}"', f'-DFW89_APP_VERSION="{version}"']
    if title:
        options.append('-DFW89_APP_TITLE=' + json.dumps(title, ensure_ascii=False))
    for directory in build.get('includes', ['src'] if (root / 'src').is_dir() else []):
        path = project.inside(root, directory)
        if not path.is_dir():
            raise Error(f'{directory}: include directory does not exist')
        options.append(f'-I{path}')
    for key, value in build.get('defines', {}).items():
        if key in ('FW89_APP_NAME', 'FW89_APP_VERSION', 'FW89_APP_TITLE'):
            raise Error(f'{key} comes from fw89.json')
        options.append(f'-D{key}={json.dumps(value, ensure_ascii=False)}')
    objs = []
    for i, path in enumerate(project.sources(root, build)):
        obj = folder / f'{name}.{i}.o'
        run(tool('gcc'), *flags(config), '-Wall', '-Wextra', *options, '-c', path, '-o', obj)
        objs.append(str(obj))
    dest = folder / (name + ('.so' if 'version' in build else '.elf'))
    links = [arg for lib in libraries for arg in ('--lib', str(lib))]
    if main(['elf', '--sdk', str(sdk), '-o', str(dest), *links, *objs]):
        raise Error(f'{name}: module build failed')
    return dest


def verify_modules(modules, obj):
    libraries = obj.get('libraries', {})
    exports = {}
    required = []
    for name, path in modules.items():
        man, imports, symbols = describe(elf32.Elf(path.read_bytes()))
        version = libraries[name]['version'] if name in libraries else obj['version']
        if (man['name'], man['version']) != (name, version):
            raise Error(f'{path}: expected {name} {version}, got {man["name"]} {man["version"]}')
        if name == obj['name'] and 'launcher' in obj and obj['launcher'] != ('launcher' in man):
            raise Error(f'{name}: launcher in fw89.json disagrees with FW89_LAUNCHER')
        if (man['kind'] == 'library') != (name in libraries) or 'firmware' in man:
            raise Error(f'{name}: expected one public app or console program and only libraries beside it')
        exports[name] = set(symbols)
        required.append((man, imports))
    for man, imports in required:
        for provider, minimum in man['requires']:
            if provider == 'core':
                continue
            if provider not in libraries or (minimum and
                    parse_version(libraries[provider]['version']) < parse_version(minimum)):
                raise Error(f'{man["name"]}: missing bundled library {provider} >= {minimum or "any"}')
        for symbol, provider in imports:
            if provider != 'core' and (provider not in libraries or symbol not in exports[provider]):
                raise Error(f'{man["name"]}: missing bundled export {provider}.{symbol}')


def build_firmware_project(args, sdk, obj):
    """Keep private exports, generated sources and board-specific libraries in CMake."""
    name = obj['name']
    if args.no_commands:
        raise Error('firmware builds require CMake commands')
    if args.modules_dir:
        raise Error('firmware builds keep modules in the platform build directory')
    cmake = sdk.parent / 'cmake'
    if not (cmake / 'CMakeCache.txt').is_file():
        raise Error('expected a configured FW89 platform build, use tools/fw89.py build first')
    target = f'fw89_package_{name}'
    if subprocess.run(['cmake', '--build', cmake, '--target', target]).returncode:
        raise Error(f'{target} failed or this app is built into the image on this board')
    packages = sdk.parent / 'packages'
    out = args.output or args.directory / f'{name}.pkg89'
    out.parent.mkdir(parents=True, exist_ok=True)
    bundled = packages / f'{name}.pkg89'
    if bundled.exists():
        if bundled.resolve() != out.resolve():
            shutil.copyfile(bundled, out)
    else:
        module = packages / f'{name}.so'
        if not module.is_file():
            module = packages / f'{name}.elf'
        if main(['pkg', '--name', name, '--version', obj['version'], '--title',
                 project.english(obj['title']), '-o', str(out), str(module)]):
            raise Error(f'{name}: firmware packaging failed')


def build_manifest(args, sdk):
    root = args.directory.resolve()
    obj = project.read(root, ROOT)
    name, version = obj['name'], obj['version']
    libs, build = obj.get('libraries', {}), obj.get('build', {})
    if name in libs:
        raise Error(f'{name}: app and library names must differ')
    for key, spec in [(name, obj), *libs.items()]:
        if not NAME.fullmatch(key) or key == 'core':
            raise Error(f'invalid module name {key!r}')
        parse_version(spec['version'])
    title = project.english(obj['title'])
    check_title(title, 'fw89.json')
    limits = obj.get('sdk', {})
    config = load_sdk(sdk)
    output = args.output or root / f'{name}.pkg89'
    pkg = argparse.Namespace(name=name, version=version, title=title, catalog=None,
                             description=project.english(obj.get('description')), icon=obj.get('icon'),
                             platforms=obj.get('platforms'), screens=obj.get('screens'),
                             sdk_min=limits.get('min'), sdk_max=limits.get('max'))
    catalog_fields(pkg)
    current = parse_version(config['core_version'])
    if (pkg.sdk_min and current < parse_version(pkg.sdk_min)) or (
            pkg.sdk_max and current > parse_version(pkg.sdk_max)):
        raise Error(f'{name}: incompatible with SDK {config["core_version"]}')
    if build.get('firmware'):
        return build_firmware_project(args, sdk, obj)
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        modules = {}
        specs = [*libs.items(), (name, build)]
        if 'commands' in build:
            if args.no_commands:
                raise Error('project commands disabled by --no-commands')
            env = dict(os.environ, FW89=str(ROOT), FW89_SDK=str(sdk), FW89_APP_NAME=name,
                       FW89_APP_VERSION=version, FW89_APP_TITLE=title, FW89PKG=str(HERE / 'fw89pkg.py'))
            for key in ('MAKEFLAGS', 'MFLAGS', 'MAKELEVEL'):
                env.pop(key, None)
            for command in build['commands']:
                result = subprocess.run(command, cwd=root, env=env)
                if result.returncode:
                    raise Error(f'{command[0]} exited with status {result.returncode}')
            for key, spec in specs:
                modules[key] = project.inside(root, spec['output'])
        else:
            for key, spec in specs:
                modules[key] = compile_project_module(root, sdk, config, tmp, key,
                                                      spec.get('version', version),
                                                      title if key == name else None, spec, modules.values())
        verify_modules(modules, obj)
        pkg.elfs = list(modules.values())
        pkg.res = list(project.resources(root, obj))
        pkg.output = tmp / 'output.pkg89'
        build_pkg(pkg, quiet=True)
        check_package(pkg.output.read_bytes(), config)
        output.parent.mkdir(parents=True, exist_ok=True)
        if args.modules_dir:
            args.modules_dir.mkdir(parents=True, exist_ok=True)
            for key, path in modules.items():
                dest = args.modules_dir / (key + ('.so' if key in libs else '.elf'))
                if dest.resolve() != path.resolve():
                    shutil.copyfile(path, dest)
        shutil.copyfile(pkg.output, output)
        print(f'{output}: {name} {version}')


def build_project(args):
    sdk = project_sdk(args.sdk).resolve()
    if (args.directory / 'fw89.json').exists():
        return build_manifest(args, sdk)
    # Compatibility with projects created before fw89.json.
    src = sorted(args.directory.glob('*.c'))
    if not src:
        raise Error('expected C sources with FW89_APP, FW89_LIBRARY or FW89_CONSOLE_PROGRAM')
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        objs = []
        for path in src:
            obj = tmp / (path.stem + '.o')
            run(tool('gcc'), *flags(load_sdk(sdk)), '-Wall', '-Wextra', '-c', path, '-o', obj)
            objs.append(str(obj))
        module = tmp / 'app.elf'
        if main(['elf', '--sdk', str(sdk), '-o', str(module), *objs]):
            raise Error('module build failed')
        man, _, _ = describe(elf32.Elf(module.read_bytes()))
        out = args.output or args.directory / (man['name'] + '.pkg89')
        pkg = ['pkg', '--name', man['name'], '--version', man['version'], '-o', str(out)]
        listing = args.directory / 'catalog.json'
        if listing.is_file():
            pkg += ['--catalog', str(listing)]
        for path in sorted((args.directory / 'share').glob('*')):
            pkg += ['--res', f'{path.name}={path}']
        if main([*pkg, str(module)]):
            raise Error('package build failed')


def check_package(data, sdk, inner=False):
    if len(data) > PACKAGE_MAX:
        raise Error(f'package exceeds {PACKAGE_MAX} bytes')
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        if z.getinfo('manifest').file_size > 8192:
            raise Error('package manifest exceeds 8192 bytes')
        if any(len(info.filename.encode()) > MEMBER_MAX or info.file_size > PACKAGE_MAX
               or info.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)
               for info in z.infolist()):
            raise Error('unsupported or oversized ZIP member')
        man = package_manifest(z.read('manifest'))
        payload = [*man['bin'], *('share/' + n for n in man['res'])]
        expected = ['manifest', *man['pkg']] if man['pkg'] else ['manifest', 'checksums', *payload]
        if z.namelist() != expected or len(set(expected)) != len(expected):
            raise Error('archive members and manifest differ or contain duplicates')
        if man['elf'] or (not man['pkg'] and not payload):
            raise Error('expected prelinked .bin modules')
        if payload:
            if len(man['bin']) > 8 or len(man['res']) > 32:
                raise Error('a package holds up to 8 modules and 32 resources')
            check_lengths((n, z.getinfo(n).file_size) for n in payload)
            if (any(z.getinfo(n).compress_type for n in ('manifest', 'checksums')) or
                    [str(z.getinfo(n).file_size) for n in payload] != man['length'] or
                    checksums([(n, z.read(n)) for n in payload]) != z.read('checksums')):
                raise Error('invalid lengths or block checksums')
        if man['pkg'] and (inner or payload):
            raise Error('a collection can only hold individual packages')
        for name in man['pkg']:
            check_package(z.read(name), sdk, True)
        for name in man['bin']:
            fields, imports, _ = binary_info(z.read(name), man['name'])
            if name != f'modules/{fields["name"]}.bin':
                raise Error(f'{name}: binary name does not match member')
            for symbol, provider in imports:
                if provider == 'core' and symbol not in sdk['core_exports']:
                    raise Error(f'{name}: {symbol} is absent from the public SDK')
            low = [m['sdk-min'] for m in (fields, man) if 'sdk-min' in m]
            low += [v for p, v in fields['requires'] if p == 'core' and v]
            if not low:
                low.append(fields['sdk'])
            high = [v for v in (man.get('sdk-max'), fields.get('sdk-max')) if v]
            version = parse_version(sdk['core_version'])
            if any(parse_version(v) > version for v in low) or any(parse_version(v) < version for v in high):
                raise Error(f'{name}: incompatible with SDK {sdk["core_version"]}')


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    sub = p.add_subparsers(dest='cmd', required=True)
    sp = sub.add_parser('new', help='create a UI app or console project')
    sp.add_argument('directory', type=Path)
    kind = sp.add_mutually_exclusive_group()
    kind.add_argument('--console', action='store_true')
    kind.add_argument('--launcher', action='store_true')
    sp = sub.add_parser('build', help='compile a C project and package it')
    sp.add_argument('directory', type=Path, nargs='?', default=Path('.'))
    sp.add_argument('--modules-dir', type=Path, help='also keep linked modules here')
    sp.add_argument('--no-commands', action='store_true', help='refuse custom project commands')
    sp.add_argument('--sdk')
    sp.add_argument('-o', '--output', type=Path)
    sp = sub.add_parser('check', help='validate the package and its imports against the public SDK')
    sp.add_argument('file', type=Path)
    sp.add_argument('--sdk')
    sp = sub.add_parser('flags')
    sp.add_argument('--sdk', required=True)
    sub.add_parser('cc', help='arm-none-eabi-gcc with the flags: cc --sdk DIR [GCC ARGS...]')
    sp = sub.add_parser('elf')
    sp.add_argument('--sdk', required=True)
    sp.add_argument('-o', '--output', required=True)
    sp.add_argument('--name')
    sp.add_argument('--version')
    sp.add_argument('--kind', choices=KINDS)
    sp.add_argument('--entry')
    sp.add_argument('--stack', type=int)
    sp.add_argument('--lib', action='append', default=[])
    sp.add_argument('--requires', action='append', default=[])
    sp.add_argument('--uses', action='append', default=[], metavar='LIB',
                    help='a library it opens by itself while it runs, without linking to it')
    sp.add_argument('--layout', type=Path, help='everything at the place this file has for it')
    sp.add_argument('--compact-layout', action='store_true',
                    help='repack if removed sections leave at least 8 KiB of holes')
    sp.add_argument('--layout-out', type=Path, help='write the places here (tools/sdk/layout.py)')
    sp.add_argument('--hot')
    sp.add_argument('--sort-members', action='store_true', help='read each archive in member name order')
    sp.add_argument('--thumb', action='store_true', help='allow Thumb code (smaller, slower)')
    sp.add_argument('--firmware', action='store_true',
                    help="FW89's own package: may import the firmware-only names (D131)")
    sp.add_argument('--no-reloc-check', action='store_true', help=argparse.SUPPRESS)
    sp.add_argument('--title', help='the friendly name shown on the phone, in English')
    sp.add_argument('--extension', action='append', default=[], help='file extension without dot')
    sp.add_argument('--hidden', action='store_true', help="a UI app that the Apps menu doesn't list")
    sp.add_argument('inputs', nargs='+', type=Path)
    sp = sub.add_parser('pkg')
    sp.add_argument('-o', '--output', required=True)
    sp.add_argument('--name', required=True)
    sp.add_argument('--version', required=True)
    sp.add_argument('--res', action='append', default=[])
    sp.add_argument('--title', help="the friendly name, into the main module's manifest")
    sp.add_argument('elfs', nargs='+')
    sp = sub.add_parser('collect')
    sp.add_argument('-o', '--output', required=True)
    sp.add_argument('--name', required=True)
    sp.add_argument('--version', required=True)
    sp.add_argument('--title')
    sp.add_argument('files', nargs='+')
    for sp in (sub.choices['pkg'], sp):
        sp.add_argument('--catalog', type=Path, metavar='FILE',
                        help='read manifest defaults from a JSON file')
        sp.add_argument('--description', help='App store text, including line breaks')
        sp.add_argument('--icon', type=int, help='FW89 icon ID (0-99)')
        sp.add_argument('--platforms', type=lambda s: [p.strip() for p in s.split(',')] if s else [],
                        help='comma-separated platform IDs')
        sp.add_argument('--screens', type=lambda s: [v.strip() for v in s.split(',')] if s else [],
                        help='comma-separated display sizes, e.g. 132x176,130x130')
        sp.add_argument('--sdk-min', help='the oldest SDK the App store offers it to '
                        '(otherwise from its modules)')
        sp.add_argument('--sdk-max', help='the newest SDK the App store offers it to')
    sp = sub.add_parser('info')
    sp.add_argument('file')
    sp = sub.add_parser('hot')
    sp.add_argument('--samples', required=True)
    sp.add_argument('--elf', required=True)
    sp.add_argument('--module')
    sp.add_argument('--budget', type=int)
    sp.add_argument('-o', '--output')
    argv = sys.argv[1:] if argv is None else argv
    if argv[:1] == ['cc']:
        if len(argv) < 2 or not argv[1].startswith('--sdk'):
            print('fw89pkg: error: cc --sdk DIR [GCC ARGS...]', file=sys.stderr)
            return 2
        sdk_dir, rest = (argv[1].partition('=')[2], argv[2:]) if '=' in argv[1] else \
            (argv[2] if len(argv) > 2 else '', argv[3:])
        try:
            sdk = load_sdk(sdk_dir)
        except Error as exc:
            print(f'fw89pkg: error: {exc}', file=sys.stderr)
            return 1
        return subprocess.call([tool('gcc'), *flags(sdk), *rest])
    args = p.parse_args(argv)
    try:
        if args.cmd == 'new':
            create_project(args)
        elif args.cmd == 'build':
            build_project(args)
        elif args.cmd == 'check':
            check_package(args.file.read_bytes(), load_sdk(project_sdk(args.sdk)))
            print(f'{args.file}: OK')
        elif args.cmd == 'flags':
            print(' '.join(flags(load_sdk(args.sdk))))
        elif args.cmd == 'elf':
            if args.stack and args.kind != 'console':
                raise Error('--stack is for console programs (--kind console)')
            build_elf(args)
        elif args.cmd == 'pkg':
            build_pkg(args)
        elif args.cmd == 'collect':
            build_collection(args)
        elif args.cmd == 'info':
            info(args)
        elif args.cmd == 'hot':
            hot(args)
    except (Error, project.ProjectError, elf32.ElfError, OSError, zipfile.BadZipFile, KeyError, UnicodeError) as exc:
        print(f'fw89pkg: error: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
