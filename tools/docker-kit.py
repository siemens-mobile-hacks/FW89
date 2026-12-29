#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build a shared install with Docker: tools/docker-kit.py --fullflash PHONE.bin --kit DIR"""
import argparse
import os
from pathlib import Path
import re
import subprocess

import kit


def detect(path, parser):
    try:
        with Path(path).expanduser().open('rb') as dump:
            size = os.fstat(dump.fileno()).st_size
            dump.seek(0x210 if size == 32 << 20 else 0x8fc70)
            tag = dump.read(8)
    except OSError as exc:
        parser.error(str(exc))
    for board in kit.BOARDS:
        if size == (32 if board == 's66' else 64) << 20 and tag == board.upper().encode().ljust(8, b'\0'):
            return board
    parser.error(f'{path}: expected a supported 32 or 64 MiB stock fullflash')


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False,
                                     epilog="Other arguments go to tools/kit.py. See --kit-help.")
    parser.add_argument('--kit', type=Path, default=kit.ROOT.parent / 'FW89-hw',
                        help='host kit directory (default: ../FW89-hw beside FW89)')
    parser.add_argument('--fullflash', action='append', default=[], metavar='[MODEL=]PATH',
                        help='one stock dump (detect phone and build install files), or repeat MODEL=PATH')
    parser.add_argument('--board', action='append', choices=kit.BOARDS, type=str.lower,
                        help='target phone (default: detect from the fullflash)')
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
            model = boards[0] if boards else detect(path, parser)
        explicit[model.lower()] = path
    if explicit and not boards:
        boards = list(explicit)
        single = len(boards) == 1
    if single and not any(option in rest for option in
                          ('--quick', '--sdcard', '--loader-only', '--ram-only', '--emu-only', '--flasher-only')):
        rest.append('--flasher-only')
    rest += [arg for b in boards for arg in ('--board', b)]
    env = {} if single or args.kit_help else kit.load_env(output)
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
        if '--flasher-only' in rest and (key.startswith('FW89_EMU_') or
                                         boards and key.rsplit('_', 1)[1].lower() not in (*boards, *explicit)):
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
