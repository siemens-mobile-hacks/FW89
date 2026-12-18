# SPDX-License-Identifier: MIT
"""tools/re/stock_flash.py: finds the chip table in a synthetic flash (hand-made records, no stock
bytes), reads the model beside each bootcore, and --check fails when a board would refuse a chip
of its stock's table that FW89 drives: the boards as they were before the D84 amendment of
2026-12-16 (exact IDs) fail, the boards of the tree pass. A chip it can't compare is named, and a
second table fails. With FW89_STOCK_DUMPS set (a directory of the owner's fullflashes), every
dump's board must pass (doc/hw/flash-chips.md)."""
import importlib.util
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_flash', ROOT / 'tools/re/stock_flash.py')
stock_flash = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_flash)

TABLE = [(7, 0x0089, 0x880D), (9, 0x0089, 0x881C), (0xB, 0x0089, 0x887E), (0xE, 0x0020, 0x8819),
         (0x12, 0x0001, 0x227E2230)]


def flash(bootcore=b'BC85', model=b'EL71', table=TABLE, copies=1):
    data = bytearray(b'\xff' * 0x40000)
    for n in range(copies):
        at = 0x1000 + n * 0x1000
        data[at:at + 12] = struct.pack('<3I', 0x47, 0x1234, 0)  # not a record before the table
        for i, record in enumerate(table):
            struct.pack_into('<3I', data, at + 12 + i * 12, *record)
    if bootcore == b'BC85':
        data[0xC70:0xC78] = bootcore.ljust(8, b'\0')
        data[0x3E000:0x3E008] = model.ljust(8, b'\0')
    else:
        data[0x870:0x878] = bootcore.ljust(8, b'\0')
        data[0x210:0x218] = model.ljust(8, b'\0')
    return bytes(data)


class StockFlashTest(unittest.TestCase):
    def scan(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_flash.scan(path)

    def test_table(self):
        r = self.scan(flash())
        self.assertEqual((r['bootcore'], r['model']), ('BC85', 'EL71'))
        self.assertEqual(len(r['tables']), 1)
        self.assertEqual(r['tables'][0]['address'], 'A000100C')
        chips = r['tables'][0]['chips']
        self.assertEqual([(c['type'], c['vendor'], c['device'], c['device2']) for c in chips],
                         [(7, 0x89, 0x880D, 0), (9, 0x89, 0x881C, 0), (0xB, 0x89, 0x887E, 0),
                          (0xE, 0x20, 0x8819, 0), (0x12, 0x01, 0x227E, 0x2230)])
        self.assertEqual(self.scan(flash(b'BC75', b'S75'))['model'], 'S75')

    def test_boards_of_the_tree(self):
        for model in ('EL71', 'S75'):
            r = self.scan(flash(b'BC85' if model == 'EL71' else b'BC75', model.encode()))
            verdict, supported = stock_flash.check(r)
            self.assertEqual((verdict.problems, supported), ([], True), model)
            self.assertTrue(verdict.checked, model)
        r = self.scan(flash(b'BC65', b'S66'))
        self.assertEqual(stock_flash.check(r)[0].problems, [])

    def test_unchecked_chips_named(self):
        table = TABLE + [(0x14, 0x00EC, 0x22FC0401)]
        verdict, _ = stock_flash.check(self.scan(flash(table=table)))
        self.assertEqual(verdict.checked, ['0089:880D', '0089:881C', '0089:887E', '0020:8819',
                                           '0001:227E:2230'])
        self.assertEqual(verdict.unchecked, ['00EC:22FC:0401: size and command set unknown'])

    def test_two_tables_fail(self):
        r = self.scan(flash(copies=2))
        self.assertEqual(len(r['tables']), 2)
        verdict, supported = stock_flash.check(r)
        self.assertEqual((verdict.checked, supported), ([], True))
        self.assertEqual(verdict.problems, ['EL71: 2 chip tables (A000100C, A000200C), '
                                            '--check reads one'])

    def test_exact_ids_refuse(self):
        # The S75's and the EL71's lists before 2026-12-16.
        old = {'S75': [(('0089', '880D', 25), ('0089', '881C', 25)),
                       (('0001', '227E', 25), ('0001', '227E', 25))],
               'EL71': [(('0020', '8819', 26), None), (('0089', '887E', 26), None)]}
        for model, sets in old.items():
            sets = [tuple(None if d is None else (int(d[0], 16), int(d[1], 16), d[2]) for d in s)
                    for s in sets]
            r = self.scan(flash(b'BC85' if model == 'EL71' else b'BC75', model.encode()))
            with patch.object(stock_flash, 'board_sets', return_value=sets):
                problems = stock_flash.check(r)[0].problems
            self.assertTrue(any('880D' in p for p in problems), (model, problems))

    def test_no_table(self):
        self.assertEqual(self.scan(b'\xff' * 0x40000)['tables'], [])

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], 0
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            verdict, supported = stock_flash.check(stock_flash.scan(path))
            if supported:
                seen += 1
                problems += verdict.problems
                if not verdict.checked:
                    problems.append(f'{path.name}: no chip compared')
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no dump of a supported phone in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
