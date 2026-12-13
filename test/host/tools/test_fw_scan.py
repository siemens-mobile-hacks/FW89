# SPDX-License-Identifier: MIT
"""tools/fw_scan.py on a synthetic flash: bootcore, model record, audio script, DSP stream."""
import hashlib
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import fw_scan as f  # noqa: E402
import test_audio_scripts as synth  # noqa: E402

SIZE = 2 << 20
SCRIPT_AT = 0x100000
STREAM_AT = 0x180000


def stream():
	"""A 0801-sized chain: 20 PLOAD records of 256 words from P:0000, one DLOAD, the BRANCH."""
	out = b''
	for i in range(20):
		out += struct.pack('<HHH', 0, i * 256, 256) + bytes([i]) * 512
	out += struct.pack('<HHH', 1, 0x61E6, 2) + b'\x01\x02\x03\x04'
	return out + struct.pack('<HH', 2, 0x0020)


def flash(header=b''):
	d = bytearray(b'\xFF' * SIZE)
	d[0x200:0x204] = b'\x02\x02LS'
	d[0x870:0x878] = b'BC75\x00\x00\x00\x00'
	d[0x8FC50] = 0x40
	d[0x8FC60:0x8FC70] = b'lg1'.ljust(16, b'\x00')
	d[0x8FC70:0x8FC80] = b'S75'.ljust(16, b'\x00')
	d[0x8FC80:0x8FC90] = b'SIEMENS'.ljust(16, b'\x00')
	img = synth.image(synth.build(), SCRIPT_AT)
	d[SCRIPT_AT:len(img)] = img[SCRIPT_AT:]
	s = stream()
	d[STREAM_AT:STREAM_AT + len(s)] = s
	return header + bytes(d)


class Scan(unittest.TestCase):
	def scan(self, data):
		with tempfile.TemporaryDirectory() as tmp:
			p = Path(tmp) / 'flash.bin'
			p.write_bytes(data)
			f.init_worker(None)
			return f.scan_file(str(p))

	def check(self, r):
		self.assertEqual((r['model'], r['sw'], r['lang']), ('S75', '40', 'lg1'))
		self.assertEqual((r['bootcore'], r['bootcore_version']), ('BC75', 0x0202))
		self.assertEqual((r['family'], r['kind'], r['flash_size']), ('SGOLD2', 'SGOLD2', SIZE))
		words = synth.build()
		self.assertEqual(r['scripts'], [{'address': f.FLASH_BASE + SCRIPT_AT, 'words': len(words),
			'version': 0x10, 'hwid': 0x28, 'table': True, 'sha256': hashlib.sha256(
				struct.pack('<%dH' % len(words), *words)).hexdigest()}])
		s = stream()
		self.assertEqual(r['streams'], [{'address': f.FLASH_BASE + STREAM_AT, 'bytes': len(s),
			'pload': 20 * 256, 'dload': 2, 'sha256': hashlib.sha256(s).hexdigest()}])

	def test_plain(self):
		r = self.scan(flash())
		self.check(r)
		self.assertFalse(r['fbk'])
		self.assertIn('S75 v40 BC75/0202', f.fmt(r, False))

	def test_benq_siemens(self):
		d = bytearray(flash())
		d[0x8FC50] = 0x45
		d[0x8FC70:0x8FC80] = b'E71'.ljust(16, b'\0')
		d[0x8FC80:0x8FC90] = b'BENQ-SIEMENS'.ljust(16, b'\0')
		self.assertEqual(f.model_record(d), ('E71', '45', 'lg1', 0xA008FC70))
		d[0x8FC8C] = ord('X')
		self.assertIsNone(f.model_record(d)[0])

	def test_fbk(self):
		hdr = b'FBK\x00' + struct.pack('<III', 1, f.FLASH_BASE, SIZE)
		r = self.scan(flash(hdr))
		self.assertTrue(r['fbk'])
		self.check(r)

	def test_broken_chain(self):
		d = bytearray(flash())
		d[STREAM_AT + 518:STREAM_AT + 520] = b'\x09\x00'
		self.assertEqual(self.scan(bytes(d))['streams'], [])

	def test_unidentified(self):
		r = self.scan(b'\x00' * SIZE)
		self.assertEqual((r['kind'], r['model'], r['scripts'], r['streams']),
			('unidentified', None, [], []))

	def test_code_compare(self):
		code = b''.join(hashlib.sha256(bytes([i, j])).digest() for i in range(4) for j in range(128))
		ref = bytearray(b'\xFF' * 0x20000)
		ref[0x1000:0x1000 + len(code)] = code
		d = b'\x00' * 0x3000 + code
		lo = f.FLASH_BASE + 0x1000
		at, share = f.compare_code(d, bytes(ref), (lo, lo + len(code)))
		self.assertEqual((at, share), (f.FLASH_BASE + 0x3000, 1.0))


if __name__ == '__main__':
	unittest.main()
