# SPDX-License-Identifier: MIT
"""No phone dumps required. Validate the firmware and resources against boardgen."""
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
import stock_resources as f  # noqa: E402
import embedded_audio  # noqa: E402
import fw89  # noqa: E402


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
    regions = [(16, 0xa0080000, 0x780000), (21, 0xa0800000, 0x800000), (21, 0xa1000000, 0x800000)]
    data = bytearray(b'\xff') * 0x70401
    struct.pack_into('<II', data, 0, 0xe51ff004, 0xa0080110)
    # The shared 132x176 image on flash map 5: header version 2, fw and two apps regions.
    struct.pack_into('<I8sBBH', data, 56, 0xa0080000, b'CJKTFW89', 2, len(regions), 5)
    struct.pack_into('<H8sII', data, 0x52, 0, b'132x176', len(data), 0xffffffff)
    for i, (kind, start, size) in enumerate(regions):
        struct.pack_into('<III', data, 0x84 + i * 12, kind, start, size)
    data[0x64:0x84] = bytes(32)
    data[0x64:0x84] = hashlib.sha256(data).digest()
    return data


class Resources(unittest.TestCase):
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

    def test_tagless_base(self):
        """One rule with fw89img (board-e71.md fact 4): no bootcore tag defers to the record."""
        for board, other in [('e71', 'el71'), ('el71', 'e71')]:
            with self.subTest(board=board):
                original = synthetic(board)
                original[0x3e000:0x3e008] = b'\xff' * 8
                f.check_base(board, original, self.maps[board])
                with self.assertRaises(ValueError):
                    f.check_base(other, original, self.maps[other])
                original[0x3e000:0x3e008] = other.upper().encode().ljust(8, b'\0')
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
        old = image()
        old[0x44] = 1
        old[0x64:0x84] = bytes(32)
        old[0x64:0x84] = hashlib.sha256(old).digest()
        with self.assertRaisesRegex(ValueError, 'header version 2'):
            f.check_image(old, m)

    def test_compact_install(self):
        for board in ('s75', 's68', 'c81'):
            with self.subTest(board=board):
                self.check_install(board)

    def check_install(self, board):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            (out / 'gen').mkdir()
            (out / 'gen/flashmap.json').write_text(json.dumps(self.maps[board]))
            img = image()
            (out / f'fw89-{board}.img').write_bytes(img)
            with patch.object(fw89, 'out_dir', return_value=out):
                fw89.publish_install(board)
                self.assertFalse(list(out.glob('*.bin')))
                with patch.object(f, 'embedded', return_value=True):
                    fw89.publish_install(board)
                path, = out.glob('*.bin')
                self.assertEqual(path.name, f'FW89_{board.upper()}_From_0008.bin')
                self.assertEqual(path.read_bytes(), img.ljust(0x80000, b'\xff'))
                self.assertFalse(list(out.rglob('*.zip')))

    def test_vendor_resources(self):
        for name in json.loads((f.VENDOR / 'sha256.json').read_bytes()):
            self.assertTrue(f.vendor(name))
        for phone, m in self.maps.items():
            bank = f.vendor(f'{phone}.f89s')
            self.assertEqual(f.index_size(bank), len(bank))
            self.assertTrue(f.embedded(f.marker(phone) + bank, phone, m))

    def test_one_dump_for_shared_image(self):
        with tempfile.TemporaryDirectory() as directory:
            gen = Path(directory)
            for phone, m in self.maps.items():
                (gen / f'flashmap-{phone}.json').write_text(json.dumps(m))
            for phone in self.maps:
                group = [p for p in self.maps if f.IMAGE[p] == f.IMAGE[phone]]
                path = gen / 'dump'
                path.write_bytes(synthetic(phone))
                env = {f'FW89_FULLFLASH_{phone.upper()}': str(path)}
                with patch.dict('os.environ', env, clear=True), patch.object(
                        f, 'stock_area', return_value=f.vendor(f'{phone}.f89s')) as area:
                    fallback = embedded_audio.generate(group, gen)
                    area.assert_called_once()
                    self.assertEqual(set(fallback), set(group) - {phone})
                    for sibling, (_, stream) in fallback.items():
                        self.assertIn(f.sha(stream), self.maps[sibling]['dsp']['stream_sha256'])
                with patch.dict('os.environ', env, clear=True), self.assertRaises(ValueError):
                    embedded_audio.generate(group, gen)

    def test_no_donor(self):
        with tempfile.TemporaryDirectory() as directory, patch.dict('os.environ', {}, clear=True):
            root = Path(directory)
            phones = ['s75', 's68', 'c81']
            for phone in phones:
                (root / f'flashmap-{phone}.json').write_text(json.dumps(self.maps[phone]))
            fallback = embedded_audio.generate(phones, root)
            self.assertEqual(set(fallback), set(phones))
            header = root / 'fw89_embedded.h'
            for phone in phones:
                self.assertIn(f'resources_{phone}[]', header.read_text())
            saved = header.read_bytes()
            with patch.object(f, 'vendor', return_value=b'corrupt'), self.assertRaises(ValueError):
                embedded_audio.generate(phones, root)
            self.assertEqual(header.read_bytes(), saved)

    def test_reject_damaged_index(self):
        for tail in (b'', b'F89S', bytes(4096), f.marker('s75')):
            with self.assertRaises(ValueError):
                f.embedded(f.marker('s75') + tail, 's75', {})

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
