# SPDX-License-Identifier: MIT
"""tools/re/stock_keypad.py: follows a synthetic mobile-type switch (instruction words assembled
here, no stock bytes) to its key tables in an initialised-data image whose RAM copy sits elsewhere,
decodes matrix, ground and expander records into bsp [out, in] positions, and --check reports a
position or key the bsp has otherwise. With FW89_STOCK_DUMPS set (a directory of the owner's
fullflashes), every SGOLD dump is decoded and checked against its board's bsp key matrix, apart
from the side keys the x75 stocks code differently (doc/hw/sgold-board-facts.md)."""
import importlib.util
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_keypad', ROOT / 'tools/re/stock_keypad.py')
stock_keypad = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_keypad)

BASE, RAM = 0xA0000000, 0xA8720000
IMAGE = 0x20000  # flash offset of the initialised-data image, copied to RAM
TABLES = {'a': 0x20000, 'b': 0x20210, 'x': 0x20420}
COUNTS = 0x30000
STATE = 0xA847AD30
CODE = 0x10000


def mov(rd, v):
    return 0xE3A00000 | rd << 12 | v


def ldr(rd, at, literal):
    return 0xE59F0000 | rd << 12 | (literal - (at + 8))


def b(at, target, link=False):
    return (0xEB000000 if link else 0xEA000000) | ((target - (at + 8)) >> 2 & 0xFFFFFF)


def low(bit):
    return ~(1 << bit) & 0xFFFFFFFF


def flash(model=b'S66'):
    data = bytearray(b'\xff' * 0x40000)
    data[0x870:0x874] = b'BC65'
    data[0x210:0x218] = model.ljust(8, b'\0')
    tables = {
        'a': ([(low(0), 0x2A), (low(1), 0x37), (low(24), 0x3C)], [(low(1), 0x0C)]),
        'b': ([(low(0), 0x2A), (low(9), 0x38)], [(low(1), 0x0C), (low(4), 0x0D), (low(3), 0x0E)]),
        'x': ([(0x26, 0x2A), (0x07, 0x3B), (0x29, 0x0C), (0x49, 0x0D)], []),
    }
    for i, (name, (main, ground)) in enumerate(tables.items()):
        off = TABLES[name]
        data[off:off + 0x210] = bytes(0x210)
        for k, rec in enumerate(main):
            struct.pack_into('<II', data, off + 8 * k, *rec)
        for k, rec in enumerate(ground):
            struct.pack_into('<II', data, off + 0x1E0 + 8 * k, *rec)
        data[COUNTS + 3 * i:COUNTS + 3 * i + 3] = bytes([len(main), len(ground), 4])
    ram = {n: RAM + off - IMAGE for n, off in TABLES.items()}
    counts = {n: BASE + COUNTS + 3 * i for i, n in enumerate(TABLES)}
    pool = CODE + 0x100
    lits = [counts['a'], STATE, ram['a'], ram['b'], counts['b'], ram['x'], counts['x']]
    lit = {v: BASE + pool + 4 * i for i, v in enumerate(lits)}
    words = {}

    def emit(at, w):
        words[at] = w

    pc = BASE + CODE
    emit(pc, 0xE92D4038)                       # stmdb sp!,{r3,r4,r5,lr}
    emit(pc + 4, b(pc + 4, BASE + 0x1000, True))  # bl hwid_get_mobile_type
    emit(pc + 8, mov(5, 0))
    emit(pc + 12, ldr(1, pc + 12, lit[counts['a']]))
    emit(pc + 16, ldr(4, pc + 16, lit[STATE]))
    emit(pc + 20, ldr(2, pc + 20, lit[ram['a']]))
    emit(pc + 24, 0xE350000F)                  # cmp r0,#15
    emit(pc + 28, 0x908FF100)                  # addls pc,pc,r0,lsl #2
    common, six, fifteen, end = pc + 0x80, pc + 0x90, pc + 0xA8, pc + 0xC8
    emit(pc + 32, b(pc + 32, common))          # default
    for k in range(16):
        at = pc + 36 + 4 * k
        emit(at, b(at, six if k == 6 else fifteen if k == 15 else common))
    emit(common, 0xE5841008)                   # str r1,[r4,#8]
    emit(common + 4, 0xE5842004)               # str r2,[r4,#4]
    emit(common + 8, b(common + 8, end))
    emit(six, ldr(0, six, lit[ram['b']]))
    emit(six + 4, 0xE5840004)                  # str r0,[r4,#4]
    emit(six + 8, ldr(0, six + 8, lit[counts['b']]))
    emit(six + 12, 0xE5840008)                 # str r0,[r4,#8]
    emit(six + 16, b(six + 16, end))
    emit(fifteen, ldr(0, fifteen, lit[ram['x']]))
    emit(fifteen + 4, 0xE5840004)
    emit(fifteen + 8, ldr(0, fifteen + 8, lit[counts['x']]))
    emit(fifteen + 12, 0xE5840008)
    emit(fifteen + 16, mov(0, 2))
    emit(fifteen + 20, 0xE5C40000)             # strb r0,[r4,#0]
    emit(fifteen + 24, 0xE8BD8038)             # ldmia sp!,{r3,r4,r5,pc}
    emit(end, 0xE5C45000)                      # strb r5,[r4,#0]
    emit(end + 4, 0xE8BD8038)
    for v, at in lit.items():
        words[at] = v
    for at, w in words.items():
        struct.pack_into('<I', data, at - BASE, w)
    return bytes(data)


class StockKeypadTest(unittest.TestCase):
    def scan(self, data, mobile_type):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_keypad.scan(path, mobile_type)

    def keys(self, r):
        return [(k['name'], *k['pos']) for k in r['keys']]

    def test_selector(self):
        r = self.scan(flash(), 6)
        self.assertEqual(r['selector'], 'A0010018')
        self.assertEqual(r['types']['6'], {'table': 'A0020210', 'counts': 'A0030003', 'kind': 0})
        self.assertEqual(r['types']['0'], r['types']['default'])
        self.assertEqual(r['types']['15']['kind'], 2)
        self.assertEqual(self.keys(r), [('STAR', 0, 0), ('NUM8', 1, 1), ('END_CALL', 1, 10),
                                        ('VOLUME_UP', 4, 10), ('VOLUME_DOWN', 3, 10)])
        self.assertEqual(self.keys(self.scan(flash(), 1)),
                         [('STAR', 0, 0), ('NUM7', 1, 0), ('NAV_DOWN', 0, 3), ('END_CALL', 1, 10)])

    def test_expander(self):
        r = self.scan(flash(b'SK65'), 15)
        self.assertEqual(r['kind'], 'expander')
        self.assertEqual(self.keys(r), [('STAR', 0, 5), ('NAV_UP', 6, 6), ('END_CALL', 0, 10),
                                        ('VOLUME_UP', 2, 10)])

    def test_check(self):
        r = self.scan(flash(), 6)
        good = [('STAR', 0, 0), ('NUM8', 1, 1), ('VOLUME_UP', 4, 10), ('VOLUME_DOWN', 3, 10)]
        with patch.object(stock_keypad, 'board_keys', return_value=([good], 6)):
            self.assertEqual(stock_keypad.check(r), [])
        bad = [('STAR', 0, 0), ('NUM9', 1, 1), ('CAMERA', 4, 10), ('HASH', 0, 2)]
        with patch.object(stock_keypad, 'board_keys', return_value=([bad], 6)):
            problems = stock_keypad.check(r)
        self.assertEqual(problems, [
            's66: stock key VOLUME_DOWN at [3, 10] is not in the bsp',
            's66: bsp key HASH at [0, 2] is not in the stock table',
            's66: at [1, 1] the stock has code 38 (NUM8), the bsp NUM9',
            's66: at [4, 10] the stock has code 0D (VOLUME_UP), the bsp CAMERA'])
        x = self.scan(flash(b'SK65'), 15)
        layout = [('STAR', 0, 5), ('NAV_UP', 6, 6), ('VOLUME_UP', 2, 10)]
        with patch.object(stock_keypad, 'board_keys', return_value=([layout, layout], 15)):
            self.assertEqual(stock_keypad.check(x), [])

    def test_no_selector(self):
        data = bytearray(flash())
        data[CODE + 28:CODE + 32] = bytes(4)
        self.assertIsNone(self.scan(bytes(data), 6)['selector'])

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], 0
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            r = stock_keypad.scan(path)
            if r['board']:
                seen += 1
                self.assertTrue(r['keys'], path.name)
                # The open side-key question of sgold-board-facts.md fact 13.
                side = r['board'] in ('cx75', 'm75', 'cf75')
                problems += [p for p in stock_keypad.check(r)
                             if not (side and ', 10] the stock' in p)]
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no SGOLD dump in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
