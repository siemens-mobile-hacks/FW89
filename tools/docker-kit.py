#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build generic install files with Docker. No phone backup is required."""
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
    parser.add_argument('--fullflash', action='append', default=[], metavar='[MODEL=]PATH',
                        help='optional stock backup for a phone, or repeat MODEL=PATH')
    parser.add_argument('--board', action='append', choices=kit.BOARDS, type=str.lower,
                        help='choose a shared image (default: all images or detect from backup)')
    parser.add_argument('--kit-help', action='store_true', help='show the kit options in Docker')
    args, rest = parser.parse_known_args()
    output = args.kit.resolve()
    boards = args.board or []
    explicit = {}
    single = False
    for item in args.fullflash:
        model, sep, path = item.partition('=')
        if sep and re.fullmatch('[a-zA-Z0-9]+', model) and not Path(item).is_file():
            if not path:
                parser.error(f'expected MODEL=PATH, got {item!r}')
        else:
            if len(args.fullflash) != 1 or len(boards) > 1:
                parser.error('use MODEL=PATH for multiple phones')
            single = True
            path = item
            model = boards[0] if boards else kit.detect_board(path, parser)
        explicit[model.lower()] = path
    if explicit and not boards:
        boards = list(explicit)
        single = len(boards) == 1
    if (single or not explicit) and not any(option in rest for option in
                          ('--quick', '--sdcard', '--loader-only', '--ram-only', '--emu-only', '--flasher-only')):
        rest.append('--flasher-only')
    rest += [arg for b in boards for arg in ('--board', b)]
    generic = '--flasher-only' in rest or '--ram-only' in rest
    env = {} if generic or single or args.kit_help else kit.load_env(output)
    for board, path in explicit.items():
        env[f'FW89_FULLFLASH_{board.upper()}'] = path

    cmd = ['docker', 'run', '--rm', '--user', f'{os.getuid()}:{os.getgid()}',
           '-v', f'{kit.ROOT}:/fw89']
    # Linked worktrees and their submodules refer to Git metadata by absolute path.
    if (kit.ROOT / '.git').is_file():
        common = subprocess.check_output(
            ['git', 'rev-parse', '--path-format=absolute', '--git-common-dir'],
            cwd=kit.ROOT, text=True).strip()
        cmd.extend(['-v', f'{common}:{common}:ro', '-v', f'{kit.ROOT}:{kit.ROOT}'])

    # Resolve kit.env only on the host. Its original paths need not exist inside Docker.
    cmd.extend(['-e', 'FW89_DOCKER_KIT=1'])
    mounted = {}
    for key, value in env.items():
        if not value or not re.fullmatch(r'FW89_(?:EMU_FULLFLASH|FULLFLASH|AUDIO)_[A-Z0-9]+', key):
            continue
        if '--loader-only' in rest:
            continue
        path = Path(value).expanduser().resolve()
        if not path.is_file():
            parser.error(f'{key}: no such file: {path}')
        if path not in mounted:
            mounted[path] = f'/dumps/{key}.bin'
            cmd.extend(['-v', f'{path}:{mounted[path]}:ro'])
        cmd.extend(['-e', f'{key}={mounted[path]}'])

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
