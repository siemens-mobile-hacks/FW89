# SPDX-License-Identifier: MIT
"""The Bluetooth start commands taken from a fullflash (tools/bt_script.py). No phone data needed."""
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import bt_script  # noqa: E402


def record(action, body):
    return struct.pack('<HH', action, len(body)) + body


def send(op, params=b''):
    return (record(1, struct.pack('<BHB', 1, op, len(params)) + params)
            + record(2, struct.pack('<IIBBBBHB', 5000, 7, 4, 14, 4, 1, op, 0)))


def script(version, *commands):
    return (bt_script.MAGIC + bytes(24) + record(6, f'# Version:{version}\0'.encode())
            + send(0xff36, struct.pack('<I', 921600)) + record(3, bytes(8))
            + b''.join(send(*c) for c in commands) + send(0xff0c, b'\1\1'))


PACK = [(0xfe37, b'\4\33'), (0xff05, b'\0\0\0\0\2ab'), (0xfe38,)]


class BtScript(unittest.TestCase):
    def test_newest_script(self):
        flash = (b'\xff' * 100 + script('001', *PACK) + b'\0' * 7
                 + script('006', *PACK, (0x0c18, b'\x80\x3e'), (0xff56, b'\0')) + b'\1\0\0\0rubbish')
        at, version, commands = bt_script.newest(flash)
        self.assertEqual((flash[at:at + 4], version), (b'BTSB', '006'))
        self.assertEqual(bt_script.vendor_commands(commands),
                         [(0xfe37, b'\4\33'), (0xff05, b'\0\0\0\0\2ab'), (0xfe38, b''), (0xff56, b'\0')])

    def test_damaged(self):
        whole = script('006', *PACK)
        self.assertIsNone(bt_script.newest(b'\xff' * 1000))
        for cut in range(len(bt_script.MAGIC), len(whole) - 20):
            self.assertIsNone(bt_script.newest(whole[:cut]))
        for commands in ([], PACK[:2], PACK[1:], [PACK[0], PACK[2], PACK[1]], [*PACK, (0xfe13, b'')]):
            with self.assertRaises(ValueError):
                bt_script.vendor_commands(bt_script.newest(script('006', *commands))[2])

    def test_header(self):
        with tempfile.TemporaryDirectory() as directory:
            gen = Path(directory)
            same, other = gen / 'same.bin', gen / 'other.bin'
            same.write_bytes(script('007', *PACK))
            other.write_bytes(script('005', PACK[0], (0xff05, b'\0\0\0\0\1c'), PACK[2]))
            with patch.dict(os.environ, {'FW89_FULLFLASH_EL71': str(same), 'FW89_AUDIO_E71': str(same),
                                         'FW89_FULLFLASH_S75': str(other)}, clear=True):
                bt_script.generate(['el71', 'e71', 's75'], gen, lambda text: None)
                text = (gen / bt_script.HEADER).read_text()
                self.assertEqual(text.count('static const uint8_t'), 2)
                self.assertEqual(text.count('return bt_script_el71;'), 2)
                self.assertIn('0x37,0xfe,0x02,0x04,0x1b,0x05,0xff,0x07,', text)
                with self.assertRaisesRegex(ValueError, 'FW89_FULLFLASH_S68'):
                    bt_script.generate(['s68'], gen, lambda text: None)
                other.write_bytes(b'\xff' * 100)
                with self.assertRaisesRegex(ValueError, 'no Bluetooth start script'):
                    bt_script.generate(['s75'], gen, lambda text: None)


if __name__ == '__main__':
    unittest.main()
