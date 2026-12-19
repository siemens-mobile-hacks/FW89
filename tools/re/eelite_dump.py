#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""List blocks of a fullflash's EEPROM partitions, read only (doc/hw/gsm-l1-calibration.md).

Reads through tools/eeprom.py (a port of platform/power/eelite.c: eelite_find for EELITE,
eefull_read for EEFULL; both the SG and the NSG layout). Prints each block's version, size and its words as signed 16-bit values: what a
phone's calibration holds, to check a layout against the stock's use of it. The values are each
phone's and are never committed.

usage: tools/re/eelite_dump.py FLASH OFFSET SIZE lite|full ID [ID...]
  OFFSET, SIZE: the partition in the file (boards/<board>.toml: EELITE 0x40000 0x40000 on the
  EL71; 0x40000 0x20000 on the S75; EEFULL where the board puts it).
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import eeprom  # noqa: E402


def main():
    flash, off, size, kind = sys.argv[1], int(sys.argv[2], 0), int(sys.argv[3], 0), sys.argv[4]
    data = open(flash, 'rb').read()[off:off + size]
    for bid in map(int, sys.argv[5:]):
        out = eeprom.read(data, bid, kind == 'full')
        if out is None:
            print(f'block {bid}: absent')
        else:
            d, v = out
            words = struct.unpack('<%dh' % (len(d) // 2), d[:len(d) // 2 * 2])
            print(f'block {bid}: version {v} size {len(d)} words {words}')


if __name__ == '__main__':
    main()
