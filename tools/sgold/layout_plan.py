#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Report S66 fullflash layouts. Never modifies the input or emits a flashable image."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

if __package__:
    from .package import check_base, R65
else:
    from package import check_base, R65

SECTOR = 0x20000
SIZE = 0x2000000
BASE = 0xa0000000
BODY_LIMIT = 0xe00000
# FW89's own disk on layout A (D116; boardgen's SGOLD_DISK['a']): every sector outside BCORE,
# startup, EEFULL, the partition tables, FW89's body, EELITE, the apps area and the crash log.
MAX_RANGES = (
    (0x20000, 0x80000),
    (0xa0000, 0x220000),
    (0x260000, 0x800000),
    (BODY_LIMIT, 0xfe0000),
    (0x1800000, SIZE),
)
APPS = (0x1000000, 0x17e0000)
CRASHLOG = (0x17e0000, 0x1800000)
# The S66's pooled disk before D114's amendment of 2026-12-18 (201 sectors, the apps area's range
# without the then reserved audio sectors): FW89 still mounts one, without apps area.
OLD_RANGES = (
    (0x20000, 0x80000),
    (0xa0000, 0x220000),
    (0x260000, 0x800000),
    (BODY_LIMIT, 0xfe0000),
    (0x1000000, 0x1180000),
    (0x11c0000, SIZE),
)
# What a run after Erase drives may have changed, on either disk: the disk, the apps area and the
# crash log (a recovery puts the stock's bytes back there).
CHANGED_RANGES = MAX_RANGES[:4] + ((0x1000000, SIZE),)
# doc/hw/sgold-ffs.md. End offsets are exclusive.
PARTS = (
    ('FFS', 0x83a864, 0x83a468, 0x83a99f, ((0x4e0000, 0x800000), (0x1800000, SIZE))),
    ('FFS_B', 0x83a890, 0x83a730, 0x83a9a3, ((0x260000, 0x2e0000),)),
    ('FFS_C', 0x83a8bc, 0x83a750, 0x83a9a9, ((0x2e0000, 0x4e0000),)),
)


def blocks(*runs):
    for start, end in runs:
        if not 0 <= start < end <= SIZE or (start | end) % SECTOR:
            raise ValueError('invalid erase boundary')
        yield from range(start, end, SECTOR)


MAX_BLOCKS = tuple(blocks(*MAX_RANGES))


def plan(data):
    if len(data) != SIZE:
        raise ValueError('expected a 32 MiB S66 fullflash')
    check_base('s66', data)
    core, lite, full = R65['s66']
    protected = set()
    for offset, start in ((core, 0), (lite, 0xfe0000), (full, 0x220000), (full + 8, 0x240000)):
        if struct.unpack_from('<II', data, offset) != (BASE + start, SECTOR):
            raise ValueError('kept descriptor mismatch')
        protected.add(start)
    firmware = set(blocks((0x80000, 0xa0000), (0x840000, BODY_LIMIT)))
    occupied = protected | firmware
    if protected & firmware:
        raise ValueError('firmware overlaps protected regions')
    stock = {}
    combined = []
    for name, entry, table, label, runs in PARTS:
        addrs = list(blocks(*runs))
        tag = name.encode() + b'\0'
        if data[label:label + len(tag)] != tag or struct.unpack_from('<I16xII', data, entry) != (
                BASE + label, len(addrs), BASE + table):
            raise ValueError(f'{name} descriptor mismatch')
        for i, addr in enumerate(addrs):
            if struct.unpack_from('<II', data, table + i * 8) != (BASE + addr, SECTOR):
                raise ValueError(f'{name} sector {i} mismatch')
            if addr in occupied:
                raise ValueError(f'{name} overlaps another range')
            occupied.add(addr)
        stock[name] = [hex(addr) for addr in addrs]
        combined.extend(stock[name])
    keep = protected | firmware | set(blocks((0x800000, 0x840000), APPS, CRASHLOG))
    if (len(MAX_BLOCKS) != 139 or sorted(MAX_BLOCKS) != sorted(set(blocks((0, SIZE))) - keep)
            or not {int(s, 16) for s in combined}.issubset(MAX_BLOCKS)):
        raise ValueError('invalid maximum S66 volume map')
    return dict(board='s66', source_sha256=hashlib.sha256(data).hexdigest(),
                units='raw byte offsets', sector_size=SECTOR, stock=stock,
                body_limit=hex(BODY_LIMIT), maximum_volume=[hex(b) for b in MAX_BLOCKS],
                maximum_raw_bytes=len(MAX_BLOCKS) * SECTOR,
                maximum_runs=[[hex(start), hex(end)] for start, end in MAX_RANGES],
                proposed_single_volume=combined, raw_bytes=len(combined) * SECTOR,
                preserved_sector_sha256={hex(off): hashlib.sha256(data[off:off + SECTOR]).hexdigest()
                                          for off in sorted(protected)})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(plan(args.base.read_bytes()), indent=2))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
