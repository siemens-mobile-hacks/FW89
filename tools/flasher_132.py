#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Select the installed FW89 target from an original 132x176 handset backup."""
import argparse
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent


def identify(path):
    # The selected kit then validates the full board identity and layout.
    size = path.stat().st_size
    fields = {'s66': 0x210} if size == 32 << 20 else {'s75': 0x210, 's68': 0x3e000}
    found = []
    with path.open('rb') as stream:
        for board, offset in fields.items():
            stream.seek(offset)
            if stream.read(8) == board.upper().encode().ljust(8, b'\0'):
                found.append(board)
    if size not in (32 << 20, 64 << 20) or len(found) != 1:
        raise ValueError('expected a complete, unambiguous S66, S75 or S68 stock backup')
    return found[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base', type=Path, required=True)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument('--out', type=Path)
    action.add_argument('--verify', type=Path)
    parser.add_argument('--recover', type=Path, help='S66 only, with --out after formatting')
    parser.add_argument('--after-boot', action='store_true', help='S75/S68 only, with --verify')
    args = parser.parse_args()
    try:
        model = identify(args.base)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(f'Selected {model.upper()}, validating layout and resources', flush=True)
    if model == 's66':
        if args.after_boot:
            parser.error('use s66/full.py for S66 post-boot checks')
        cmd = [ROOT / 's66/flasher.py', '--image', ROOT / 's66/fw89-s66.img']
        if args.recover:
            cmd.extend(['--recover', args.recover])
    else:
        if args.recover:
            parser.error('--recover only applies to S66')
        cmd = [ROOT / 'sgold2/flasher.py', '--board', model,
               '--image', ROOT / 'sgold2/fw89-132x176.img',
               '--flashmap', ROOT / f'sgold2/{model}.json']
        if args.after_boot:
            cmd.append('--after-boot')
    cmd.extend(['--base', args.base])
    cmd.extend(['--out', args.out] if args.out else ['--verify', args.verify])
    return subprocess.call([sys.executable, *cmd])


if __name__ == '__main__':
    sys.exit(main())
