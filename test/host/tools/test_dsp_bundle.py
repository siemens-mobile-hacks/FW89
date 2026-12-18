# SPDX-License-Identifier: MIT
"""tools/dsp_bundle.py on synthetic fullflashes: no stock data."""
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import dsp_bundle  # noqa: E402


def words(*w):
    return struct.pack(f'<{len(w)}H', *w)


# PLOAD P:0000 of 256 words, DLOAD D:61E6 of 1 word, BRANCH P:0020: the stock's shape.
STREAM = words(0, 0, 0x100, *range(0x100)) + words(1, 0x61E6, 1, 0xAAAA) + words(2, 0x20)
OTHER = words(0, 0, 0x100, *range(1, 0x101)) + words(2, 0x20)


class Bundle(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.gen = self.root / 'gen'
        self.gen.mkdir()
        self.dsp = {'mask': 0x0801, 'stream': 0xA0001000,
                    'stream_sha256': [hashlib.sha256(STREAM).hexdigest()]}
        (self.gen / 'flashmap.json').write_text(json.dumps({'dsp': self.dsp}))

    def flash(self, at, stream=STREAM, name='ff.bin'):
        data = bytearray(b'\xff' * 0x10000)
        data[0x200:0x200 + len(OTHER)] = OTHER
        data[at:at + len(stream)] = stream
        path = self.root / name
        path.write_bytes(data)
        return path

    def generate(self, env):
        logged = []
        with patch.dict('os.environ', env, clear=True):
            missing = dsp_bundle.generate(['el71'], self.gen, logged.append)
        return missing, (self.gen / dsp_bundle.HEADER).read_text(), logged

    def test_at_the_address_and_elsewhere(self):
        for at in (0x1000, 0x4002):
            missing, text, _ = self.generate({'FW89_FULLFLASH_EL71': str(self.flash(at))})
            self.assertEqual(missing, [])
            self.assertIn('FW89_PHONE_EL71', text)
            self.assertIn(f'*from = 0x{0xA0000000 + at:08x}u;', text)
            self.assertIn(f'*size = {len(STREAM)}u;', text)
            self.assertIn('*mask = 0x0801u;', text)
            self.assertIn('0x46,0x57,0x38,0x39,0x2d,0x44,0x53,0x50', text)  # the marker

    def test_audio_donor_first(self):
        env = {'FW89_AUDIO_EL71': str(self.flash(0x3000, name='donor.bin')),
               'FW89_FULLFLASH_EL71': str(self.flash(0x1000))}
        _, text, logged = self.generate(env)
        self.assertIn('*from = 0xa0003000u;', text)
        self.assertIn('FW89_AUDIO_EL71', logged[0])

    def test_no_fullflash_bare_builds_without_stream(self):
        (self.gen / dsp_bundle.HEADER).write_text('stale private bytes')
        missing, text, logged = self.generate({})
        self.assertEqual(missing, ['el71'])
        self.assertNotIn('stale', text)
        self.assertNotIn('dsp_bundled_el71', text)
        self.assertIn('return NULL;', text)
        self.assertIn('WARNING', logged[0])

    def test_no_fullflash_fails_an_image(self):
        (self.gen / dsp_bundle.HEADER).write_text('stale private bytes')
        with patch.dict('os.environ', {}, clear=True):
            with self.assertRaisesRegex(ValueError, 'FW89_FULLFLASH_EL71'):
                dsp_bundle.generate(['el71'], self.gen, lambda _: None, required=True)

    def test_unaccepted_fails(self):
        changed = bytearray(STREAM)
        changed[100] ^= 1
        with self.assertRaisesRegex(ValueError, 'no DSP startup stream that boards/el71.toml'):
            self.generate({'FW89_FULLFLASH_EL71': str(self.flash(0x1000, bytes(changed)))})

    def test_shared_image(self):
        (self.gen / 'flashmap.json').unlink()
        for phone in ('el71', 'e71'):
            (self.gen / f'flashmap-{phone}.json').write_text(json.dumps({'dsp': self.dsp}))
        with patch.dict('os.environ', {'FW89_FULLFLASH_E71': str(self.flash(0x1000))},
                        clear=True):
            missing = dsp_bundle.generate(['el71', 'e71'], self.gen, lambda _: None)
        text = (self.gen / dsp_bundle.HEADER).read_text()
        self.assertEqual(missing, ['el71'])
        self.assertIn('FW89_PHONE_E71', text)
        self.assertNotIn('FW89_PHONE_EL71', text)


if __name__ == '__main__':
    unittest.main()
