#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks the updater's ELF (os/updater, doc/updates.md): nothing of it may lie in the flash it
rewrites, and it is one contiguous image.

  check_updater.py ELF [SDRAM_END]
"""
import re
import subprocess
import sys

SRAM = (0x80000, 0x98000)
SDRAM_END = 0xA9000000
SECTION = re.compile(r'^\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)\s+'
                     r'\S+\s+(\w*A\w*)\s')


def check(text, end=SDRAM_END):
    """Errors in readelf -SW's output."""
    errors, loaded = [], []
    sdram = (end - 0x100000, end - 0x10000)
    table = (end - 0x8000, end - 0x4000)  # the SGOLD's, over the vectors' page
    for line in text.splitlines():
        m = SECTION.match(line)
        if not m:
            continue
        name, kind, start, size = m[1], m[2], int(m[3], 16), int(m[4], 16)
        if not size:
            continue
        places = (SRAM, sdram) + ((table,) if name == '.table' else ())
        if not any(lo <= start and start + size <= hi for lo, hi in places):
            errors.append(f'{name} at {start:#x}: outside the updater\'s RAM')
        if kind != 'NOBITS':
            loaded.append(name)
    if loaded != ['.text']:
        errors.append(f'loaded sections {loaded}, expected .text alone')
    return errors


def main():
    out = subprocess.run(['arm-none-eabi-readelf', '-SW', sys.argv[1]], check=True,
                         capture_output=True, text=True).stdout
    errors = check(out, *(int(a, 0) for a in sys.argv[2:]))
    for e in errors:
        print(f'{sys.argv[1]}: {e}', file=sys.stderr)
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
