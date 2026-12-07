#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fails if a RAM-boot ELF contains a routine that can program, erase or reconfigure the flash.

  tools/ramboot/check_flash_free.py ELF

RAM-boot images must leave the phone's flash unchanged (doc/ramboot.md, D38). Their build leaves
the NOR driver (hal/src/cfi) and the flash map's writer (platform/flashmap) out; this check reads
the linked symbol table and refuses the image if any of them, or anything else that sends flash
commands, is in it anyway. tools/fw89.py build --ram runs it after the link.
"""

import re
import subprocess
import sys
from pathlib import Path

# Symbol names (regular expressions, whole name) that must not be in a RAM-boot image.
DENIED = [
    r'hal_cfi_\w+',            # the NOR driver: probe, program, erase, lock (hal/src/cfi)
    r'cfi_\w+',                # its internals and NuttX's CFI MTD driver
    r'flashmap_\w+',           # the data region's reader and writer (platform/flashmap)
    r'hal_boot_ebu',           # the flash-boot EBU set-up, which writes the flash's RCR
    r'flash_set_rcr',
    r'up_progmem\w*',          # NuttX's on-chip flash programming interface
    r'\w*mtd_(?:erase|bwrite|write)_flash\w*',
    r'(?:fw89_)?crashlog_(?:write|save|erase)\w*',
    r'stock_code_\w+',         # stock routines copied from the fullflash (doc/stock-code.md)
]
DENIED_RE = re.compile('|'.join(f'(?:{d})' for d in DENIED))
# Must be present: proves the image is a RAM-boot build and the check reads the right file.
REQUIRED = ['hal_boot_ebu_ram', 'hal_pmic_wdt_take_over']


def symbols(elf):
    out = subprocess.run(['arm-none-eabi-nm', '--defined-only', str(elf)], check=True,
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            yield parts[2]


def check(elf):
    names = set(symbols(elf))
    errors = [f'{name}: flash write or erase code' for name in sorted(names)
              if DENIED_RE.fullmatch(name)]
    errors += [f'{name}: missing, not a RAM-boot build' for name in REQUIRED if name not in names]
    return errors


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__.splitlines()[2].strip())
    elf = Path(sys.argv[1])
    errors = check(elf)
    for e in errors:
        print(f'check_flash_free: {elf.name}: {e}', file=sys.stderr)
    if errors:
        sys.exit(1)
    print(f'check_flash_free: {elf.name}: no flash write or erase code')


if __name__ == '__main__':
    main()
