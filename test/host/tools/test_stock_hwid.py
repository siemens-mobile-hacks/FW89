# SPDX-License-Identifier: MIT
"""tools/re/stock_hwid.py: finds the hardware check, the strap table and the type folding in a
synthetic flash (hand-assembled, no stock bytes), and --check fails when boardgen's R65 table or
an SGOLD2 board's hardware_id and the stock disagree. With FW89_STOCK_DUMPS set (a directory of
the owner's fullflashes), every dump of a supported phone must be compared and agree
(doc/hw/sgold-hwid.md, D84 amendment 2026-12-16)."""
from contextlib import redirect_stderr
import importlib.util
import io
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_hwid', ROOT / 'tools/re/stock_hwid.py')
stock_hwid = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_hwid)
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools/re'))
from boardgen import boardgen  # noqa: E402
from stock_identity import Verdict, report  # noqa: E402


def flash(model=b'S65', mobile_type=6, inline=False, sgold2=False):
    """An SGOLD stock checking +0x2A, or with sgold2 a BC85 one checking its ID at +0x28."""
    data = bytearray(b'\xff' * 0x90000)
    if sgold2:
        data[0xC70:0xC74] = b'BC85'
        data[0x3E000:0x3E000 + len(model) + 1] = model + b'\0'
    else:
        data[0x870:0x874] = b'BC65'
        data[0x210:0x210 + len(model) + 1] = model + b'\0'
    for i, pin in enumerate([68, 67, 66, 69, 70, 71, 72, 73]):
        data[0x1000 + i * 8:0x1008 + i * 8] = bytes([i, pin, 0x00, 0x01, 1, 0, 0, 0])
    words = [0xE3A04000 | mobile_type,          # 2000 mov r4, #type
             0xE1D002B8 if sgold2 else 0xE1D002BA,  # 2004 ldrh r0, [r0, #0x28 or #0x2A]
             0xE1500004,                        # 2008 cmp r0, r4
             0x08BD8010,                        # 200C popeq {r4, pc}
             0xE28F00E8]                        # 2010 add r0, pc, #0xE8 -> 2100
    if inline:
        words[0], words[2] = 0xE1A00000, 0xE3500000 | mobile_type
    struct.pack_into(f'<{len(words)}I', data, 0x2000, *words)
    data[0x2100:0x210B] = b'Invalid HW\0'
    struct.pack_into('<3I', data, 0x3000, 0xE200201F, 0xE3520001, 0xE1C322BA)
    return bytes(data)


class StockHwidTest(unittest.TestCase):
    def scan(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_hwid.scan(path)

    def test_register_compare(self):
        r = self.scan(flash())
        self.assertEqual(r['model'], 'S65')
        self.assertEqual([(c['field'], c['value']) for c in r['checks']], [(0x2A, 6)])
        self.assertEqual(r['strap_tables'], [{'address': 'A0001000', 'setup': '0100'}])
        self.assertEqual(r['type_folding'], {'writer': 'A0003000', 'folded_types': [1]})
        self.assertEqual(stock_hwid.check(r), (Verdict(['mobile type 6'], [], []), True))

    def test_inline_compare(self):
        r = self.scan(flash(b'S66', 6, inline=True))
        self.assertEqual([(c['field'], c['value']) for c in r['checks']], [(0x2A, 6)])

    def test_mismatch(self):
        r = self.scan(flash(b'M65', 5))
        self.assertEqual(stock_hwid.check(r)[0].problems,
                         ['m65: boardgen requires type 4, the stock 5'])
        with patch.dict(boardgen.R65, {'m65': (321, None)}):
            self.assertIn('requires type None', stock_hwid.check(r)[0].problems[0])

    def test_no_check(self):
        data = bytearray(flash(b'CX70'))
        data[0x2100:0x210B] = b'\xff' * 11
        r = self.scan(bytes(data))
        self.assertEqual(r['checks'], [])
        self.assertEqual(stock_hwid.check(r)[0].checked, ['no mobile type check, as in R65'])
        r['model'] = 'S65'
        self.assertIn('the stock has no check', stock_hwid.check(r)[0].problems[0])

    def test_sgold2_hardware_id(self):
        r = self.scan(flash(b'EL71', 40, sgold2=True))
        self.assertEqual(r['model'], 'EL71')
        self.assertEqual([(c['field'], c['value']) for c in r['checks']], [(0x28, 40)])
        self.assertEqual(stock_hwid.check(r), (Verdict(['hardware ID 408'], [], []), True))
        r = self.scan(flash(b'S68', 40, sgold2=True))
        self.assertEqual(stock_hwid.check(r)[0].problems,
                         ['s68: boards/s68.toml has hardware_id 404, the stock requires 408 '
                          '(+0x28 = 40)'])

    def test_tagless_bc85_named_by_record(self):
        data = bytearray(flash(b'E71', 45, sgold2=True))
        data[0x3E000:0x3E008] = b'\xff' * 8
        self.assertIsNone(self.scan(bytes(data))['model'])
        data[0x8FC70:0x8FC74] = b'E71\0'
        data[0x8FC80:0x8FC8D] = b'BENQ-SIEMENS\0'
        r = self.scan(bytes(data))
        self.assertEqual(r['model'], 'E71')
        self.assertEqual(stock_hwid.check(r)[0].checked, ['hardware ID 413'])

    def test_supported_phone_with_nothing_compared_fails(self):
        data = bytearray(flash(b'EL71', 40, sgold2=True))
        data[0x2100:0x210B] = b'\xff' * 11
        verdict, supported = stock_hwid.check(self.scan(bytes(data)))
        self.assertEqual((verdict.checked, supported), ([], True))
        with redirect_stderr(io.StringIO()) as err:
            self.assertTrue(report('flash.bin', verdict, supported))
        self.assertIn('UNCHECKED flash.bin: no hardware ID check', err.getvalue())
        verdict, supported = stock_hwid.check(self.scan(flash(b'SL75', 46, sgold2=True)))
        self.assertEqual((verdict.unchecked, supported), (['SL75: no FW89 board'], False))
        with redirect_stderr(io.StringIO()):
            self.assertFalse(report('flash.bin', verdict, supported))

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], set()
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            verdict, supported = stock_hwid.check(stock_hwid.scan(path))
            if supported:
                seen.add(path.name)
                problems += verdict.problems + [f'{path.name}: {u}' for u in verdict.unchecked]
                if not verdict.checked:
                    problems.append(f'{path.name}: nothing compared')
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no dump of a supported phone in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
