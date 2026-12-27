#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run tools/kit.py with Docker and host fullflash paths."""
import argparse
import os
from pathlib import Path
import re
import subprocess

import kit


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False,
                                     epilog="Other arguments go to tools/kit.py. See --kit-help.")
    parser.add_argument('--kit', type=Path, default=kit.ROOT.parent / 'FW89-hw',
                        help='host kit directory (default: ../FW89-hw beside FW89)')
    parser.add_argument('--fullflash', action='append', default=[], metavar='MODEL=PATH',
                        help='host dump, e.g. EL71=/path/to/phone.bin (repeatable)')
    parser.add_argument('--kit-help', action='store_true', help='show the kit options in Docker')
    args, rest = parser.parse_known_args()
    output = args.kit.resolve()
    env = {} if args.kit_help else kit.load_env(output)
    for item in args.fullflash:
        model, _, path = item.partition('=')
        if not re.fullmatch('[a-zA-Z0-9]+', model) or not path:
            parser.error(f'expected MODEL=PATH, got {item!r}')
        env[f'FW89_FULLFLASH_{model.upper()}'] = path

    cmd = ['docker', 'run', '--rm', '--user', f'{os.getuid()}:{os.getgid()}',
           '-v', f'{kit.ROOT}:/fw89']
    # Linked worktrees and their submodules refer to Git metadata by absolute path.
    if (kit.ROOT / '.git').is_file():
        common = subprocess.check_output(
            ['git', 'rev-parse', '--path-format=absolute', '--git-common-dir'],
            cwd=kit.ROOT, text=True).strip()
        cmd.extend(['-v', f'{common}:{common}:ro', '-v', f'{kit.ROOT}:{kit.ROOT}'])

    for key, value in env.items():
        if not value or not re.fullmatch(r'FW89_(?:EMU_FULLFLASH|FULLFLASH|AUDIO)_[A-Z0-9]+', key):
            continue
        path = Path(value).expanduser().resolve()
        if not path.is_file():
            parser.error(f'{key}: no such file: {path}')
        target = f'/dumps/{key}.bin'
        cmd.extend(['-v', f'{path}:{target}:ro', '-e', f'{key}={target}'])

    if args.kit_help:
        rest = ['--help']
    else:
        output.mkdir(parents=True, exist_ok=True)
        cmd.extend(['-v', f'{output}:/kit'])
    cmd.extend(['fw89-kit', '--kit', '/kit', *rest])
    try:
        build = subprocess.run(['docker', 'build', '-t', 'fw89-kit', str(kit.ROOT)])
    except FileNotFoundError:
        parser.error('docker is required but was not found on PATH')
    if build.returncode:
        raise SystemExit(build.returncode)
    os.execvp('docker', cmd)


if __name__ == '__main__':
    main()
