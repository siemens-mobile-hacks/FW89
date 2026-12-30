#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Prepare a release manifest and exports and shared packages alongside a kit's core-only .upd89."""
import argparse
import hashlib
import io
import json
import re
import struct
import sys
import tempfile
import tomllib
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent), str(HERE.parent / 'sdk')]
import appstore  # noqa: E402
import fw89pkg  # noqa: E402
import contracts  # noqa: E402
import upd89  # noqa: E402
from sgold import update  # noqa: E402

BASE = 0xa1000000


def migrations(policy, defaults):
    retired = set(policy['retired']['packages'])
    changes = policy['replacements']
    if retired & changes.keys() or defaults & (retired | changes.keys()):
        raise ValueError('conflicting default, retirement or replacement')
    for old in sorted(retired | changes.keys()):
        seen = set()
        new = old
        while new in changes:
            if new in seen:
                raise ValueError(f'cycle at {new}')
            seen.add(new)
            new = changes[new]
        if new not in defaults | retired:
            raise ValueError(f'{old}: missing replacement {new}')
        if not all(re.fullmatch('[a-z0-9._-]{1,31}', x) for x in (old, new)):
            raise ValueError('invalid migration name')
        yield [old, new if new in defaults else None]


def records(image):
    offset = 0
    while offset < len(image):
        raw = memoryview(image)[offset:]
        if raw[1024:1032] != b'FW89APP3' or raw[:4] != bytes(4) or raw[32:36] != b'\xff'*4:
            offset += 4096
            continue
        h = struct.unpack_from('<49I', raw, 1032)
        size, used, kind, meta = h[1], h[2], h[4], h[13]
        if not h[40] or not 4096 <= meta <= used <= size <= len(raw) or size % 4096:
            raise ValueError(f'bad factory record at {offset:#x}')
        name, version, bundle = bytes(raw[h[20]:h[20]+h[21]]).decode().split('\0')[:3]
        mf = bytes(raw[h[22]:h[22]+h[23]]).decode().split('\0')
        low = [x.split('=', 1)[1] for x in mf if x.startswith('sdk-min=')]
        low += [x.split('>=')[1] for x in mf if x.startswith('requires=core>=')]
        if not low:
            low = [x[4:] for x in mf if x.startswith('sdk=')]
        high = next((x[8:] for x in mf if x.startswith('sdk-max=')), '-')
        deps = [x.split('=', 1)[1] for x in mf if x.startswith('requires=')
                and x != 'requires=core' and not x.startswith('requires=core>=')]
        fields = [bundle, name, version or '-', kind, size, h[9], h[7], meta,
                  raw[1208:1224].hex(), max(low or ['0'], key=lambda v: list(map(int, v.split('.')))),
                  high, ','.join(deps) or '-']
        yield fields
        offset += size


def inventory(build):
    folder = build / 'packages'
    packages = [folder / f for f in (folder / 'packages.txt').read_text().splitlines()]
    sdk = (build / 'sdk/exports.txt').read_text().splitlines()[0].split()[1]
    core = appstore.core_description(build / f'fw89-{build.name}.elf', sdk)
    image = bytearray(b'\xff' * (16 << 20))
    report = appstore.install(image, BASE, [(BASE, len(image), 131072, False)], core, packages,
                              extra=[('list',)], managed=True)
    if any(' state ready ' not in x for x in report.splitlines() if x.startswith('module ')):
        raise ValueError(report)
    return sdk, core, image, packages


def encode(obj):
    data = (json.dumps(obj, separators=(',', ':')) + '\n').encode()
    if len(data) > 65536:
        raise ValueError('expected at most 64 KiB per metadata file')
    return data


def component(fields):
    _, name, version, kind, flash, hot, data, meta, receipt, low, high, deps = fields
    return dict(name=name, version=version, kind=kind, flash=flash, hot=hot, data=data,
                metadata=meta, receipt=receipt, sdkMin=low, sdkMax=None if high == '-' else high,
                requires=[] if deps == '-' else deps.split(','))


def export_table(lines):
    table = dict(structures=[], exports=[], internalExports=[])
    for line in lines:
        tag, *row = line.split()
        if tag == 'abi':
            table['structures'].append([row[0], int(row[1]), int(row[2])])
        elif tag in ('export', 'fwexport'):
            table['exports' if tag == 'export' else 'internalExports'].append(row)
        else:
            raise ValueError(f'unknown export row {line}')
    return encode(table)


def generate(build, firmware, policy, previous=None):
    platform = build.name
    data = (build / f'fw89-{platform}.img').read_bytes()
    with zipfile.ZipFile(firmware) as archive:
        lines = archive.read('manifest').decode().splitlines()
        commit = next(x[9:] for x in lines if x.startswith('Version: '))
        files = [x.split()[1:] for x in lines if x.startswith('File: ')]
        parts = [(int(off, 0), archive.read(name)) for off, name in files]
        if parts != (update.parts(data) if platform == 'sgold' else [(upd89.FW_OFFSET, data)]):
            raise ValueError('expected the matching core-only .upd89')
        if platform == 'sgold' and set(x[8:] for x in lines if x.startswith('Layout: ')) != set(update.layouts()):
            raise ValueError('the shared SGOLD update must cover every layout')
    info = (build / 'cmake/ui/gen/fw89_build.h').read_text()
    if f'#define FW89_BUILD_COMMIT "{commit}"' not in info:
        raise ValueError('update version must match the running firmware revision')
    sdk, core, image, packages = inventory(build)
    contract = contracts.snapshot(sdk)
    if previous:
        contracts.compare(json.loads(previous.read_text()), contract)
    (build / 'sdk/contracts.json').write_text(json.dumps(contract, sort_keys=True, indent=2))
    digest = hashlib.sha256(firmware.read_bytes()).hexdigest()
    output = firmware.with_suffix('.release.json')
    exports = export_table(core.splitlines()[4:])
    firmware.with_suffix('.exports.json').write_bytes(exports)
    release = dict(format='FW89/2', platform=platform, channel=None, commit=commit, sdk=sdk,
                   firmware=dict(bytes=firmware.stat().st_size, sha256=digest,
                                 exportsSha256=hashlib.sha256(exports).hexdigest()),
                   packages=[])
    pool = output.parent / 'packages'
    pool.mkdir(exist_ok=True)
    groups = {}
    for fields in records(image):
        groups.setdefault(fields[0], []).append(fields)
    total = used = 0
    defaults = set()
    with tempfile.TemporaryDirectory() as tmp:
        for path in packages:
            data = fw89pkg.as_package(path, tmp)
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                manifest = z.read('manifest')
                man = fw89pkg.package_manifest(manifest)
                index = hashlib.sha256(manifest + z.read('checksums')).hexdigest()
                bundle = man['name']
                names = [Path(m).stem for m in man['bin']]
                parts = groups.pop(bundle)
                if names != [p[1] for p in parts[:len(names)]] or len(parts) != len(names) + bool(man['res']):
                    raise ValueError(f'{bundle}: inconsistent inventory')
            defaults.add(bundle)
            root = hashlib.sha256(data).hexdigest()
            (pool / f'{root}.pkg89').write_bytes(data)
            total += len(data)
            release['packages'].append(dict(id=bundle, sha256=root, bytes=len(data), indexSha256=index,
                                            parts=[component(x) for x in parts]))
    release['migrations'] = list(migrations(tomllib.loads(policy.read_text()), defaults))
    if groups:
        raise ValueError('expected complete defaults')
    manifest = encode(release)
    output.write_bytes(manifest)
    print(f'{platform}: {len(defaults)} packages, {used//1024} KiB installed, {total} bytes on wire, '
          f'{len(manifest)} byte manifest')
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('firmware', type=Path)
    parser.add_argument('--previous', type=Path, help='previous SDK contracts.json')
    parser.add_argument('--policy', type=Path, default=HERE / 'updates.toml')
    generate(**vars(parser.parse_args()))
