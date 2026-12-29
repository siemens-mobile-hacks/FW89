# SPDX-License-Identifier: MIT
"""The SGOLD stocks' camera data as siecamera's scripts (tools/re/stock_sgold_camera.py), on made-up data; and on
the dumps that a developer has (the tool's --check)."""
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_sgold_camera as sc  # noqa: E402


def compiler(sensor=1, phone='cx65', tables=None, flags=('half',)):
    return sc._Compiler(sensor, phone, tables or {}, list(flags))


def step(name, form='', *values):
    return struct.pack('<B' + form, sc.OP[name], *values)


class ScriptTest(unittest.TestCase):
    def test_steps(self):
        got = compiler(tables={'t': bytes([1, 2, 3, 4])}).compile('@t 5=6 ~7 +half half{8=9} 10?80=0*3~2')
        self.assertEqual(got, step('WRITE', 'B6B', 3, 1, 2, 3, 4, 5, 6) + step('SLEEP', 'B', 7) + step('SET', 'B', 0) +
                         step('IF', 'BH', 0, 4) + step('WRITE', '3B', 1, 8, 9) + step('WAIT', '3H2B', 0x10, 0x80, 0, 3, 2))

    def test_long_table(self):
        got = compiler(tables={'t': bytes(2 * 300)}).compile('@t')
        self.assertEqual((got[:2], got[512:514]), (step('WRITE', 'B', 255), step('WRITE', 'B', 45)))

    def test_errors(self):
        for text in ('nonsense', 'clock(1)', '+other'):
            with self.subTest(text=text), self.assertRaises(ValueError):
                compiler().compile(text)

    def test_width(self):
        self.assertEqual(compiler(6).compile('2062=5'), step('WRITE', 'BHB', 1, 0x2062, 5))
        self.assertEqual(compiler(10, 'cx75').compile('13A=100'), step('WRITE', 'BHH', 1, 0x13A, 0x100))


class HeaderTest(unittest.TestCase):
    SENSOR = dict(id=1, bus=0x3C, access=0, input=0x20, again=7, flicker=(), size=(640, 480), probe=b'\1', init=b'\2\1\2',
                  off=b'\1', light=b'', mode=(b'\1',) * 8, white=(b'\2\3',) * 4, bright=(b'\1',) * 7, aux=())

    def test_shared(self):
        """The same script and the same sensor are kept once."""
        pool = sc.Pool()
        for phone in ('cx65', 'cx70'):
            pool.phone(phone, [dict(self.SENSOR)])
        self.assertEqual((len(pool.sensors), dict(pool.phones)), (1, {'cx65': [0], 'cx70': [0]}))
        self.assertEqual(bytes(pool.code), bytes([0, 1, 0, 2, 1, 2, 0, 2, 3, 0]))

    def test_compiles(self):
        full, empty = sc.Pool(), sc.Pool()
        full.phone('cx65', [self.SENSOR])
        for phone in sc.SENSORS:
            empty.phone(phone, [])
        for pool in (full, empty):
            with tempfile.TemporaryDirectory() as folder:
                Path(folder, 'camera.h').write_text(pool.header())
                Path(folder, 'a.c').write_text('#define FW89_SGOLD_CAMERA_IMPLEMENTATION\n#include "camera.h"\n')
                subprocess.run(['cc', '-std=c17', '-Wall', '-Werror', '-Wno-unused-const-variable', '-Wno-unused-variable',
                                f'-I{ROOT}/third_party/siecamera/include', '-fsyntax-only', f'{folder}/a.c'], check=True)

    def test_vendor_tables(self):
        pool, source = sc.build({}, self.fail, vendor=True)
        self.assertIsNone(sc.warning(source))
        for phone, sensors in pool.phones:
            self.assertEqual(len(sensors), len(sc.SENSORS[phone]))

    def test_without_dumps(self):
        pool, source = sc.build({}, self.fail)
        self.assertEqual({len(own) for _, own in pool.phones}, {0})
        self.assertIn('no camera on these phones', sc.warning(source))
        self.assertNotIn('SP65', sc.warning(source))


class DumpTest(unittest.TestCase):
    def test_known(self):
        dumps = sc.routes.dumps()
        if not dumps:
            self.skipTest('no SGOLD dump')
        pool, source = sc.build(dumps, lambda _: None)
        for phone, own in pool.phones:
            if source.get(phone):
                self.assertEqual(len(own), len(sc.SENSORS[phone]), phone)


if __name__ == '__main__':
    unittest.main()
