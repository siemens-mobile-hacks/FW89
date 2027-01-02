#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Makes and lists firmware update files, .upd89 (doc/updates.md).

  upd89.py pack --name NAME --version V [--description TEXT] [--image ID]... [--layout L]... -o OUT.upd89 OFFSET=FILE...
  upd89.py list FILE.upd89

OFFSET is where the file goes in the phone's flash, from its start: 0x80000 for the
FW89_<PHONE>_From_0008.bin a build makes. The image id an update is for is taken from that file's
header if --image doesn't say it. An SGOLD's image is packed by tools/sgold/update.py, which names the
flash layouts it is for.
"""
import argparse
import re
import sys
import zipfile
from pathlib import Path

import image_files

FW_OFFSET = 0x80000
MANIFEST = 'manifest'
MANIFEST_MAX = 8192
FILES_MAX = 16
LIMITS = {'name': 63, 'version': 31, 'description': 511}
SDK = Path(__file__).resolve().parents[1] / 'sdk/include/fw89/version.h'


class UpdateError(Exception):
    pass


def image_id(data):
    """The board id in a FW89 image's header (tools/fw89img/README.md), or None."""
    if data[0x3C:0x44] != b'CJKTFW89':
        return None
    return data[0x54:0x5C].rstrip(b'\0').decode('ascii')


def sdk_version():
    """The SDK of this tree, as "1.2"."""
    return '.'.join(re.search(rf'FW89_SDK_VERSION_{part} (\d+)', SDK.read_text())[1]
                    for part in ('MAJOR', 'MINOR'))


def manifest(name, version, description, images, files, layouts=(), sdk=None):
    for key, text in (('name', name), ('version', version)):
        if not text.strip() or '\n' in text:
            raise UpdateError(f'{key}: one line of text, please')
    for key, text in (('name', name), ('version', version), ('description', description)):
        if len(text.encode()) > LIMITS[key]:
            raise UpdateError(f'{key}: longer than {LIMITS[key]} bytes')
    lines = [f'Name: {name}', f'Version: {version}']
    lines += [f'Description: {line}' for line in description.splitlines()]
    lines += [f'SDK: {sdk}'] if sdk else []
    lines += [f'Image: {i}' for i in images]
    lines += [f'Layout: {i}' for i in layouts]
    lines += [f'File: {offset:#x} {member}' for offset, member, _ in files]
    text = '\n'.join(lines) + '\n'
    if len(text.encode()) > MANIFEST_MAX:
        raise UpdateError('the manifest is too long')
    return text


def pack(out, name, version, description, images, parts, layouts=(), sdk=None):
    """PARTS: (offset, path or bytes) pairs. SDK: the firmware's, if it isn't of this tree."""
    files, end, firmware = [], 0, False
    if not parts or len(parts) > FILES_MAX:
        raise UpdateError(f'1 to {FILES_MAX} files')
    for offset, path in sorted(parts, key=lambda p: p[0]):
        data = path if isinstance(path, bytes) else Path(path).read_bytes()
        path = f'{offset:#x}' if isinstance(path, bytes) else path
        if not data:
            raise UpdateError(f'{path}: empty')
        if offset % 2:
            raise UpdateError(f'{offset:#x}: odd')
        if offset < end:
            raise UpdateError(f'{path}: overlaps the file before it')
        end = offset + len(data)
        found = image_id(data)
        if offset == FW_OFFSET and not found:
            raise UpdateError(f'{path}: not a FW89 image')
        if offset == FW_OFFSET:
            firmware = True
            images = images or [found]
        files.append((offset, f'{offset:08x}.bin', data))
    text = manifest(name, version, description, images, files, layouts,
                    (sdk or sdk_version()) if firmware else None)
    tmp = Path(f'{out}.part')
    with zipfile.ZipFile(tmp, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for member, data in [(MANIFEST, text.encode())] + [f[1:] for f in files]:
            # A fixed date: the same input makes the same file.
            z.writestr(zipfile.ZipInfo(member, (2026, 1, 1, 0, 0, 0)), data,
                       zipfile.ZIP_DEFLATED, 9)
    tmp.replace(out)
    return text


def show(path):
    with zipfile.ZipFile(path) as z:
        print(z.read(MANIFEST).decode(), end='')
        for i in z.infolist():
            if i.filename != MANIFEST:
                print(f'# {i.filename}: {i.file_size} bytes, {i.compress_size} packed')


def part(text):
    offset, sep, path = text.partition('=')
    if not sep:
        raise argparse.ArgumentTypeError('OFFSET=FILE')
    return int(offset, 0), path


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    c = sub.add_parser('pack')
    c.add_argument('--name', required=True)
    c.add_argument('--version', required=True)
    c.add_argument('--description', default='')
    c.add_argument('--image', action='append', default=[])
    c.add_argument('--layout', action='append', default=[],
                   help='an SGOLD flash layout the update is for (doc/storage.md)')
    c.add_argument('-o', '--out', required=True)
    c.add_argument('parts', nargs='+', type=part, metavar='OFFSET=FILE')
    sub.add_parser('list').add_argument('file')
    a = p.parse_args()
    try:
        if a.cmd == 'pack':
            image_files.check_outputs([a.out], [path for _, path in a.parts])
            print(pack(a.out, a.name, a.version, a.description, a.image, a.parts,
                       a.layout), end='')
        else:
            show(a.file)
    except (UpdateError, ValueError, OSError, zipfile.BadZipFile, KeyError) as exc:
        print(f'upd89: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
