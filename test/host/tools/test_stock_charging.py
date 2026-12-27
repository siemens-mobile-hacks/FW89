# SPDX-License-Identifier: MIT
"""tools/re/stock_charging.py: finds the battery rows, the supply class records, the measurement
profile, the ADC channel table, the NTC table behind a converter, the regulator's two paths, the
charge's time limit and the single CHARGE_CONTROL write in a synthetic flash (made-up numbers and instruction words assembled
here, no stock bytes); --check fails on another value than R65_CHARGE. With FW89_STOCK_DUMPS set
(a directory of the owner's fullflashes), every SGOLD dump must match R65_CHARGE
(doc/hw/sgold-s66-charging.md)."""
import hashlib
import importlib.util
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_charging', ROOT / 'tools/re/stock_charging.py')
stock_charging = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_charging)

ROW = [0, 700, 4000, 4250, 3000, 4050, 4150, 3950, 4200, 4200, 4280, 2730, 3180, 0, 1000, 100,
       1000, 0, 100, 5, 20, 20, 1, 0]
SUPPLY = [0] * 6 + [1, 6500, 450, 450, 1, 0, 2, 5000, 400, 100, 1, 1, 3, 12000, 700, 700, 1, 0]
PROFILE = [1000, 1000, 1000, 3330, 2, 5, 0]
ADC = [0x2, 0x4018, 0x4018, 0x4018, 0x4008, 0x42, 0x4058, 0x4058, 0x4058, 0x4048]
NTC = [4000 - 30 * i for i in range(110)]
# ldr r12,[r3,#0x24]; ldr r1,[lr,#4]; sub r12,r12,#0xc8; cmp r0,r12; addcs r1,r1,#1; then the cap's
# flag: strhi r5,[lr,#0x34] on the S66, strhs r6,[lr,#0x40] on the S65
PULSED = [0xE593C024, 0xE59E1004, 0xE24CC0C8, 0xE150000C, 0x22811001, 0x858E5034]
PULSED_S65 = [*PULSED[:5], 0x258E6040]
ONOFF = [0xE251CE80, 0x225CCFE9, 0x32614FE9]
CURRENT = [0xE3811080, 0xE3811081, 0xE3811082, 0xE3811083, 0xE3A03021, 0xE58D3000, 0xE3A03001,
           0xE3A01010]


THREE_HOURS, FOUR_HOURS = 0xE3A00E87, 0xE3A00EB4  # mov r0,#2160; mov r0,#2880


def flash(row=ROW, regulator=True, pulsed=PULSED, limit=THREE_HOURS):
    data = bytearray(b'\xff' * 0x60000)
    data[0x870:0x874] = b'BC65'
    data[0x210:0x218] = b'S66'.ljust(8, b'\0')
    put = lambda at, w: struct.pack_into(f'<{len(w)}I', data, at, *w)
    put(0x20000, row + row)
    put(0x21000, SUPPLY + [0xA0010000])
    put(0x22000, PROFILE)
    put(0x23000, ADC)
    struct.pack_into('<110h', data, 0x24000, *NTC)
    # ldr r1,[pc,#8]; mov r2,#220; mov r3,#2; b; .word table
    put(0x10000, [0xE59F1008, 0xE3A020DC, 0xE3A03002, 0xEA000000, 0xA0024000])
    put(0x11000, [0xA0020000])
    if regulator:
        put(0x12000, pulsed)
        put(0x12100, ONOFF)
    put(0x13000, CURRENT)
    put(0x14000, [limit])
    data[0x14128:0x14134] = stock_charging.HANDLER
    data[0x14150:0x14158] = stock_charging.SWITCH
    return bytes(data)


class StockChargingTest(unittest.TestCase):
    def scan(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_charging.scan(path)

    def test_found(self):
        r = self.scan(flash())
        self.assertEqual([(t['address'], t['rows'], t['literal']) for t in r['rows']],
                         [('A0020000', 2, 'A0011000')])
        self.assertEqual(r['supply'][0]['address'], 'A0021000')
        self.assertEqual(r['supply'][0]['next'], 'A0010000')
        self.assertEqual(r['profile'], ['A0022000'])
        self.assertEqual(r['adc'][0]['address'], 'A0023000')
        sha = hashlib.sha256(struct.pack('<110h', *NTC)).hexdigest()
        self.assertEqual(r['ntc'], [{'address': 'A0024000', 'sha256': sha, 'code': ['A0010000']}])
        self.assertFalse(r['el71_ntc'])
        self.assertEqual(r['regulator_at'], {'pulsed': 'A0012008', 'onoff': 'A0012100'})
        self.assertEqual(r['set_current_at'], 'A001300C')
        want = {'row': ROW, 'rows': 2, 'class1': [1, 6500, 450, 450, 1, 0], 'profile': True,
                'adc_ch3': 0x4018, 'ntc': [sha], 'regulator': 's66', 'set_current': 'single',
                'limit': 2160}
        self.assertEqual(stock_charging.summary(r), want)
        with patch.object(stock_charging, 'board_charge', return_value=want):
            self.assertEqual(stock_charging.check(r), [])

    def test_limit(self):
        self.assertEqual(self.scan(flash(limit=FOUR_HOURS))['limit'], 2880)
        self.assertIsNone(self.scan(flash(limit=0xE59F0010))['limit'])

    def test_s65_regulator(self):
        self.assertEqual(self.scan(flash(pulsed=PULSED_S65))['regulator'], 's65')
        self.assertIsNone(self.scan(flash(pulsed=PULSED[:5]))['regulator'])

    def test_check(self):
        row = list(ROW)
        row[7] = 4100
        r = self.scan(flash(row=row, regulator=False))
        problems = stock_charging.check(r)
        self.assertEqual(len(problems), 3, problems)
        self.assertTrue(problems[0].startswith(
            's66: row [0, 700, 4000, 4250, 3000, 4050, 4150, 4100'))
        self.assertIn("ntc ['", problems[1])
        self.assertEqual(problems[2], "s66: regulator None, R65_CHARGE 's66'")
        self.assertEqual(stock_charging.check(self.scan(b'\xff' * 0x1000)), [])

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], 0
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            r = stock_charging.scan(path)
            if r['board']:
                seen += 1
                problems += stock_charging.check(r)
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no SGOLD dump in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
