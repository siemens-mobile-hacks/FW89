#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Runs each case of test_fat on a fresh FAT12, FAT16 or FAT32 image and has fsck.vfat check the
image afterwards: it must have nothing to say. Exits with 77 (skipped) without dosfstools.

  run_fat_test.py TEST_FAT 12|16|32 [CASE ...]
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

CASES = ('gap', 'shrink', 'extend', 'root-names', 'full-directory', 'short-names', 'parent', 'moved', 'bad-move',
         'card-full', 'listing', 'listing-moved', 'long-utf8', 'pulled', 'write-protected', 'attributes',
         'zone', 'leading-dot', 'bad-fat', 'bad-directory', 'bad-file', 'bad-growth',
         'endless-directory', 'largest-directory')
# Size of the image, sectors of a cluster.
FORMATS = {'12': (4 << 20, 4), '16': (12 << 20, 4), '32': (36 << 20, 1)}
BIG_CASES = ('two-gb', 'over-two-gb')
BIG = (2200 << 20, 64)  # sparse


def tool(name):
    return shutil.which(name, path=os.environ.get('PATH', '') + ':/usr/sbin:/sbin')


def fsck(image, bits=None):
    """True if fsck.vfat prints its version and its summary and nothing between them."""
    r = subprocess.run([tool('fsck.vfat'), '-n', str(image)], capture_output=True, text=True)
    out = r.stdout + r.stderr
    if r.returncode or len(r.stdout.strip().splitlines()) != 2:
        print('\n'.join(out.splitlines()[:20]))
        return False
    if bits:
        out = subprocess.run([tool('fsck.vfat'), '-n', '-v', str(image)], capture_output=True,
                             text=True).stdout
        if f' {bits} bit entries' not in out:
            print(out)
            return False
    return True


def run_case(test, fat, case, image):
    size, cluster = BIG if case in BIG_CASES else FORMATS[fat]
    with open(image, 'wb') as f:
        f.truncate(size)
    subprocess.run([tool('mkfs.vfat'), '-F', fat, '-s', str(cluster), str(image)], check=True,
                   stdout=subprocess.DEVNULL)
    start = time.monotonic()
    r = subprocess.run([test, str(image), case], timeout=300)
    ok = fsck(image) and r.returncode == 0
    print(f'{"ok" if ok else "FAIL"} FAT{fat} {case} ({time.monotonic() - start:.1f} s)', flush=True)
    return ok


def main():
    test, fat, *cases = sys.argv[1:]
    missing = [t for t in ('mkfs.vfat', 'fsck.vfat') if not tool(t)]
    if missing:
        print(f'SKIP: no {" and no ".join(missing)} (package dosfstools)')
        return 77
    cases = cases or CASES + (BIG_CASES if fat == '32' else ())
    with tempfile.TemporaryDirectory(prefix='fat-', dir='.') as tmp:
        results = [run_case(test, fat, case, Path(tmp) / 'card.img') for case in cases]
    return 0 if all(results) else 1


if __name__ == '__main__':
    sys.exit(main())
