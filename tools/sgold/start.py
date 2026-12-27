#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Makes the SGOLD phones' Start piece from os/start and checks that it is the one every phone has
(tools/sgold/contract.py, doc/sgold-start.md).

  start.py          check only: scripts/check.sh lint and tools/fw89.py build do this
  start.py -o FILE  write it
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

if __package__:
    from . import contract
else:
    import contract

SOURCE = Path(__file__).resolve().parents[2] / 'os/start'


def assemble():
    """The bytes os/start makes, unchecked."""
    with tempfile.TemporaryDirectory() as tmp:
        elf, out = Path(tmp) / 'start.elf', Path(tmp) / 'start.bin'
        subprocess.run(['arm-none-eabi-gcc', '-mcpu=arm926ej-s', '-nostdlib', '-Wl,--build-id=none',
                        '-T', SOURCE / 'start.ld', SOURCE / 'start.S', '-o', elf], check=True)
        subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', '-j', '.text', elf, out], check=True)
        return out.read_bytes()


def make():
    piece = assemble()
    contract.check_start(piece)
    if contract.start_number(piece) != contract.START_NUMBER:
        raise ValueError(f'os/start/start.S and contract.py differ in the number of the Start: '
                         f'{contract.start_number(piece)}, {contract.START_NUMBER}')
    return piece


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('-o', '--out', type=Path)
    args = parser.parse_args()
    try:
        piece = make()
        if args.out:
            args.out.write_bytes(piece)
    except FileNotFoundError as exc:
        sys.exit(f'start: {exc.filename}: not found (scripts/setup-toolchain.sh)')
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        sys.exit(f'start: {exc}')
    print(f'Start {contract.START_NUMBER}: {contract.START_SHA256}')


if __name__ == '__main__':
    main()
