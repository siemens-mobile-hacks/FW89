#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build FW89 modules and packages (D111, sdk/guide.md).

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
stay global. The manifest comes from the sources (FW89_CONSOLE, FW89_UI_APP, FW89_LIBRARY) or,
for sources without one, from the options.

A module or package may have a friendly name for the phone's lists, in English: "title"
(FW89_TITLE or --title). The phone shows it in every language; without one, the name. A
package's is its main module's (its first program or app, else its first module): pkg --title
puts it there and into the package manifest.

A program or an app is an .elf, a library an .so. "hidden" (FW89_HIDDEN or --hidden) keeps an app
that only other apps open out of the phone's Apps menu.
"""
import argparse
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

ROOT = HERE.parents[1]
MODULE_LD = ROOT / 'sdk/elf/module.ld'
CROSS = os.environ.get('FW89_CROSS', 'arm-none-eabi-')
NAME = re.compile(r'^[a-z0-9][a-z0-9._-]{0,30}$')
VERSION = re.compile(r'^\d+(\.\d+){0,2}$')
KINDS = ('console', 'ui', 'library')
# What the phone's linker applies (lib/elfload); anything else is refused here first.
RELOCS = {'NONE', 'ABS32', 'TARGET1', 'REL32', 'PC24', 'CALL', 'JUMP24', 'THM_CALL', 'V4BX'}
STACK_MIN, STACK_MAX, STACK_DEFAULT = 4096, 1 << 20, 16384
PACKAGE_FORMAT = '1'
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
    return sdk


def flags(sdk):
    return list(sdk['cflags']) + [f'-isystem{p}' for p in sdk['include']]


def parse_version(text):
    if not VERSION.match(text):
        raise Error(f'version "{text}" is not N[.N[.N]]')
    return tuple(int(x) for x in text.split('.'))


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
                                    not re.fullmatch(r'[0-9]{1,5}\.[0-9]{1,5}', version)):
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
        elif key in ('title', 'hidden') and key in out:
            raise Error(f'{where}: manifest has "{key}" twice (FW89_{key.upper()} or --{key} once)')
        elif key in out:
            raise Error(f'{where}: manifest has "{key}" twice (one FW89_CONSOLE, FW89_UI_APP or '
                        'FW89_LIBRARY per module)')
        else:
            out[key] = value
    for key in ('name', 'version', 'kind', 'entry', 'sdk'):
        if key not in out:
            raise Error(f'{where}: manifest has no "{key}" (FW89_CONSOLE, FW89_UI_APP or '
                        'FW89_LIBRARY, or the --name, --version and --kind options)')
    if not NAME.match(out['name']):
        raise Error(f'{where}: name "{out["name"]}" must be 1-31 of a-z 0-9 . _ - ')
    parse_version(out['version'])
    parse_version(out['sdk'])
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
    if out['extension'] and out['kind'] != 'ui':
        raise Error(f'{where}: file extensions are for UI apps')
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


def objects_of(inputs, tmp):
    """The objects of the inputs and, as a linker takes them, the archive members that define a
    name they need (each archive unpacked into its own directory)."""
    out, members = [], []
    for i, path in enumerate(inputs):
        path = Path(path)
        if path.suffix == '.a':
            where = tmp / f'ar{i}' / path.name
            where.mkdir(parents=True)
            names = run(tool('ar'), 't', path.resolve()).split()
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
        objs = objects_of(args.inputs, tmp)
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
        has_manifest = any(elf32.Elf(p.read_bytes()).section('.fw89.manifest') for p in objs)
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
            raise Error(f'UI entry {man["entry"]} is not a struct fw89_app_def')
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
    out = {'elf': [], 'res': [], 'pkg': []}
    for line in data.decode('utf-8').splitlines():
        key, sep, value = line.partition('=')
        if not sep:
            raise Error(f'package manifest line "{line}" is not key=value')
        if key == 'description' and key in out:
            out[key] += '\n' + value
        elif key in out and isinstance(out[key], list):
            out[key].append(value)
        else:
            out[key] = value
    if out.get('fw89-package') != PACKAGE_FORMAT:
        raise Error('not a FW89 package manifest (fw89-package=1)')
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
    recs = [(k, v) for k, v in manifest_of(elf32.Elf(data)) if k != 'title']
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
    limits = sdk_limits(low, high)
    for key in ('sdk_min', 'sdk_max'):
        if key in obj and obj[key] is None:
            limits.append(key.replace('_', '-') + '=')
    return limits, lines


def write_manifest(z, lines, listing):
    # Phone previews scan just the first KiB for title, size and elf entries.
    try:
        data = ('\n'.join(lines + listing) + '\n').encode()
    except UnicodeEncodeError as exc:
        raise Error('invalid Unicode in package manifest') from exc
    if len(data) > 8192:
        raise Error('package manifest exceeds 8192 bytes')
    z.writestr('manifest', data, zipfile.ZIP_STORED)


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
    main = next((m for m in modules if m[0]['kind'] != 'library'), modules[0] if modules else None)
    if main and titles:
        main[1] = retitle(main[1], titles)
    elif main:
        titles = titles_of(main[0])
    limits, listing = catalog_fields(args)
    lines += [f'{k}={v}' for k, v in titles] + limits
    size_at = len(lines)
    size = 0
    members = []
    for man, data in modules:
        member = man['name'] + extension(man)
        size += installed_size(data, True)
        lines.append(f'elf={member}')
        members.append((member, data))
    for spec in args.res:
        name, sep, src = spec.partition('=')
        if not sep or name.startswith('/') or '..' in name.split('/') or not name:
            raise Error(f'--res "{spec}": NAME=FILE with a relative NAME')
        if '/' in name:
            raise Error(f'--res "{name}": NAME can\'t have a "/": /app/share has no subfolders')
        lines.append(f'res={name}')
        members.append((f'share/{name}', Path(src).read_bytes()))
        if len(f'share/{name}'.encode()) > MEMBER_MAX:
            raise Error(f'--res "{name}": the name is over {MEMBER_MAX - 6} bytes, which the phone refuses')
    if not members:
        raise Error('a package holds at least one module')
    if args.res:
        files = b''.join(data for name, data in members if name.startswith('share/'))
        size += installed_size(files, False)
    lines.insert(size_at, f'size={size}')
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w', zipfile.ZIP_DEFLATED) as z:
        write_manifest(z, lines, listing)
        for name, data in members:
            z.writestr(name, data)
    if len(buf.getvalue()) > PACKAGE_MAX:
        raise Error(f'{len(buf.getvalue())} bytes, over the {PACKAGE_MAX} the phone installs')
    Path(args.output).write_bytes(buf.getvalue())
    if not quiet:
        print(f'{args.output}: {args.name} {args.version}, {len(members)} files')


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
            data = Path(path).read_bytes()
            if data[:4] != b'PK\x03\x04':
                man, _, _ = describe(elf32.Elf(data))
                single = Path(t) / 'single.pkg89'
                build_pkg(argparse.Namespace(output=single, name=man['name'], version=man['version'],
                                             title=None, res=[], elfs=[path],
                                             sdk_min=None, sdk_max=None, catalog=None,
                                             description=None, icon=None, platforms=None, screens=None), quiet=True)
                data = single.read_bytes()
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                man = package_manifest(z.read('manifest'))
                kinds = {describe(elf32.Elf(z.read(n)))[0]['kind'] for n in man['elf']}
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
            z.writestr(f'{name}.pkg89', data)
    if len(buf.getvalue()) > PACKAGE_MAX:
        raise Error(f'{len(buf.getvalue())} bytes, over the {PACKAGE_MAX} the phone installs')
    Path(args.output).write_bytes(buf.getvalue())
    print(f'{args.output}: {args.name} {args.version}, {len(members)} packages')


def info(args):
    data = Path(args.file).read_bytes()
    if data[:4] == b'PK\x03\x04':
        show_package(data, '')
        return
    show(elf32.Elf(data), '')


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
        for member in man['elf']:
            print(f'{indent}  {member}:')
            show(elf32.Elf(z.read(member)), indent + '    ')
        for res in man['res']:
            print(f'{indent}  share/{res}: {z.getinfo("share/" + res).file_size} bytes')
        for member in man['pkg']:
            show_package(z.read(member), indent + '  ')


def show(module, indent):
    man, imports, exports = describe(module)
    for key in ('name', 'version', 'kind', 'entry', 'stack', 'sdk', 'hidden'):
        if key in man:
            print(f'{indent}{key}: {man[key]}')
    for key, value in titles_of(man):
        print(f'{indent}{key}: {value}')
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


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    sub = p.add_subparsers(dest='cmd', required=True)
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
        if args.cmd == 'flags':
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
    except (Error, elf32.ElfError, OSError, zipfile.BadZipFile) as exc:
        print(f'fw89pkg: error: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
