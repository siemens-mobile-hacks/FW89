# SPDX-License-Identifier: MIT
"""tools/re/stock_panel_rest.py: the wait of a hand-made timer module, the period of a hand-made
refresh timer, the words of hand-made panel functions (instruction words assembled here, no stock
bytes) and the report of a trace. With FW89_STOCK_DUMPS set (a directory of the owner's fullflashes),
every SGOLD dump there must have FW89's waits and words (doc/hw/sgold-small-panels.md)."""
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


START, REFRESH, MODE, STATE = 0x300, 0x340, 0x3A0, 0xA8000000


def panel():
    """A panel's start, refresh and mode function at their offsets. The refresh is a switch on the
    state: 0 sends 11 12 13, 1 sends 21. Mode 1 sends 31 and sets the state, mode 0 clears it and
    calls the refresh."""
    def put(at, words):
        data[at:at + 4 * len(words)] = struct.pack(f'<{len(words)}I', *words)
    data = bytearray(0x400)
    # start: ldr r1, =STATE; mov r0, #0; strb r0, [r1]; bx lr
    put(START, [0xE59F1008, 0xE3A00000, 0xE5C10000, 0xE12FFF1E, STATE])
    # refresh: push {r4, lr}; ldr r1, =STATE; ldrb r0, [r1]; cmp r0, #1; addls pc, pc, r0, lsl #2;
    # b end; b zero; b one
    put(REFRESH, [0xE92D4010, 0xE59F1050, 0xE5D10000, 0xE3500001, 0x908FF100, 0xEA00000A,
                  0xEA000000, 0xEA000006,
                  0xE3A00011, bl(REFRESH + 0x24, SEND), 0xE3A00012, bl(REFRESH + 0x2C, SEND),
                  0xE3A00013, bl(REFRESH + 0x34, SEND), 0xEA000001,
                  # one:
                  0xE3A00000, 0xE1A00000, 0xE8BD8010])
    data[REFRESH + 0x3C:REFRESH + 0x44] = struct.pack('<2I', 0xE3A00021, bl(REFRESH + 0x40, SEND))
    put(REFRESH + 0x5C, [STATE])
    # mode: push {r4, lr}; ldr r1, =STATE; strb r0, [r1]; cmp r0, #0; moveq/bleq refresh;
    # movne r0, #0x31; blne send; pop {r4, pc}
    put(MODE, [0xE92D4010, 0xE59F1018, 0xE5C10000, 0xE3500000,
               0x0A000001, 0xE3A00031, bl(MODE + 0x18, SEND),
               0x0B000000 | bl(MODE + 0x1C, REFRESH) & 0xFFFFFF, 0xE8BD8010, STATE])
    return bytes(data)


def refresh_timer(ticks):
    """mov r0, #1; bleq post; ldr r0, =ticks; bl align; mov r2, r0; ldr r0, =timer; ldr r1, =itself"""
    at = 0x100
    words = [0xE3A00001, 0x0BFFFF00, 0xE59F0010, bl(at + 0xC, 0x40), 0xE1A02000, 0xE59F0008,
             0xE59F1008, 0xE8BD8008, ticks, 0xA8000000, rest.BASE + at]
    return bytes(at) + struct.pack(f'<{len(words)}I', *words) + bytes(0x40)


class PanelRestTest(unittest.TestCase):
    def test_wait(self):
        self.assertEqual(rest.wait_ticks(module(6500)), 6500)
        self.assertEqual(rest.wait_ticks(module(0xA8520988)), 0)  # only an address: no timer
        self.assertIsNone(rest.wait_ticks(bytes(0x400)))
        self.assertIsNone(rest.wait_ticks(module(6500) * 2))

    @unittest.skipUnless(importlib.util.find_spec('capstone'), 'no capstone')
    def test_words(self):
        got = rest.panel_words(panel(), *(rest.BASE + at for at in (START, REFRESH, MODE)))
        self.assertEqual(got, [[0x31], [0x11, 0x12, 0x13], [0x11, 0x12, 0x13], [0x21]])

    def test_refresh_timer(self):
        self.assertEqual(rest.refresh_ticks(refresh_timer(650)), 650)
        self.assertIsNone(rest.refresh_ticks(refresh_timer(0xA8000000)))
        # Without a job of its own: the camera's timer has the same form.
        self.assertIsNone(rest.refresh_ticks(refresh_timer(650).replace(b'\x00\xff\xff\x0b', bytes(4))))

    def test_check(self):
        good = {'file': 'x', 'phone': 'sl65', 'ticks': 0, 'refresh_ticks': 650,
                'panels': {0x2A: list(rest.WORDS[0x2A])}, 'refresh': {0x2A: list(rest.REFRESH[0x2A])},
                'off': {0x2A: list(rest.OFF[0x2A])}}
        self.assertEqual(rest.check(good), [])
        self.assertTrue(rest.check({**good, 'ticks': 6500}))
        self.assertTrue(rest.check({**good, 'refresh_ticks': 866}))
        self.assertTrue(rest.check({**good, 'off': {0x2A: [0x10]}}))
        self.assertTrue(rest.check({**good, 'refresh': {0x2A: [[0x10], []]}}))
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
