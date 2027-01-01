# SPDX-License-Identifier: MIT
"""tools/re/stock_volumes.py and tools/sgold/full.py's use of it: the partition table of a
synthetic flash (hand-assembled, no stock bytes) gives the volumes' runs in the stock's order, its
drive table their id limits and piece sizes,
--check accepts a map of the board's and refuses another, and the installer refuses a stock that
keeps a volume inside FW89's windows. With FW89_STOCK_DUMPS set (a directory of the owner's
fullflashes), every SGOLD dump in it must match its board (doc/hw/sgold-ffs.md)."""
import importlib.util
import os
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_volumes', ROOT / 'tools/re/stock_volumes.py')
stock_volumes = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_volumes)
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools'))
from boardgen import boardgen  # noqa: E402
from tools.sgold import full  # noqa: E402

BASE = 0xA0000000
BLOCK = 0x20000


IDS = {'FFS': (0xFFFA, 1024), 'FFS_B': (0x1000, 1024), 'FFS_C': (0x4000, 1024)}


def flash(volumes, model=b'C75', drives=IDS):
    """A 32 MiB flash with the BC65 marker, MODEL, a partition table of VOLUMES' runs and a drive
    table of DRIVES' ids and piece sizes."""
    data = bytearray(b'\xff' * (32 << 20))
    data[0x870:0x878] = b'BC65'.ljust(8, b'\0')
    data[0x210:0x210 + len(model) + 1] = model + b'\0'
    # Where layout B and layout A stocks keep theirs (doc/hw/sgold-flash.md fact 8).
    names, pairs, table = 0x21C000, 0x21C100, 0x21D000
    if volumes.get('EELITE') == [(0xFE0000, 0x1000000)]:
        names, pairs, table = 0x839000, 0x839100, 0x83A000
    for i, (name, runs) in enumerate(volumes.items()):
        label = names + 16 * i
        data[label:label + len(name) + 1] = name.encode() + b'\0'
        blocks = [(a, BLOCK) for start, end in runs for a in range(start, end, BLOCK)]
        list_at = pairs
        for a, size in blocks:
            struct.pack_into('<II', data, pairs, BASE + a, size)
            pairs += 8
        at = table + stock_volumes.ENTRY * i
        struct.pack_into('<I', data, at, BASE + label)
        struct.pack_into('<II', data, at + 0x14, len(blocks), BASE + list_at)
    for i, (name, (ids, piece)) in enumerate(drives.items()):
        struct.pack_into('<12sIHHI', data, 0xA00008 + 0x20 * i, name.encode(), BASE, 1, ids, piece)
    return bytes(data)


def board_map(name):
    return {**{n: list(r) for n, r in boardgen.SGOLD_MAPS[name].items()}, 'EXIT': [boardgen.SGOLD_EXIT[name]]}


class StockVolumes(unittest.TestCase):
    def scan(self, data):
        path = Path(os.environ.get('TMPDIR', '/tmp')) / f'stock-volumes-{os.getpid()}.bin'
        path.write_bytes(data)
        try:
            return stock_volumes.scan(path)
        finally:
            path.unlink()

    def test_runs_in_stock_order(self):
        result = self.scan(flash(board_map('b88')))
        self.assertEqual(result['model'], 'C75')
        self.assertEqual(len(result['tables']), 1)
        smap = stock_volumes.result_map(result)
        self.assertEqual(smap['FFS'], [(0x1600000, 0x1D00000), (0x1400000, 0x1600000),
                                       (0x1200000, 0x1400000)])
        self.assertEqual(stock_volumes.check(result), [])
        # The apps area (D111) leaves out the table's sector; the body's end to the volumes is
        # FW89's disk (D114).
        self.assertEqual(result['apps'], [['A0000', '200000'], ['220000', '800000'], ['E00000', '1200000']])

    def test_check_refuses_another_map(self):
        result = self.scan(flash(board_map('a')))
        self.assertIn('does not accept', stock_volumes.check(result)[0])

    def test_exit(self):
        """The stock's EXIT, where the crash log goes, is where boardgen has it."""
        for name, model in (('b88', b'C75'), ('a', b'S65')):
            start, end = boardgen.SGOLD_EXIT[name]
            for runs in ([(start - BLOCK, start)], [(start, end + BLOCK)], None):
                with self.subTest(map=name, runs=runs):
                    volumes = {**board_map(name), 'EXIT': runs}
                    if runs is None:
                        del volumes['EXIT']
                    problems = stock_volumes.check(self.scan(flash(volumes, model)))
                    self.assertTrue(problems and 'EXIT' in problems[0], problems)

    def test_drives(self):
        """The ids each volume's index holds: FW89 gives none out past them, and the piece sizes."""
        result = self.scan(flash(board_map('a'), b'S65'))
        self.assertEqual({n: d['ids'] for n, d in result['drives'].items()},
                         {'FFS': 'FFFA', 'FFS_B': '1000', 'FFS_C': '4000'})
        for other in ({**IDS, 'FFS_B': (0xC00, 1024)}, {**IDS, 'FFS': (0xFFFA, 2048)}, {}):
            with self.subTest(drives=other):
                problems = stock_volumes.check(self.scan(flash(board_map('a'), b'S65', other)))
                self.assertTrue(problems and 'drive table' in problems[0], problems)

    def test_disk(self):
        """FW89's disk (D116) of every map holds the stock's volumes and misses the kept regions,
        the table's sector, EXIT, FW89's windows and the apps area; its sizes."""
        sizes = {'a': 138, 'b88': 111, 'b72': 111, 'b56': 111, 'sk65': 366}
        for name, model in (('a', b'S65'), ('b88', b'C75'), ('b72', b'CX75'), ('b56', b'CF75')):
            with self.subTest(map=name):
                self.assertEqual(stock_volumes.check(self.scan(flash(board_map(name), model))), [])
        for name, runs in boardgen.SGOLD_DISK.items():
            self.assertEqual(sum(e - s for s, e in runs) // BLOCK, sizes[name], name)
        entries = stock_volumes.raw_entries(self.scan(flash(board_map('b88'))))
        saved = boardgen.SGOLD_DISK['b88']
        try:
            boardgen.SGOLD_DISK['b88'] = [(0x40000, 0x80000), (0x1200000, 0x1F00000)]
            self.assertIn('FFS_B 1F00000-1F80000 outside the disk',
                          stock_volumes.disk_problems(entries, 'b88'))
            boardgen.SGOLD_DISK['b88'] = [(0x20000, 0x80000), (0x1200000, 0x1FC0000)]
            self.assertIn('the disk covers EELITE 20000-40000',
                          stock_volumes.disk_problems(entries, 'b88'))
            boardgen.SGOLD_DISK['b88'] = [(0x40000, 0x80000), (0x1E0000, 0x240000),
                                          (0x1200000, 0x1FC0000)]
            problems = stock_volumes.disk_problems(entries, 'b88')
            self.assertIn('the disk covers the table 200000-220000', problems)
            self.assertIn('the disk covers apps A0000-200000', problems)
            self.assertIn('the disk covers EXIT 1FA0000-1FC0000', problems)
        finally:
            boardgen.SGOLD_DISK['b88'] = saved

    def test_unknown_model(self):
        result = self.scan(flash(board_map('a'), model=b'X65'))
        self.assertIn('no SGOLD board', stock_volumes.check(result)[0])

    def test_installer_refuses_windows(self):
        good = flash(board_map('b72'))
        self.assertEqual(full.stock_map(good)['FFS'], [[0x1600000, 0x1D00000], [0x1400000, 0x1600000]])
        extended = board_map('a')
        extended['FFS'] = extended['FFS'] + [(0x900000, 0x940000)]
        with self.assertRaisesRegex(ValueError, 'windows'):
            full.stock_map(flash(extended, model=b'CX65'))
        missing = board_map('b72')
        del missing['EEFULL']
        with self.assertRaisesRegex(ValueError, 'EEFULL'):
            full.stock_map(flash(missing))

    def test_maps_never_cover_kept_regions(self):
        for name, m in boardgen.SGOLD_MAPS.items():
            kept = [r for n in stock_volumes.KEPT for r in m[n]] + list(stock_volumes.WINDOWS)
            for vol in stock_volumes.VOLUMES:
                for a, b in m[vol]:
                    self.assertFalse(any(a < ke and ka < b for ka, ke in kept), f'{name} {vol}')

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).rglob('*')):
            if not path.is_file() or path.stat().st_size not in (32 << 20, 64 << 20):
                continue
            with path.open('rb') as f:
                if f.read(0x878)[0x870:0x874] != b'BC65':
                    continue
            result = stock_volumes.scan(path)
            if result['model'] and boardgen.sgold_board_of_model(result['model']):
                self.assertEqual(stock_volumes.check(result), [], path.name)


if __name__ == '__main__':
    unittest.main()
