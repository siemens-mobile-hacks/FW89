#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Create or verify a disposable emulator flash for the 132x176 bare or S66 shell diagnostic."""

import argparse
import hashlib
import os
from pathlib import Path
import struct

# Measured layouts and the deliberately narrow overlay in doc/hw/sgold-flash.md.
LAYOUT_A = ('s66', 's65', 'cx65', 'cx70', 'm65')
BOARDS = LAYOUT_A + ('c75', 'cf75', 'me75', 'cx75', 'm75', 'sk65', 'sk65ru', 's75', 's68')
START = 0x80000
LIMIT = 0x20000


def check_base(board: str, base: bytes) -> None:
    if board not in BOARDS:
        raise ValueError('unknown board')
    model = 'sk65' if board == 'sk65ru' else board
    size = 64 if model in ('sk65', 's75', 's68') else 32
    if len(base) != size << 20:
        raise ValueError(f'{board} requires a {size} MiB fullflash')

    def field(at, expected):
        if not base.startswith(expected, at):
            raise ValueError(f'{board}: unexpected stock field at {at:#x}')

    if board == 's68':
        field(0xC70, b'BC85'.ljust(8, b'\0'))
        field(0x1200, struct.pack('<H', 0x0300) + b'LS')
        field(0x3E000, b'S68'.ljust(8, b'\0'))
        lite, full, step = 0x7FFE0, 0x3F7FFE0, 0x40000
    else:
        version = 0x0202 if board in ('c75', 'me75', 's75') else 0x0200
        field(0x870, (b'BC75' if board == 's75' else b'BC65').ljust(8, b'\0'))
        field(0x200, struct.pack('<H', version) + b'LS')
        field(0x210, model.upper().encode().ljust(8, b'\0'))
        step = 0x20000
        if board == 's75':
            lite, full = 0x40000, 0x3FA0000
        elif board in LAYOUT_A:
            lite, full = 0xFE0000, 0x220000
        else:
            lite, full = 0x20000, 0x1FC0000
    for at, name in ((lite, b'EELITE'), (full, b'EEFULL'), (full + step, b'EEFULL')):
        field(at, name + b'\0\0')
        field(at + 10, struct.pack('<HI', 0, 0xFFFFFFF0))
    field(START + 0x38, struct.pack('<I', 0xA0090000 if board == 's68' else 0xA0080000))


def check_image(image: bytes, board: str, base: bytes) -> None:
    identity = bytes(2) + b'132x176\0'
    limit = LIMIT
    if board == 's66' and image[0x54:0x5C] == b's66diag\0':
        # Only the measured Cingular layout (doc/hw/sgold-flash.md, fact 6).
        for at, address in ((0x83A7D8, 0xA0000000), (0x83A7D0, 0xA0FE0000),
                            (0x83A458, 0xA0220000), (0x83A460, 0xA0240000)):
            if struct.unpack_from('<II', base, at) != (address, 0x20000):
                raise ValueError(f'S66 descriptor mismatch at {at:#x}')
        if image[0x60:0x64] != bytes(4):
            raise ValueError('unexpected S66 diagnostic stock pointer')
        limit = 0x220000 - START
        identity = struct.pack('<H', 333) + b's66diag\0'
    if not 0x104 <= len(image) <= limit:
        raise ValueError('diagnostic outside the permitted firmware slot')
    if (struct.unpack_from('<II', image) != (0xE51FF004, 0xA0080100)
            or image[0x38:0x45] != struct.pack('<I', 0xA0080000) + b'CJKTFW89\x01'
            or image[0x52:0x5C] != identity
            or struct.unpack_from('<I', image, 0x5C)[0] != len(image)):
        raise ValueError('unexpected flash diagnostic header')
    digest = hashlib.sha256(image[:0x64] + bytes(32) + image[0x84:]).digest()
    if image[0x64:0x84] != digest:
        raise ValueError('diagnostic SHA-256 mismatch')


def package(board: str, base: bytes, image: bytes, out: Path, verify: bool = False) -> None:
    check_base(board, base)
    check_image(image, board, base)
    end = START + len(image)
    if not verify:
        # Exclusive creation also rejects hard links and symlinks to the inputs.
        with os.fdopen(os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as f:
            f.write(memoryview(base)[:START])
            f.write(image)
            f.write(memoryview(base)[end:])
    data = memoryview(out.read_bytes())
    if data[:START] != memoryview(base)[:START] or data[end:] != memoryview(base)[end:]:
        raise ValueError('flash changed outside the diagnostic')
    if data[START:end] != image:
        raise ValueError('diagnostic changed in the flash')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=BOARDS, required=True)
    for arg in ('base', 'image', 'out'):
        parser.add_argument('--' + arg, type=Path, required=True)
    parser.add_argument('--verify', action='store_true', help='check existing output without writing')
    args = parser.parse_args()
    try:
        image = args.image.read_bytes()
        package(args.board, args.base.read_bytes(), image, args.out, args.verify)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(f'{args.board}: verified {len(image)} bytes at {START:#x}, '
          f'SHA-256 {hashlib.sha256(image).hexdigest()}, all other bytes unchanged')


if __name__ == '__main__':
    main()
