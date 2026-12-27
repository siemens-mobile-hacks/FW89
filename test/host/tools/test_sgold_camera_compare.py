# SPDX-License-Identifier: MIT
"""siecamera's Epson bridges next to the SGOLD stocks' own code, executed (tools/re/sgold_camera_compare.py). Runs
only where a developer has installed Unicorn (GPL-2.0, optional, not part of FW89) and the owner's dumps are
known; else ctest shows it as skipped. One phone of each kind of bridge and code is run, and wrong sequences
must be noticed. The tool by itself runs every phone."""
import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import sgold_camera_compare as sc  # noqa: E402

PATHS = sc.routes.dumps()
PHONES = ('s66', 'cx65', 'c65', 'c72', 'cx75')


@unittest.skipUnless(importlib.util.find_spec('unicorn'),
                     'Unicorn is not installed (optional, not part of FW89): nothing was compared')
@unittest.skipUnless({*PHONES} <= set(PATHS), 'no dumps of the reference phones: nothing was compared')
class SgoldCameraCompareTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dumps = {p: Path(PATHS[p]).read_bytes() for p in PHONES}
        cls.scripts, _ = sc.stock.build(PATHS, lambda _: None)
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.lib = sc.library(cls.tmp.name)

    def test_phones(self):
        for phone in PHONES:
            with self.subTest(phone=phone):
                r = sc.compare(phone, self.dumps, self.scripts, self.lib, seeds=1)
                self.assertEqual(r.different, [])
                self.assertGreater(r.same, 60)

    def test_notices(self):
        """Another divisor for the sensor's clock, and a script with one changed value."""
        scripts = sc.stock.Pool()
        scripts.__dict__.update({k: list(v) if isinstance(v, list) else v for k, v in vars(self.scripts).items()})
        own = dict(scripts.phones)['cx65']
        row = list(scripts.sensors[own[0]])
        row[3] = 0x40
        scripts.sensors[own[0]] = tuple(row)
        self.assertTrue(sc.compare('cx65', self.dumps, scripts, self.lib, ('bridge',)).different)
        code = bytearray(self.scripts.code)
        code[self.scripts.sensors[own[0]][9] + 6] ^= 1
        scripts.code, scripts.sensors = code, self.scripts.sensors
        self.assertTrue(sc.compare('cx65', self.dumps, scripts, self.lib, ('sensors',), 1).different)


if __name__ == '__main__':
    unittest.main()
