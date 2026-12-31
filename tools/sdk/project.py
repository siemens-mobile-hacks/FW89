# SPDX-License-Identifier: MIT
"""Read a version 1 fw89.json without running any project code."""
import json
import re
from pathlib import Path


class ProjectError(ValueError):
    pass


def unique(pairs):
    obj = {}
    for key, value in pairs:
        if key in obj:
            raise ProjectError(f'duplicate field {key}')
        obj[key] = value
    return obj


def fields(obj, allowed, where):
    if not isinstance(obj, dict):
        raise ProjectError(f'{where}: expected an object')
    if extra := obj.keys() - set(allowed.split()):
        raise ProjectError(f'{where}: unknown fields {", ".join(sorted(extra))}')


def string(value, where):
    if not isinstance(value, str) or not value.strip() or '\0' in value:
        raise ProjectError(f'{where}: expected nonempty text')
    return value


def strings(values, where):
    if not isinstance(values, list) or not values:
        raise ProjectError(f'{where}: expected a nonempty list')
    return [string(v, where) for v in values]


def inside(root, name):
    path = root / string(name, 'path')
    if Path(name).is_absolute() or '..' in Path(name).parts or not path.resolve().is_relative_to(root):
        raise ProjectError(f'{name}: expected a path inside the project')
    return path


def sources(root, build):
    files = {}
    for pattern in build.get('sources', ['src/**/*.c']):
        inside(root, pattern)
        try:
            paths = sorted(root.glob(pattern))
        except (ValueError, NotImplementedError) as exc:
            raise ProjectError(f'{pattern}: {exc}') from exc
        if not paths:
            raise ProjectError(f'no sources matching {pattern}')
        for path in paths:
            inside(root, str(path.relative_to(root)))
            if not path.is_file() or path.suffix not in ('.c', '.s', '.S'):
                raise ProjectError(f'{path}: expected a C or assembly file')
            files[path] = None
    return files


def resources(root, obj):
    items = obj.get('resources')
    if items is None:
        items = {p.name: str(p.relative_to(root)) for p in sorted((root / 'share').glob('*'))}
    if not isinstance(items, dict) or len(items) > 32:
        raise ProjectError('expected an object mapping up to 32 resource names to files')
    for name, src in items.items():
        if name in ('.', '..') or not re.fullmatch(r'[^/\\=\x00-\x1f]+', name):
            raise ProjectError(f'invalid resource name {name!r}')
        path = inside(root, src)
        if not path.is_file():
            raise ProjectError(f'missing resource {src}')
        yield f'{name}={path}'


def validate_build(root, build, custom, library=False):
    allowed = 'output' if custom else 'sources includes defines'
    fields(build, allowed + (' version' if library else ' commands'), 'build')
    if custom:
        inside(root, build.get('output'))
        return
    for key in ('sources', 'includes'):
        if key in build:
            for pattern in strings(build[key], key):
                inside(root, pattern)
    defines = build.get('defines', {})
    if not isinstance(defines, dict):
        raise ProjectError('expected an object of defines')
    for key, value in defines.items():
        if not re.fullmatch('[A-Za-z_][A-Za-z0-9_]*', key) or type(value) not in (str, int):
            raise ProjectError(f'invalid define {key}')
        if isinstance(value, str) and '\0' in value:
            raise ProjectError(f'invalid define {key}')


def read(root, firmware_root=None):
    try:
        obj = json.loads((root / 'fw89.json').read_text('utf-8'), object_pairs_hook=unique)
    except (ValueError, RecursionError) as exc:
        raise ProjectError(f'fw89.json: {exc}') from exc
    fields(obj, 'schema name version title description authors license homepage categories '
           'screenshots sdk platforms screens icon build libraries resources launcher', 'fw89.json')
    if 'launcher' in obj and type(obj['launcher']) is not bool:
        raise ProjectError('launcher must be a boolean')
    if type(obj.get('schema')) is not int or obj['schema'] != 1:
        raise ProjectError('fw89.json: expected schema 1')
    for key in ('name', 'version', 'title', 'description', 'homepage', 'license'):
        if key in ('name', 'version', 'title') or key in obj:
            value = obj.get(key)
            if key in ('title', 'description') and isinstance(value, dict):
                string(value.get('en'), f'{key}.en')
                for lang, text in value.items():
                    if not re.fullmatch('[a-z]{2}', lang):
                        raise ProjectError(f'invalid language {lang}')
                    string(text, key)
            else:
                string(value, key)
    for key in ('categories', 'platforms', 'screens'):
        if key in obj:
            strings(obj[key], key)
    if 'authors' in obj:
        if not isinstance(obj['authors'], list):
            raise ProjectError('expected an array of authors')
        for author in obj['authors']:
            fields(author, 'name email homepage', 'author')
            string(author.get('name'), 'author.name')
            for value in author.values():
                string(value, 'author')
    build = obj.get('build', {})
    if not isinstance(build, dict):
        raise ProjectError('expected a build object')
    firmware = build.get('firmware') is True
    if firmware:
        package = firmware_root and root.parent == firmware_root / 'packages'
        if (not firmware_root or not (package or root.is_relative_to(firmware_root / 'apps'))
                or root.name != obj['name']):
            raise ProjectError('firmware builds are internal to FW89 apps and packages')
        root = firmware_root
    if 'screenshots' in obj:
        shots = obj['screenshots']
        groups = shots if isinstance(shots, dict) else {'all': shots}
        fields(groups, 'all 240x320 132x176 130x130 128x160', 'screenshots')
        for group in groups.values():
            for name in strings(group, 'screenshots'):
                with inside(root, name).open('rb') as f:
                    if f.read(8) != b'\x89PNG\r\n\x1a\n':
                        raise ProjectError(f'{name}: expected a PNG screenshot')
    fields(obj.get('sdk', {}), 'min max', 'sdk')
    for v in obj.get('sdk', {}).values():
        string(v, 'sdk')
    libs = obj.get('libraries', {})
    if not isinstance(libs, dict) or len(libs) > 7:
        raise ProjectError('expected an object of up to seven bundled libraries')
    if firmware:
        fields(build, 'firmware' if package else 'firmware sources', 'firmware build')
        if libs or 'resources' in obj:
            raise ProjectError('firmware libraries and resources belong to the platform build')
        if not package:
            strings(build.get('sources'), 'sources')
            sources(root, build)
        return obj
    custom = 'commands' in build
    if custom:
        commands = build['commands']
        if not isinstance(commands, list) or not commands:
            raise ProjectError('expected a list of command argument arrays')
        for cmd in commands:
            strings(cmd, 'command')
    validate_build(root, build, custom)
    for lib in libs.values():
        validate_build(root, lib, custom, True)
        string(lib.get('version'), 'library version')
    if 'resources' in obj and not isinstance(obj['resources'], dict):
        raise ProjectError('expected a resources object')
    return obj


def english(value):
    return value['en'] if isinstance(value, dict) else value
