#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Formats card images with lib/cardfat. fsck.vfat must have nothing to say about the partition, and
NuttX's FAT driver must mount the card and use it. Exits with 77 (skipped) without dosfstools.

  run_cardfat_test.py TEST_CARDFAT TEST_FAT
"""
import subprocess
import sys
import tempfile
from pathlib import Path

from run_fat_test import tool

# MiB of the card, the FAT it gets.
CARDS = ((8, 12), (32, 12), (64, 12), (128, 16), (512, 16), (1000, 16), (2000, 16), (4000, 32),
         (30000, 32), (120000, 32))


def main():
    test_cardfat, test_fat = sys.argv[1:]
    if not tool('fsck.vfat'):
        print('SKIP: no fsck.vfat (package dosfstools)')
        return 77
    failed = 0
    for mib, fat in CARDS:
        with tempfile.TemporaryDirectory(prefix='cardfat-', dir='.') as tmp:
            card, partition = Path(tmp) / 'card.img', Path(tmp) / 'partition.img'
            subprocess.run([test_cardfat, str(card), str(partition), str(mib * 2048 - 77)], check=True)
            # Its version and its summary, and nothing between them.
            fsck = [subprocess.run([tool('fsck.vfat'), '-n', *more, str(partition)],
                                   capture_output=True, text=True) for more in ((), ('-v',))]
            ok = fsck[0].returncode == 0 and len(fsck[0].stdout.strip().splitlines()) == 2 and \
                f' {fat} bit entries' in fsck[1].stdout
            if not ok:
                print(fsck[1].stdout + fsck[1].stderr)
            ok = subprocess.run([test_fat, str(card), 'shrink']).returncode == 0 and ok
            failed += not ok
            print(f'{"ok" if ok else "FAIL"} {mib} MiB FAT{fat}', flush=True)
    return int(failed != 0)


if __name__ == '__main__':
    sys.exit(main())
