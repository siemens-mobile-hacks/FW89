#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Assemble, check or restore a disposable S66 emulator fullflash."""

import argparse
import hashlib
import os
from pathlib import Path
import struct

if __package__:
    from .layout_plan import BODY_LIMIT, MAX_RANGES, PARTS, plan
    from .package import START
else:
    from layout_plan import BODY_LIMIT, MAX_RANGES, PARTS, plan
    from package import START

# Flash offsets in doc/hw/sgold-flash.md. The middle gap belongs to stock.
BOOT_END = 0xA0000
BODY = 0x840000
LIMIT = BODY_LIMIT


def validate(board: str, base: bytes, image: bytes) -> None:
    if board != 's66':
        raise ValueError('only the S66 full image is supported')
    plan(base)
    if base[START + 0x3C:START + 0x40] != b'CJKT' or base.startswith(b'FW89', START + 0x40):
        raise ValueError('expected an original S66 stock base')
    validate_image(image)


def validate_image(image: bytes) -> None:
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
            restore: Path | None = None, *, after_run: bool = False, pooled: bool = False) -> None:
    if pooled and (not verify or not after_run or restore is not None):
        raise ValueError('pooled layout requires --verify --after-run, OS-only restore is unsafe')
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
    if pooled:
        for start, stop in MAX_RANGES:
            expected[start:stop] = actual[start:stop]
    elif after_run:
        for *_, ranges in PARTS:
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
    parser.add_argument('--pooled', action='store_true', help='verify after intentional formatting')
    args = parser.parse_args()
    if args.after_run and not (args.verify or args.restore):
        parser.error('--after-run needs --verify or --restore')
    try:
        image = args.image.read_bytes()
        package(args.board, args.base.read_bytes(), image, args.out, args.verify, args.restore,
                after_run=args.after_run, pooled=args.pooled)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(f'{args.board} verified {len(image)} image bytes, SHA-256 {hashlib.sha256(image).hexdigest()}')


if __name__ == '__main__':
    main()
