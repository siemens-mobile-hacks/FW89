#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Makes a ROMFS image (the format of Linux's Documentation/filesystems/romfs.rst, which NuttX's
fs/romfs reads) of the given files in its root, padded to 512-byte sectors, and an assembler file
that carries it as fw89_rom ... fw89_rom_end for the board's /rom (os/nuttx/boards/pmb887x/src/
fw89_rom.c): the icon packs (D149), and FW89's MIDP 2.0 classes in every image with Java (D61, D68)."""
import argparse
import struct
from pathlib import Path

import image_files

SECTOR = 512
DIR, FILE, HARDLINK = 1, 2, 0
EXEC = 8


def pad16(b):
    return b + b'\0' * (-len(b) % 16)


def checksum_fix(blob, at, upto):
    """The word at `at` set so that the big-endian words of blob[:upto] add up to 0."""
    blob[at:at + 4] = b'\0\0\0\0'
    total = sum(struct.unpack(f'>{upto // 4}I', bytes(blob[:upto]))) & 0xFFFFFFFF
    blob[at:at + 4] = struct.pack('>I', (-total) & 0xFFFFFFFF)


def header(nxt, kind, info, size, name, data=b''):
    h = bytearray(struct.pack('>IIII', nxt | kind, info, size, 0) + pad16(name.encode() + b'\0'))
    checksum_fix(h, 12, len(h))
    return bytes(h) + pad16(data)


def image(files, volume='fw89'):
    sb_len = 16 + len(pad16(volume.encode() + b'\0'))
    entries = [('.', DIR, b''), ('..', HARDLINK, b'')] + [(f.name, FILE, f.read_bytes()) for f in files]
    sizes = [16 + len(pad16(n.encode() + b'\0')) + len(pad16(d)) for n, _, d in entries]
    offsets, at = [], sb_len
    for s in sizes:
        offsets.append(at)
        at += s
    root = offsets[0]
    body = b''
    for i, (name, kind, data) in enumerate(entries):
        nxt = offsets[i + 1] if i + 1 < len(entries) else 0
        info = root if kind in (DIR, HARDLINK) else 0
        body += header(nxt, kind | (EXEC if kind == DIR else 0), info, len(data), name, data)
    blob = bytearray(b'-rom1fs-' + struct.pack('>II', 0, 0) + pad16(volume.encode() + b'\0') + body)
    blob[8:12] = struct.pack('>I', len(blob))
    blob += b'\0' * (-len(blob) % SECTOR)
    checksum_fix(blob, 12, min(len(blob), SECTOR))
    return bytes(blob)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--img', required=True, type=Path)
    p.add_argument('--asm', required=True, type=Path)
    p.add_argument('files', nargs='+', type=Path)
    a = p.parse_args()
    try:
        image_files.check_outputs([a.img, a.asm], a.files)
    except ValueError as e:
        p.error(str(e))
    a.img.write_bytes(image(a.files))
    path = str(a.img.resolve()).replace('\\', '\\\\').replace('"', '\\"')
    a.asm.write_text('\n'.join([
        '\t.section .rodata.fw89_rom, "a"', '\t.balign 16', '\t.global fw89_rom, fw89_rom_end',
        'fw89_rom:', f'\t.incbin "{path}"', 'fw89_rom_end:',
        '\t.section .note.GNU-stack, "", %progbits', '']))


if __name__ == '__main__':
    main()
