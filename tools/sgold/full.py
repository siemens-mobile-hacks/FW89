#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Assemble, check or restore a disposable S66 emulator fullflash."""

import argparse
import hashlib
import os
from pathlib import Path
import struct

if __package__:
    from .package import R65, START, check_base
else:
    from package import R65, START, check_base

# Flash offsets in doc/hw/sgold-flash.md. The middle gap belongs to stock.
BOOT_END = 0xA0000
BODY = 0x840000
LIMIT = 0xFE0000
BLOCK = 0x20000
# Partition order and addresses from doc/hw/sgold-ffs.md, including both FFS runs.
VOLUMES = (
    (0x83A468, ((0x4E0000, 0x800000), (0x1800000, 0x2000000))),
    (0x83A730, ((0x260000, 0x2E0000),)),
    (0x83A750, ((0x2E0000, 0x4E0000),)),
)


def validate(board: str, base: bytes, image: bytes) -> None:
    if board != 's66':
        raise ValueError('only the S66 full image is supported')
    check_base(board, base)
    if base[START + 0x3C:START + 0x40] != b'CJKT' or base.startswith(b'FW89', START + 0x40):
        raise ValueError('expected an original S66 stock base')
    core, lite, full = R65[board]
    for at, address in ((core, 0xA0000000), (lite, 0xA0FE0000),
                        (full, 0xA0220000), (full + 8, 0xA0240000)):
        if struct.unpack_from('<II', base, at) != (address, 0x20000):
            raise ValueError(f'S66 descriptor mismatch at {at:#x}')
    for offset, ranges in VOLUMES:
        for start, end in ranges:
            for block in range(start, end, BLOCK):
                if struct.unpack_from('<II', base, offset) != (0xA0000000 + block, BLOCK):
                    raise ValueError(f'S66 filesystem block mismatch at {offset:#x}')
                offset += 8
    if not BODY - START < len(image) <= LIMIT - START:
        raise ValueError('missing body or image exceeds the S66 firmware slot')
    if (struct.unpack_from('<II', image) != (0xE51FF004, 0xA0080100)
            or image[0x38:0x45] != struct.pack('<I', 0xA0080000) + b'CJKTFW89\x01'
            or struct.unpack_from('<H8sII', image, 0x52) != (333, b's66full\0', len(image), 0)):
        raise ValueError('unexpected S66 full image header')
    if image.count(b'\xff', BOOT_END - START, BODY - START) != BODY - BOOT_END:
        raise ValueError('payload overlaps preserved stock storage')
    digest = hashlib.sha256(image[:0x64] + bytes(32))
    digest.update(memoryview(image)[0x84:])
    if digest.digest() != image[0x64:0x84]:
        raise ValueError('S66 image SHA-256 mismatch')


def write_new(path: Path, data: bytes) -> None:
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as f:
        f.write(data)
    if path.read_bytes() != data:
        raise ValueError('output readback mismatch')


def package(board: str, base: bytes, image: bytes, out: Path, verify: bool = False,
            restore: Path | None = None, *, after_run: bool = False) -> None:
    validate(board, base, image)
    end = START + len(image)
    expected = bytearray(base)
    expected[START:BOOT_END] = image[:BOOT_END - START]
    expected[BODY:end] = image[BODY - START:]
    if not verify and not after_run and restore is None:
        write_new(out, expected)
        return
    actual = bytearray(out.read_bytes())
    if len(actual) != len(expected):
        raise ValueError('unexpected fullflash size')
    if after_run:
        for _, ranges in VOLUMES:
            for start, stop in ranges:
                expected[start:stop] = actual[start:stop]
    if actual != expected:
        raise ValueError('package differs from the expected overlay or preserved stock data')
    if restore is not None:
        actual[START:BOOT_END] = base[START:BOOT_END]
        actual[BODY:end] = base[BODY:end]
        if not after_run and actual != base:
            raise ValueError('restored flash differs from the stock control')
        write_new(restore, actual)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    for arg in ('base', 'image', 'out'):
        parser.add_argument('--' + arg, type=Path, required=True)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--verify', action='store_true', help='verify an existing package')
    action.add_argument('--restore', type=Path, help='restore a verified package into a new file')
    parser.add_argument('--after-run', action='store_true',
                        help='allow stock filesystem edits when verifying or restoring')
    args = parser.parse_args()
    if args.after_run and not (args.verify or args.restore):
        parser.error('--after-run needs --verify or --restore')
    try:
        image = args.image.read_bytes()
        package(args.board, args.base.read_bytes(), image, args.out, args.verify, args.restore,
                after_run=args.after_run)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(f'{args.board} verified {len(image)} image bytes, SHA-256 {hashlib.sha256(image).hexdigest()}')


if __name__ == '__main__':
    main()
