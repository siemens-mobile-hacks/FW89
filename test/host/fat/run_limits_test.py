#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Cards at the limits between FAT12, FAT16 and FAT32, and FAT32 cards without a usable info sector.
NuttX's FAT driver writes files into their first and last clusters, fsck.vfat checks the card, and
then the driver reads the files again. Exits with 77 (skipped) without dosfstools.

  run_limits_test.py TEST_FAT
"""
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from run_fat_test import fsck, tool

SECTOR = 512
# FAT12 has up to 4084 clusters, FAT16 up to 65524; a boot record without a 16-bit FAT size is FAT32
# whatever its clusters.
CARDS = ((12, 4079), (12, 4080), (12, 4081), (12, 4084), (16, 4085), (16, 4086), (16, 65519),
         (16, 65520), (16, 65521), (16, 65524), (32, 65525), (32, 65526), (32, 65524), (32, 65520),
         (32, 4085), (32, 4084), (32, 200))
INFO = 1


def boot_record(bits, clusters, info):
    """The boot record, and the sectors before the first cluster."""
    fat = ((clusters + 2) * bits + SECTOR * 8 - 1) // (SECTOR * 8)
    reserved, root = (32, 0) if bits == 32 else (1, 32)
    data = reserved + 2 * fat + root
    s = bytearray(SECTOR)
    s[:11] = b'\xeb\x58\x90FW89    '
    struct.pack_into('<HBHBHHBHHHII', s, 11, SECTOR, 1, reserved, 2, root * 16, 0, 0xF8,
                     0 if bits == 32 else fat, 63, 255, 0, data + clusters)
    if bits == 32:
        struct.pack_into('<IHHIHH', s, 36, fat, 0, 0, 2, info, 6)
    e = 64 if bits == 32 else 36
    s[e:e + 26] = struct.pack('<BBBI', 0x80, 0, 0x29, 0x12345678) + b'NO NAME    ' + \
        b'FAT%d   ' % bits
    s[510:] = b'\x55\xaa'
    return bytes(s), fat, reserved, data


def info_sector(free, following, lead=b'RRaA', struc=b'rrAa', trail=b'\0\0\x55\xaa'):
    return lead + bytes(480) + struc + struct.pack('<II', free, following) + bytes(12) + trail


def make(path, bits, clusters, info=INFO, sector=None):
    boot, fat, reserved, data = boot_record(bits, clusters, info)
    first = {12: b'\xf8\xff\xff', 16: b'\xf8\xff\xff\xff',
             32: struct.pack('<III', 0x0FFFFFF8, 0x0FFFFFFF, 0x0FFFFFFF)}[bits]
    with open(path, 'wb') as f:
        f.truncate((data + clusters) * SECTOR)
        f.write(boot)
        if bits == 32:
            f.seek(INFO * SECTOR)
            f.write(sector or info_sector(clusters - 1, 3))
            f.seek(6 * SECTOR)
            f.write(boot)
        for i in range(2):
            f.seek((reserved + i * fat) * SECTOR)
            f.write(first)


def card(test, image, bits, clusters, **info):
    make(image, bits, clusters, **info)
    before = image.read_bytes()[:32 * SECTOR]
    ok = subprocess.run([test, str(image), 'limit-write'], timeout=300).returncode == 0
    if info and bits == 32:
        if image.read_bytes()[:32 * SECTOR] != before:
            print('  the sectors in front of the FAT were written')
            ok = False
        # A usable one, for fsck.vfat.
        boot, fat, reserved, _ = boot_record(bits, clusters, INFO)
        with open(image, 'r+b') as f:
            f.seek(reserved * SECTOR)
            free = struct.unpack(f'<{clusters + 2}I', f.read(4 * (clusters + 2))).count(0)
            for at, record in ((0, boot), (INFO, info_sector(free, 2)), (6, boot)):
                f.seek(at * SECTOR)
                f.write(record)
    ok = fsck(image, bits) and ok
    return subprocess.run([test, str(image), 'limit-read'], timeout=300).returncode == 0 and ok


def main():
    test, = sys.argv[1:]
    if not tool('fsck.vfat'):
        print('SKIP: no fsck.vfat (package dosfstools)')
        return 77
    failed = 0
    with tempfile.TemporaryDirectory(prefix='limits-', dir='.') as tmp:
        image = Path(tmp) / 'card.img'

        def run(name, *args, **info):
            nonlocal failed
            ok = card(test, image, *args, **info)
            failed += not ok
            print(f'{"ok" if ok else "FAIL"} {name}', flush=True)

        for bits, clusters in CARDS:
            run(f'FAT{bits} of {clusters} clusters', bits, clusters)
        # A plausible free count and next cluster that are wrong: only the marks tell.
        for name, info in {
                'an empty info sector': {'sector': bytes(SECTOR)},
                'an erased info sector': {'sector': b'\xff' * SECTOR},
                'a bad first mark': {'sector': info_sector(5, 70000, lead=b'RRaB')},
                'a bad second mark': {'sector': info_sector(5, 70000, struc=b'\0\0\0\0')},
                'a bad last mark': {'sector': info_sector(5, 70000, trail=bytes(4))},
                'no info sector (0)': {'info': 0},
                'no info sector (FFFF)': {'info': 0xFFFF},
                'an info sector in the FAT': {'info': 40}}.items():
            run(f'FAT32 with {name}', 32, 70000, **info)
    return int(failed != 0)


if __name__ == '__main__':
    sys.exit(main())
