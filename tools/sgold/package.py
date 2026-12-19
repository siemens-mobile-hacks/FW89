#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Create or verify a disposable emulator flash for the 132x176 bare or R65 shell diagnostic."""

import argparse
import hashlib
import os
from pathlib import Path
import struct

# Measured layouts and the deliberately narrow overlay in doc/hw/sgold-flash.md.
LAYOUT_A = ('s66', 's65', 'cx65', 'cx70', 'm65', 'sl65')
BOARDS = LAYOUT_A + ('c75', 'cf75', 'me75', 'cx75', 'm75', 'sk65', 'sk65ru', 's75', 's68')
START = 0x80000
LIMIT = 0x20000
# The bootcore's service header and FW89's entry after it (doc/hw/uart-boot.md facts 29-31).
BOOTSVC = 0x100
BOOTSVC_MAGIC = 0x534C0200
ENTRY = 0xA0080110

# BCORE, EELITE, first EEFULL descriptor (doc/hw/sgold-flash.md).
R65 = {
    's66': (0x83A7D8, 0x83A7D0, 0x83A458),
    's65': (0x83A8C4, 0x83A8BC, 0x83A544),
    'cx65': (0x83A6C4, 0x83A6BC, 0x83A344),
    'cx70': (0x83A6C4, 0x83A6BC, 0x83A344),
    'm65': (0x83A6C4, 0x83A6BC, 0x83A344),
    # SL65 v49-v53 (tools/re/stock_volumes.py over every SL65 dump; v12 keeps them elsewhere).
    'sl65': (0x83A6C4, 0x83A6BC, 0x83A344),
    'c75': (0x21D6C8, 0x21D6C0, 0x21D350),
    'me75': (0x21D6C8, 0x21D6C0, 0x21D350),
    'cx75': (0x21D848, 0x21D840, 0x21D550),
    'm75': (0x21D774, 0x21D76C, 0x21D47C),
    'sk65': (0x21D6E8, 0x21D6E0, 0x21CC78),
    'sk65ru': (0x21D6E8, 0x21D6E0, 0x21CC78),
}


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


def check_descriptors(board: str, base: bytes) -> None:
    """The stock table's BCORE, EELITE and both EEFULL pairs where R65 says, each one 128 KiB
    sector at its layout's address (doc/hw/sgold-flash.md)."""
    if board not in R65:
        raise ValueError(f'{board}: no verified descriptor offsets')
    core, lite, full = R65[board]
    lite_addr, full_addr = ((0xA0FE0000, 0xA0220000) if board in LAYOUT_A else
                            (0xA0020000, 0xA1FC0000))
    for at, address in ((core, 0xA0000000), (lite, lite_addr),
                        (full, full_addr), (full + 8, full_addr + 0x20000)):
        if struct.unpack_from('<II', base, at) != (address, 0x20000):
            raise ValueError(f'{board}: descriptor mismatch at {at:#x}')


def entry_ok(image: bytes) -> bool:
    """The trampoline to ENTRY and the service header: magic, a hook in the first erase block."""
    if len(image) < ENTRY - 0xA0000000 - START + 4:
        return False
    magic, hook, reserved = struct.unpack_from('<III', image, BOOTSVC)
    first = 0xA0000000 + START
    return (struct.unpack_from('<II', image) == (0xE51FF004, ENTRY) and magic == BOOTSVC_MAGIC
            and ENTRY <= hook < first + min(len(image), LIMIT) and reserved == 0xFFFFFFFF)


def check_image(image: bytes, board: str, base: bytes) -> None:
    identity = bytes(2) + b'132x176\0'
    limit = LIMIT
    shared = image[0x54:0x5C] == b'r65diag\0'
    pilot = board == 's66' and image[0x54:0x5C] == b's66diag\0'
    if (shared and board in R65) or pilot:
        if board == 'm65' and not base.startswith(b'CJKT', START + 0x3C):
            raise ValueError('M65 requires the stock control with CJKT')
        check_descriptors(board, base)
        if image[0x60:0x64] != b'\xff' * 4:
            raise ValueError('unexpected diagnostic header word 0x60 (header version 2: reserved)')
        limit = (0x200000 if shared else 0x220000) - START
        identity = (bytes(2) + b'r65diag\0' if shared else
                    struct.pack('<H', 333) + b's66diag\0')
    if not 0x114 <= len(image) <= limit:
        raise ValueError('diagnostic outside the permitted firmware slot')
    if (not entry_ok(image)
            or image[0x38:0x45] != struct.pack('<I', 0xA0080000) + b'CJKTFW89\x02'
            or image[0x52:0x5C] != identity
            or struct.unpack_from('<I', image, 0x5C)[0] != len(image)):
        raise ValueError('unexpected flash diagnostic header')
    digest = hashlib.sha256(image[:0x64] + bytes(32) + image[0x84:]).digest()
    if image[0x64:0x84] != digest:
        raise ValueError('diagnostic SHA-256 mismatch')


def layout_tag(board: str) -> bytes:
    return b'SK65-RU\0' if board == 'sk65ru' else b'SK65-US\0'


def ram_layout(board: str, base: bytes, image: bytes, out: Path, verify: bool) -> None:
    check_base(board, base)
    if (board not in ('sk65', 'sk65ru') or not 0x104 <= len(image) <= 0x180000 - 8
            or image[4:12] != b'PMB8875\0' or image[0x54:0x5C] != b's66'.ljust(8, b'\0')
            or struct.unpack_from('<I', image, 0x5C)[0] != len(image)
            or hashlib.sha256(image[:0x64] + bytes(32) + image[0x84:]).digest() != image[0x64:0x84]):
        raise ValueError('unexpected SK65 RAM payload')
    data = image + layout_tag(board)
    if not verify:
        with out.open('xb') as f:
            f.write(data)
    if out.read_bytes() != data:
        raise ValueError('keyboard layout package mismatch')


def package(board: str, base: bytes, image: bytes, out: Path, verify: bool = False) -> None:
    check_base(board, base)
    check_image(image, board, base)
    if board in ('sk65', 'sk65ru') and image[0x54:0x5C] == b'r65diag\0':
        image += layout_tag(board)
        if START + len(image) > 0x200000:
            raise ValueError('layout trailer outside the permitted firmware slot')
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
    parser.add_argument('--ram', action='store_true', help='select an SK65 cable layout')
    parser.add_argument('--verify', action='store_true', help='check existing output without writing')
    args = parser.parse_args()
    try:
        image = args.image.read_bytes()
        (ram_layout if args.ram else package)(args.board, args.base.read_bytes(), image, args.out, args.verify)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(f'{args.board}: verified {len(image)} shared bytes, '
          f'SHA-256 {hashlib.sha256(image).hexdigest()}, package checked')


if __name__ == '__main__':
    main()
