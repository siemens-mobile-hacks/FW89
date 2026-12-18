#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""List blocks of a fullflash's EEPROM partitions, read only (doc/hw/gsm-l1-calibration.md).

A port of platform/power/eelite.c (eelite_find for EELITE, eefull_read for EEFULL; both the SG and
the NSG layout). Prints each block's version, size and its words as signed 16-bit values: what a
phone's calibration holds, to check a layout against the stock's use of it. The values are each
phone's and are never committed.

usage: tools/re/eelite_dump.py FLASH OFFSET SIZE lite|full ID [ID...]
  OFFSET, SIZE: the partition in the file (boards/<board>.toml: EELITE 0x40000 0x40000 on the
  EL71; 0x40000 0x20000 on the S75; EEFULL where the board puts it).
"""
import struct
import sys

u16 = lambda p, o: struct.unpack_from('<H', p, o)[0]
u32 = lambda p, o: struct.unpack_from('<I', p, o)[0]
CHUNK = 16

def header_ok(h, full):
    return bytes(h[:8]) == (b'EELITE\0\0' if not full else b'EEFULL\0\0') and u16(h, 10) == 0 and \
        u32(h, 12) == 0xFFFFFFF0 and all(b == 0xFF for b in h[16:])

def strided(o, i):
    return o + i + (((o & 15) + i) // 16) * 16

def locate(pt, at, nsg, full):
    if not nsg:
        stored, off = u32(pt, at + 8), u32(pt, at + 12)
        return stored, off, False
    stored = u32(pt, at + 8) if full else u16(pt, at + 8)
    inline = stored <= (0x200 if full else 16)
    if not inline:
        return stored, u32(pt, at + 12), False
    reserved = CHUNK + stored + (stored & ~15)
    off = at - reserved
    if off & 15:
        off += 32 - (off & 31)
    return stored, off, True

def find(p, size, nsg, full, bid):
    es = 32 if nsg else 16
    found = None
    for n in range(1, size // es):
        at = size - es * n - (es if nsg else 0)
        state = u32(p, at) & 0xAAAAAAAA
        if state not in (0xAAAAAAAA, 0xAAAAAAA8, 0xAAAAAA80, 0xAAAAAA00):
            if nsg:
                continue
            return None
        if not nsg and state == 0xAAAAAAAA:
            break
        if state != 0xAAAAAA80:
            continue
        eid = (u16(p, at + 4) if nsg and not full else u32(p, at + 4)) + (5000 if full else 0)
        if eid != bid:
            continue
        found = at
        if not nsg:
            break
    return found

def read(p, size, nsg, full, at):
    stored, off, inline = locate(p, at, nsg, full)
    end = strided(off, stored - 1) + 1 if inline and stored else off + stored
    if off < 0 or end > size:
        return None
    if not nsg:
        return p[off:off + stored - 1], p[off + stored - 1]
    if inline:
        return bytes(p[strided(off, i)] for i in range(stored)), p[at + 7]
    return p[off:off + stored], p[at + 7]

def main():
    flash, off, size, kind = sys.argv[1], int(sys.argv[2], 0), int(sys.argv[3], 0), sys.argv[4]
    full = kind == 'full'
    data = open(flash, 'rb').read()[off:off + size]
    for bid in map(int, sys.argv[5:]):
        out = None
        for o in range(0, size - 0x10000 + 1, 0x10000):
            p = data[o:o + 0x20000]
            nsg = None
            if len(p) >= 0x20000 and header_ok(p[:16], full):
                nsg, p = False, p
            elif o >= 0x30000 and header_ok(data[o + 0x10000 - 32:o + 0x10000], full):
                nsg, p = True, data[o - 0x30000:o + 0x10000]
            else:
                continue
            at = find(p, len(p), nsg, full, bid)
            if at is not None:
                out = read(p, len(p), nsg, full, at)
                break
        if out is None:
            print(f'block {bid}: absent')
        else:
            d, v = out
            words = struct.unpack('<%dh' % (len(d) // 2), d[:len(d) // 2 * 2])
            print(f'block {bid}: version {v} size {len(d)} words {words}')

main()
