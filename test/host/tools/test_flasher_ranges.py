# SPDX-License-Identifier: MIT
"""No phone dumps required. Validate the portable tool against boardgen."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import flasher_ranges as f  # noqa: E402


def synthetic(board):
    """Construct known stock identification fields without any handset data."""
    data = bytearray(b'\xff') * f.SIZE
    core, version, model = (0x870, 0x200, 0x210) if board == 's75' else (0xc70, 0x1200, 0x3e000)
    data[core:core + 4] = b'BC75' if board == 's75' else b'BC85'
    struct.pack_into('<H2s', data, version, 514 if board == 's75' else 768, b'LS')
    tag = board.upper().encode().ljust(8, b'\0')
    data[model:model + 8] = data[0x8fc70:0x8fc78] = tag
    vendor = b'BENQ-SIEMENS\0' if board == 'e71' else b'SIEMENS\0'
    data[0x8fc80:0x8fc80 + len(vendor)] = vendor
    struct.pack_into('<I4s', data, 0x80038, 0xa0080000 if board == 's75' else 0xa0090000, b'CJKT')
    data[0x40000] = data[0x3fa0000] = 7
    return data


def image():
    data = bytearray(b'\xff') * 0x70401
    struct.pack_into('<II', data, 0, 0xe51ff004, 0xa0080100)
    struct.pack_into('<I8sBBH', data, 56, 0xa0080000, b'CJKTFW89', 1, 4, 2)
    struct.pack_into('<H8sII', data, 0x52, 0, b'132x176', len(data), 0xa0f80000)
    for i, (kind, start, size) in enumerate([
            (16, 0xa0080000, 0xf00000), (17, 0xa0f80000, 0x40000),
            (18, 0xa0fc0000, 0x40000), (21, 0xa1000000, 0x800000)]):
        struct.pack_into('<III', data, 0x84 + i * 12, kind, start, size)
    data[0x64:0x84] = bytes(32)
    data[0x64:0x84] = hashlib.sha256(data).digest()
    return data


class Ranges(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.maps = {}
        with tempfile.TemporaryDirectory() as directory:
            for board in f.MAPS:
                args = ['--board', board, '--out', directory]
                args += ['--image', 'sgold2-240x320' if board in ('e71', 'el71') else 'sgold2-132x176']
                subprocess.run([sys.executable, ROOT / 'tools/boardgen/boardgen.py', *args],
                               capture_output=True, check=True)
                cls.maps[board] = json.loads((Path(directory) / 'flashmap.json').read_bytes())

    def test_pinned_maps(self):
        for board, m in self.maps.items():
            f.check_map(board, m)
            with self.assertRaises(ValueError):
                f.check_map(board, dict(m, stock_ffs=[]))
            with self.assertRaises(ValueError):
                f.check_map(board, dict(m, dsp={'stream_sha256': ['0' * 64]}))
        with self.assertRaises(ValueError):
            f.check_map('s68', self.maps['s75'])

    def test_shared_image_distinct_backups(self):
        for board, other in [('el71', 'e71'), ('e71', 'el71')]:
            original = synthetic(board)
            f.check_base(board, original, self.maps[board])
            with self.assertRaises(ValueError):
                f.check_base(other, original, self.maps[other])
            original[0x8fc80] ^= 1
            with self.assertRaises(ValueError):
                f.check_base(board, original, self.maps[board])

    def test_identity_and_payload(self):
        original = synthetic('s68')
        m = self.maps['s68']
        f.check_base('s68', original, m)
        with self.assertRaises(ValueError):
            f.check_base('el71', original, self.maps['el71'])
        original[0x3fa0000] = 255
        with self.assertRaises(ValueError):
            f.check_base('s68', original, m)
        img = image()
        f.check_image(img, m)
        with self.assertRaises(ValueError):
            f.check_image(img, self.maps['el71'])
        img[-1] ^= 1
        with self.assertRaises(ValueError):
            f.check_image(img, m)

    def test_round_trip(self):
        for board, unit in [('s75', 0x20000), ('s68', 0x40000)]:
            m = self.maps[board]
            original, img = synthetic(board), image()
            with patch.object(f, 'stock_area', return_value=b'S' * f.SLOT):
                spans = f.prepare(board, original, img, m)
            self.assertEqual([(start, len(data)) for start, data in spans], [
                (0xf80000, 0x40000), (0x80000 + unit, 0x80000 - unit), (0x80000, unit)])
            installed = original.copy()
            for start, data in spans:
                installed[start:start + len(data)] = data
            with tempfile.TemporaryDirectory() as directory:
                out = Path(directory) / 'private'
                f.emit(out, board, original, img, json.dumps(m).encode(), spans, installed)
                with self.assertRaises(FileExistsError):
                    f.emit(out, board, original, img, json.dumps(m).encode(), spans, installed)
                doc = json.loads((out / 'manifest.json').read_text())
                actual = original.copy()
                for i, entry in enumerate(doc['buffers']):
                    payload = (out / entry['file']).read_bytes()
                    self.assertEqual(entry['sha256'], f.sha(payload))
                    self.assertEqual(entry['use_from_offset'], 0)
                    at = entry['from_address']
                    actual[at:at + entry['size']] = payload
                    if i == 2:
                        self.assertEqual(installed, actual)
                self.assertEqual(original, actual)
            actual = installed.copy()
            for v in m['stock_ffs']:
                actual[v['start'] - f.BASE] ^= 1
            with self.assertRaises(ValueError):
                f.verify_readback(installed, actual, m)
            f.verify_readback(installed, actual, m, after_boot=True)
            actual[0x40000] ^= 1
            with self.assertRaises(ValueError):
                f.verify_readback(installed, actual, m, after_boot=True)

    def test_install_order_with_service_hook(self):
        startup, body = b't' * f.SLOT, b'b' * 0x80000
        spans = [(f.STOCK, b's'), (f.ENTRY + f.SLOT, body), (f.ENTRY, startup)]
        img = bytearray(0x10000)
        self.assertEqual(f.install_order(spans, img), spans)
        struct.pack_into('<I', img, f.HOOK, f.HOOK_MAGIC)
        self.assertEqual(f.install_order(spans, img), [(f.ENTRY, startup + body), spans[0]])

    def test_resource_hashes(self):
        stream = struct.pack('<5H', 0, 0, 1, 0xabcd, 2) + bytes(2)
        dsp = dict(stream=f.BASE, stream_sha256=[f.sha(stream)], mask=0x801)
        self.assertEqual(f.dsp_stream(b'xx' + stream, dsp)[3], 2)
        with self.assertRaises(ValueError):
            f.dsp_stream(b'xx' + stream[:-1] + b'x', dsp)
        with self.assertRaises(ValueError):
            f.temperature_table(b'x' * 500)
        with self.assertRaises(ValueError):
            f.audio_script(b'x' * 500, self.maps['el71']['audio'])
