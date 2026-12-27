# SPDX-License-Identifier: MIT
"""tools/re/stock_panel_rest.py: the wait of a hand-made timer module, the words of a hand-made mode
function (instruction words assembled here, no stock bytes) and the report of a trace. With
FW89_STOCK_DUMPS set (a directory of the owner's fullflashes), every SGOLD dump there must have FW89's
waits and words (doc/hw/sgold-small-panels.md)."""
import importlib.util
import os
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_panel_rest as rest  # noqa: E402

HANDLER = bytes.fromhex('011c084aff390239103a0029')
SEND, SLEEP = 0x100, 0x200


def module(ticks):
    """ldr r1, [pc, #0] with its literal, then the event handler."""
    code = bytes(0x100) + struct.pack('<HHI', 0x4900, 0x46C0, ticks) + bytes(16)
    return code + HANDLER + bytes(0x100)


def bl(at, target):
    return 0xEB000000 | (target - at - 8) // 4 & 0xFFFFFF


def mode_function():
    """push {r4, lr}; mov r4, r0; cmp r4, #1; send(4A40 or 4A04); sleep(5); pop {r4, pc}"""
    words = [0xE92D4010, 0xE1A04000, 0xE3540001, 0x059F0010, 0x159F0010, bl(0x14, SEND),
             0xE3A00005, bl(0x1C, SLEEP), 0xE8BD8010, 0x4A40, 0x4A04]
    return struct.pack(f'<{len(words)}I', *words).ljust(0x300, b'\0')


class PanelRestTest(unittest.TestCase):
    def test_wait(self):
        self.assertEqual(rest.wait_ticks(module(6500)), 6500)
        self.assertEqual(rest.wait_ticks(module(0xA8520988)), 0)  # only an address: no timer
        self.assertIsNone(rest.wait_ticks(bytes(0x400)))
        self.assertIsNone(rest.wait_ticks(module(6500) * 2))

    @unittest.skipUnless(importlib.util.find_spec('capstone'), 'no capstone')
    def test_words(self):
        self.assertEqual(rest.mode_words(mode_function(), rest.BASE), [[0x4A40], [0x4A04]])

    def test_check(self):
        good = {'file': 'x', 'phone': 'sl65', 'ticks': 0, 'panels': {0x2A: list(rest.WORDS[0x2A])}}
        self.assertEqual(rest.check(good), [])
        self.assertTrue(rest.check({**good, 'ticks': 6500}))
        self.assertTrue(rest.check({**good, 'panels': {0x2A: [[0x26, 1], [0x13, 0x38, 0x26, 1]]}}))

    def test_report(self):
        dif = '[ {:.6f}] [DIF] WRITE[4] F1B00020: {:08X} (DIF_TB)'
        light = '[ {:.6f}] [PMIC] WRITE[1] {:02X}: {:02X} (X)'
        lines = [light.format(1, 7, 9), dif.format(10, 0x401), light.format(36, 7, 9),
                 dif.format(37, 0x401), dif.format(66, 0x26), dif.format(66.0001, 0),
                 '[ 80.000000] [KEYPAD] READ[4] X', light.format(80.001, 7, 0xD),
                 dif.format(80.002, 0x13)]
        got = rest.report(*rest.parse([x.encode() for x in lines]))
        self.assertEqual(got, {'off_at': 36.0, 'new_words': [[30.0, '26 0']],
                               'key_words_ms': [[2.0, '13']], 'key_light_ms': [[1.0, '07=0D']]})

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS') and importlib.util.find_spec('capstone'),
                         'FW89_STOCK_DUMPS not set')
    def test_dumps(self):
        checked = 0
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            result = rest.scan(path)
            if result['phone'] in rest.r65_stock.R65_PANEL_REST_TICKS:
                self.assertEqual(rest.check(result), [])
                checked += 1
        self.assertTrue(checked)


if __name__ == '__main__':
    unittest.main()
