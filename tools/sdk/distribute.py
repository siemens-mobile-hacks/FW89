#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Export a standalone public SDK from a completed platform build."""
import argparse
import json
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def distribute(build, output):
    sdk = build / 'sdk'
    version = (sdk / 'exports.txt').read_text().splitlines()[0].split()[1]
    prefix = f'fw89-sdk-{version}/'
    config = json.loads((sdk / 'sdk.json').read_text())
    config['include'] = ['include']
    with zipfile.ZipFile(output, 'w', compression=zipfile.ZIP_DEFLATED) as z:
        # Use fixed timestamps and permissions so repeated exports are byte-identical.
        def write(name, data, executable=False):
            info = zipfile.ZipInfo(prefix + name)
            info.create_system = 3
            info.external_attr = (0o100755 if executable else 0o100644) << 16
            z.writestr(info, data, zipfile.ZIP_DEFLATED)

        def add(path, name):
            write(name, path.read_bytes(), path.stat().st_mode & 0o111)

        write('sdk/sdk.json', json.dumps(config, indent=2) + '\n')
        add(sdk / 'exports.txt', 'sdk/exports.txt')
        for path in sorted((sdk / 'include').rglob('*')):
            if path.is_file() and not path.is_relative_to(sdk / 'include/fw89/system'):
                add(path, 'sdk/' + path.relative_to(sdk).as_posix())
        for rel in ('sdk/elf/module.ld', 'sdk/guide.md', 'sdk/README.md',
                    'sdk/migration-1.0.md', 'tools/sdk/fw89pkg.py',
                    'tools/sdk/project.py', 'tools/sdk/elf32.py', 'tools/sdk/layout.py', 'LICENSE',
                    'third_party/nuttx/LICENSE', 'third_party/nuttx/NOTICE'):
            add(ROOT / rel, rel)
        # Build the same prelinker as the firmware build on the developer's host.
        for rel in ('tools/appstore/appstore.py', 'tools/appstore/storetool.c', 'tools/hosttool.py'):
            add(ROOT / rel, rel)
        for lib in ('appstore', 'elfload'):
            for path in sorted((ROOT / 'lib' / lib).rglob('*')):
                if path.is_file() and path.suffix in ('.h', '.c'):
                    add(path, path.relative_to(ROOT).as_posix())
        for path in sorted((ROOT / 'sdk/templates').rglob('*')):
            if path.is_file() and (path.name == 'Makefile' or
                                   path.suffix in ('.mk', '.json', '.c', '.h', '.txt', '.png')):
                add(path, path.relative_to(ROOT).as_posix())
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('output', type=Path)
    print(distribute(**vars(parser.parse_args())))
