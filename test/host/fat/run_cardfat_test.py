#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Formats card images with lib/cardfat. NuttX's FAT driver must mount the card and write files into
its first and last clusters, or fill it, and fsck.vfat must have nothing to say about the partition,
before and after. Exits with 77 (skipped) without dosfstools.

  run_cardfat_test.py TEST_CARDFAT TEST_FAT
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

from run_fat_test import fsck, tool

MIB = 2048
# Blocks of the card, the FAT it gets. Up to 64 MiB it is FAT12, at most 4084 clusters; up to 2 GiB
# FAT16, at most 65524.
CARDS = ((8 * MIB - 77, 12), (32 * MIB - 77, 12), (64 * MIB - 500, 12), (64 * MIB - 77, 12),
         (64 * MIB, 12), (64 * MIB + 1, 16), (128 * MIB - 77, 16), (512 * MIB - 77, 16),
         (1000 * MIB - 77, 16), (2000 * MIB - 77, 16), (2048 * MIB - 400, 16), (2048 * MIB - 320, 16),
         (2048 * MIB, 16), (2048 * MIB + 1, 32), (4000 * MIB - 77, 32), (30000 * MIB - 77, 32),
         (120000 * MIB - 77, 32))
FILLED = 64 * MIB + 1  # the largest card that is filled


def partition_of(card, out):
    """The partition as an image of its own, with the card's holes."""
    with open(card, 'rb') as f, open(out, 'wb') as g:
        src, dst = f.fileno(), g.fileno()
        table = os.pread(src, 16, 446)
        start, size = (int.from_bytes(table[i:i + 4], 'little') * 512 for i in (8, 12))
        os.ftruncate(dst, size)
        at, end = start, start + size
        while at < end:
            try:
                at = os.lseek(src, at, os.SEEK_DATA)
            except OSError:  # no more data
                break
            hole = min(os.lseek(src, at, os.SEEK_HOLE), end)
            while at < hole:
                at += os.pwrite(dst, os.pread(src, min(hole - at, 1 << 20), at), at - start)


def check(test_cardfat, test_fat, tmp, blocks, bits):
    card, partition = tmp / 'card.img', tmp / 'partition.img'

    def driver(case):
        return subprocess.run([test_fat, str(card), case], timeout=300).returncode == 0

    def partition_ok():
        partition_of(card, partition)
        return fsck(partition, bits)

    def new_card():
        subprocess.run([test_cardfat, str(card), str(partition), str(blocks)], check=True)
        return fsck(partition, bits)

    ok = new_card()
    ok = driver('limit-write') and ok
    ok = partition_ok() and ok
    ok = driver('limit-read') and ok
    if blocks <= FILLED:
        ok = new_card() and ok
        ok = driver('filled') and ok
        ok = partition_ok() and ok
    return ok


def main():
    test_cardfat, test_fat = sys.argv[1:]
    if not tool('fsck.vfat'):
        print('SKIP: no fsck.vfat (package dosfstools)')
        return 77
    failed = 0
    for blocks, bits in CARDS:
        with tempfile.TemporaryDirectory(prefix='cardfat-', dir='.') as tmp:
            ok = check(test_cardfat, test_fat, Path(tmp), blocks, bits)
        failed += not ok
        print(f'{"ok" if ok else "FAIL"} {blocks} blocks FAT{bits}', flush=True)
    return int(failed != 0)


if __name__ == '__main__':
    sys.exit(main())
