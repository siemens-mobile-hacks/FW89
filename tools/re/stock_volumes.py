#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The flash volume layout a stock firmware uses, read from a fullflash (raw, read only, facts
only: doc/hw/sgold-ffs.md, doc/hw/sgold-flash.md).

    tools/re/stock_volumes.py FULLFLASH...           one JSON object per file
    tools/re/stock_volumes.py --check FULLFLASH...   also compare with boardgen's SGOLD maps
                                                     and apps areas

Finds the stock's partition table (2C-byte entries: +00 the name's address, +14 the block count,
+18 the address of the block list, pairs of NOR address and length; the entry of "BCORE" anchors
it) and reports each volume's blocks in the stock's order, joined into runs. The FFS volumes'
blocks (FFS, FFS_B, FFS_C) and the kept ones (BCORE, EELITE, EEFULL) make the phone's sector map.
--check fails when a dump's map is neither one of boardgen's SGOLD_MAPS that its board accepts nor
a map FW89 can't be installed beside (a volume or kept region inside FW89's image windows, a
user's extended FFS): FW89 must mount wherever the stock does (D84 amendment 2026-12-16).
It also fails when any entry of the stock's table (not only the FFS and kept ones) has a block in
the crash log sector of the dump's map (CRASHLOG, D117), which FW89 erases, and when the apps
area (D111) boardgen's SGOLD_APPS gives the map differs from the one apps_spans() reads from the
dump, and when FW89's disk (SGOLD_DISK, D116) misses a block of the stock's FFS volumes or covers a
kept region, the table's sectors, the crash log, FW89's windows or the apps area.
"""
import argparse
import json
import struct
import sys
from pathlib import Path

BASE = 0xA0000000
ROOT = Path(__file__).resolve().parents[2]
ENTRY = 0x2C
VOLUMES = ('FFS', 'FFS_B', 'FFS_C')
KEPT = ('BCORE', 'EELITE', 'EEFULL')
# FW89's SGOLD image windows in flash offsets (doc/hw/sgold-flash.md, "S66 full emulator image").
WINDOWS = ((0x80000, 0xA0000), (0x840000, 0xE00000))
MODEL_AT = 0x210
SECTOR = 0x20000
# The apps area's windows (D111; one run per layout since D114's amendment of 2026-12-18) per
# layout, flash offsets, end excluded: on layout A (EELITE at FE0000) the space above the flash
# partitions holding FW89's code, below the FFS; on layouts B the stock code around FW89's boot
# window, up to the crash log. Layout B's space from FW89's body's end to the stock's volumes is
# FW89's disk (SGOLD_DISK), not apps area.
APPS_WINDOWS = {'a': ((0x1000000, 0x1800000),), 'b': ((0xA0000, 0x840000),)}
# Kept out: the SGOLD crash log (D117), 0x17E0000 on layout A and 0x7E0000 on layouts B; on B the
# rest of that window, 0x800000-0x840000, shares a partition with FW89's body (flasher only) and is
# left out with it. The S66's audio sectors (1180000-11C0000) are apps area: nothing reads them.
APPS_RESERVED = {'a': ((0x17E0000, 0x1800000),),
                 'b': ((0x7E0000, 0x840000),)}
BODY = WINDOWS[1][0]
# FW89's crash log sector per SGOLD map (doc/hw/sgold-flash.md "Crash log",
# fw89_sgold_storage.c crashlog_arm): layout A below the upper FFS, layouts B below FW89's body.
CRASHLOG = {'a': (0x17E0000, 0x1800000)}
CRASHLOG_B = (0x7E0000, 0x800000)


def _name(data, ptr):
    if not BASE <= ptr < BASE + len(data):
        return None
    raw = data[ptr - BASE:ptr - BASE + 16].split(b'\0')[0]
    if not raw or not all(0x20 < c < 0x7F for c in raw):
        return None
    return raw.decode()


def _entry(data, at):
    if at < 0 or at + ENTRY > len(data):
        return None
    ptr, = struct.unpack_from('<I', data, at)
    name = _name(data, ptr)
    count, pairs = struct.unpack_from('<II', data, at + 0x14)
    if name is None or not 0 < count < 4096 or not BASE <= pairs < BASE + len(data) - 8 * count:
        return None
    blocks = []
    for n in range(count):
        addr, size = struct.unpack_from('<II', data, pairs - BASE + 8 * n)
        if not BASE <= addr < BASE + len(data) or not 0 < size <= len(data):
            return None
        blocks.append((addr - BASE, size))
    return {'name': name, 'entry': at, 'pairs': pairs - BASE, 'label': ptr - BASE,
            'blocks': blocks}


def runs(blocks):
    """Consecutive blocks joined, in the stock's order: [[start, end), ...]."""
    out = []
    for addr, size in blocks:
        if out and out[-1][1] == addr:
            out[-1][1] = addr + size
        else:
            out.append([addr, addr + size])
    return out


def tables(data):
    """Every partition table: the entries around each entry that names "BCORE"."""
    found = []
    at = data.find(b'BCORE\0')
    while at >= 0:
        ptr = struct.pack('<I', BASE + at)
        ref = data.find(ptr)
        while ref >= 0:
            if ref % 4 == 0 and _entry(data, ref):
                start = ref
                while _entry(data, start - ENTRY):
                    start -= ENTRY
                entries = []
                while (e := _entry(data, start)):
                    entries.append(e)
                    start += ENTRY
                found.append(entries)
            ref = data.find(ptr, ref + 1)
        at = data.find(b'BCORE\0', at + 1)
    return found


def sector_map(entries):
    """{name: runs} of the FFS volumes and the kept regions."""
    return {e['name']: runs(e['blocks']) for e in entries if e['name'] in VOLUMES + KEPT}


def scan(path):
    data = Path(path).read_bytes()
    model = data[MODEL_AT:MODEL_AT + 8].split(b'\0')[0]
    result = {'file': str(path), 'size': len(data),
              'model': model.decode() if model and all(0x20 < c < 0x7F for c in model) else None,
              'tables': []}
    found = tables(data)
    spans = apps_spans(found[0]) if len(found) == 1 else None
    result['apps'] = None if spans is None else [
        [f'{a:X}', f'{b:X}'] for a, b in spans]
    for entries in found:
        result['tables'].append({
            'address': f'{BASE + entries[0]["entry"]:08X}',
            'entries': [{'name': e['name'], 'entry': f'{BASE + e["entry"]:08X}',
                         'pairs': f'{BASE + e["pairs"]:08X}', 'label': f'{BASE + e["label"]:08X}',
                         'count': len(e['blocks']),
                         'runs': [[f'{a:X}', f'{b:X}'] for a, b in runs(e['blocks'])]}
                        for e in entries]})
    return result


def result_map(result):
    """The sector map of a scan() result's single table: {name: [(start, end), ...]}."""
    entries = result['tables'][0]['entries']
    return {e['name']: [(int(a, 16), int(b, 16)) for a, b in e['runs']] for e in entries
            if e['name'] in VOLUMES + KEPT}


def raw_entries(result):
    """A scan() result's single table back in tables()' form (offsets, blocks of one sector)."""
    def off(text):
        return int(text, 16) - BASE
    return [{'name': e['name'], 'entry': off(e['entry']), 'pairs': off(e['pairs']),
             'label': off(e['label']), 'count': e['count'],
             'blocks': [(a, b - a) for a, b in ((int(s, 16), int(t, 16)) for s, t in e['runs'])]}
            for e in result['tables'][0]['entries']]


def layout(entries):
    """'a' or 'b' (doc/hw/sgold-flash.md fact 2, by where EELITE is), or None."""
    lite = [runs(e['blocks']) for e in entries if e['name'] == 'EELITE']
    return {((0xFE0000, 0x1000000),): 'a', ((0x20000, 0x40000),): 'b'}.get(
        tuple(tuple(r) for r in lite[0]) if lite else None)


def table_sectors(entries):
    """The sectors holding the stock's table: entries, block lists, names (FW89 reads them)."""
    return [(at // SECTOR * SECTOR, -(-(at + n) // SECTOR) * SECTOR) for e in entries
            for at, n in ((e['entry'], ENTRY), (e['pairs'], 8 * e.get('count', len(e['blocks']))),
                               (e['label'], 16))]


def disk_problems(entries, name):
    """Why boardgen's SGOLD_DISK for the map is wrong for a stock with this table, [] if it isn't:
    FW89's disk (D116) holds every block of the stock's FFS volumes and misses the kept regions,
    the table's sectors, the crash log, FW89's windows and the apps area."""
    disk = _boardgen().SGOLD_DISK[name]
    inside = lambda a, b: any(s <= a and b <= e for s, e in disk)
    hits = lambda a, b: any(a < e and s < b for s, e in disk)
    problems = [f'{e["name"]} {a:X}-{a + n:X} outside the disk' for e in entries
                if e['name'] in VOLUMES for a, n in e['blocks'] if not inside(a, a + n)]
    off = [(f'{e["name"]}', a, a + n) for e in entries if e['name'] in KEPT for a, n in e['blocks']]
    off += [('the table', a, b) for a, b in table_sectors(entries)]
    off += [('the crash log', *crashlog(name)), *[('FW89', a, b) for a, b in WINDOWS]]
    off += [('apps', a, b) for a, b in _boardgen().SGOLD_APPS[name]]
    problems += [f'the disk covers {what} {a:X}-{b:X}' for what, a, b in off if hits(a, b)]
    return problems


def apps_spans(entries):
    """The apps area (D111) of a stock with this table: [(start, end)], flash offsets, the windows
    of its layout less every block its table lists (EXIT too), the sectors of the table itself
    (entries, block lists, names: FW89 reads them at mount) and the reserved sectors."""
    lay = layout(entries)
    if lay is None:
        return None
    used = [(a, a + n) for e in entries for a, n in e['blocks']] + table_sectors(entries)
    used += APPS_RESERVED[lay]
    spans = []
    for start, end in APPS_WINDOWS[lay]:
        pieces = [(start, end)]
        for a, b in used:
            pieces = [p for x, y in pieces for p in ((x, min(y, a)), (max(x, b), y)) if p[0] < p[1]]
        spans += sorted(pieces)
    return spans


def collides(smap):
    """Whether a volume or kept region lies in FW89's image windows (FW89 can't be installed)."""
    return any(a < we and wa < b for runs_ in smap.values() for a, b in runs_
               for wa, we in WINDOWS)


def check(result):
    """Problems of the phone's board against its stock's map, [] if none."""
    if not result['model'] or len(result['tables']) != 1:
        return [f'{result["file"]}: {len(result["tables"])} partition tables, model '
                f'{result["model"]}']
    board = _boardgen().sgold_board_of_model(result['model'])
    smap = result_map(result)
    if collides(smap):
        return []  # tools/sgold/full.py refuses to install over it (doc/hw/sgold-ffs.md)
    if board is None:
        return [f'{result["model"]}: no SGOLD board, map {smap}']
    name = map_name(board, smap)
    if name is None:
        want = {n: [tuple(r) for r in v] for n, v in smap.items() if n in VOLUMES + KEPT}
        return [f'{result["model"]}: board {board} does not accept its stock\'s map {want}']
    a, b = crashlog(name)
    hits = [e['name'] for e in result['tables'][0]['entries']
            for s, t in e['runs'] if int(s, 16) < b and a < int(t, 16)]
    if hits:
        return [f'{result["model"]}: map {name}\'s crash log {a:X}-{b:X} is in {hits}']
    spans = [(int(a, 16), int(b, 16)) for a, b in result['apps'] or []]
    if spans != _boardgen().SGOLD_APPS[name]:
        return [f'{result["model"]}: map {name}: apps area {_boardgen().SGOLD_APPS[name]}, '
                f'the stock leaves {spans}']
    return [f'{result["model"]}: map {name}: {p}' for p in disk_problems(raw_entries(result), name)]


def _boardgen():
    """tools/boardgen/boardgen.py, also when a caller (tools/fw89.py) imported it as 'boardgen'."""
    module = sys.modules.get('boardgen')
    if module is not None and hasattr(module, 'R65_MAPS'):
        return module
    sys.path.insert(0, str(ROOT / 'tools'))
    from boardgen import boardgen
    return boardgen


def map_name(board, smap):
    """The name of the board's map that matches the stock's volumes and kept regions, or None."""
    boardgen = _boardgen()
    want = {n: [tuple(r) for r in v] for n, v in smap.items() if n in VOLUMES + KEPT}
    names = [m for m in boardgen.R65_MAPS[board]
             if {n: [tuple(r) for r in boardgen.SGOLD_MAPS[m][n]] for n in boardgen.SGOLD_MAPS[m]}
             == want]
    return names[0] if names else None


def crashlog(name):
    """The (start, end) of the crash log sector FW89 arms on a map (D117)."""
    return CRASHLOG.get(name, CRASHLOG_B)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        result = scan(path)
        print(json.dumps(result), flush=True)
        if args.check:
            problems += check(result)
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
