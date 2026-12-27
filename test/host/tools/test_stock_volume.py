# SPDX-License-Identifier: MIT
"""tools/re/stock_volume.py and the SGOLD scripts of tools/audio_scripts.py on synthetic images, and
FW89's loudspeaker filters (tools/boardgen/r65_stock.py)."""
import importlib.util
import struct
import sys
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(Path(__file__).resolve().parent), str(ROOT / 'tools/re')]
spec = importlib.util.spec_from_file_location('stock_volume', ROOT / 'tools/re/stock_volume.py')
stock_volume = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_volume)
from test_audio_scripts import cmd, node  # noqa: E402

a, r65 = stock_volume.audio_scripts, stock_volume.r65_stock
OFFSET = 0x1000


def select(name):
    return next(i for i, (n, _) in enumerate(a.SGOLD_SELECTORS) if n == name)


def image(board, steps=None, level=None, words=None, limiters=None, old=False):
    """A flash image with a script that plays as FW89's board data says, or as the arguments do."""
    own_level, own_limiters = r65.R65_SPEAKER_DSP.get(board, (0x4000, 2))
    steps = [stock_volume.MUTE, *(steps or r65.R65_SPEAKER[board][1])]
    level = own_level if level is None else level
    low0, high0, low1, high1 = r65.R65_AUDIO_SCALE[board]
    header = [0x20, 6, 0x0602] + [0x2000, 0x2000, low0, low1, high0, high1] * 2
    header += [0, 0] + [3, 0x1A, 3, 8, 0] if old else [0, 0, 0, 3, 0x21, 3, 0xA, 0, 0]
    header = header if old else header[:2] + [5] + header[2:]
    s = list(header)

    def add(new):
        s.extend(new)
        return len(s) - len(new)

    filters = [cmd(0x2B, 0x412F, *(words or r65.speaker_filter(board, rate) or [0] * 4 + [0x7FFF] + [0] * 4 + [0x7FFF]))
               for rate in stock_volume.RATES]
    p16, p32 = (list(a.SGOLD_SELECTORS[select('SMPCM0')][1]).index(n) for n in ('P16', 'P32'))
    rate = add(node(select('SMPCM0'), *([filters[0]] if i == p16 else [filters[1]] if i == p32 else [cmd(0)]
                                        for i in range(9))))
    limit = [cmd(0x2B, t, *range(18)) for t in (0x4042, 0x4046)[:limiters or own_limiters]]
    volume = add(node(select('VolPlayer'), *(
        [cmd(0x11, 4, g & 0x3F), cmd(0x28, level if i else 0, 0, 5, i + 1)] for i, g in enumerate(steps))))
    on = add(node(select('DL_Dest'), [cmd(0)], [cmd(0x3F, rate), *limit, cmd(0x3F, volume)]))
    s[0xF if old else 0x10] = on
    data = bytearray(b'\xff' * 0x8000)
    data[OFFSET:OFFSET + 2 * len(s)] = struct.pack(f'<{len(s)}H', *s)
    return bytes(data)


def read(data):
    script, = a.find_sgold_scripts(data)
    assert script.offset == OFFSET and script.type == 6 and script.sgold
    return stock_volume.volume(script)


class StockVolumeTest(unittest.TestCase):
    def calibration(self, board, block):
        script, = a.find_sgold_scripts(image(board))
        with mock.patch.object(stock_volume.stock_bootsvc, 'partitions', return_value=[(0, 16, False)]), \
                mock.patch.object(stock_volume.eeprom, 'find', return_value=block and (block, 0, 0)):
            return stock_volume.calibration(script, bytes(16))

    def test_calibration(self):
        for board, words, want in (('s66', (0x1B7A, 0x2000), [0x1B7A, 0x2000]),
                                   ('s66', (0x3001, 0x1000), [0x2000, 0x1000]),
                                   ('sl65', (0x3001, 0x1FFF), [0x3001, 0x2000])):
            self.assertEqual(self.calibration(board, struct.pack('<2H', *words)), want)
        self.assertEqual(self.calibration('s66', None), [0x2000, 0x2000])

    def test_phone_script(self):
        first, second = (mock.Mock(type=t) for t in (0, 4))
        self.assertIs(a.phone_script([first, second], 4), second)
        self.assertIs(a.phone_script([first, second], None), first)
        self.assertIsNone(a.phone_script([first, second], 6))

    def test_every_board(self):
        for board, (_, steps) in r65.R65_SPEAKER.items():
            for old in (False, True):
                got = read(image(board, old=old))
                self.assertEqual(got['steps'], list(steps), board)
                if board in r65.R65_SPEAKER_FILTER:
                    self.assertEqual(stock_volume.check(board, got), [])
                else:  # the synthetic script has no S66 filter
                    self.assertTrue(all('another filter' in p for p in stock_volume.check(board, got)))

    def test_differences(self):
        def problems(board, **other):
            return stock_volume.check(board, read(image(board, **other)))
        self.assertTrue(any('steps' in p for p in problems('c65', steps=[0x8F, 0x83])))
        self.assertTrue(any('level' in p for p in problems('c65', level=0x7FFF)))
        self.assertTrue(any('limiters' in p for p in problems('c65', limiters=1)))
        # A stock that lets less through than FW89's filter does.
        flat = [0, 0, 0, 0, 0x2000] * 2
        self.assertTrue(any('above the stock' in p for p in problems('c65', words=flat)))

    def test_board_data(self):
        for board, (_, steps) in r65.R65_SPEAKER.items():
            self.assertEqual(list(steps), sorted(set(steps), reverse=True), board)
            self.assertTrue(all(0x80 <= g < stock_volume.MUTE for g in steps))
            for rate in stock_volume.RATES:
                words = r65.speaker_filter(board, rate)
                if words is None:
                    continue
                gains = stock_volume.response(words, rate)
                self.assertLess(max(gains), 1.5)   # no boost
                self.assertLess(gains[0], -20)     # little bass
                self.assertGreater(gains[-1], -10)
                for section in (words[:5], words[5:]):  # stable
                    a1, a2 = (w - 0x10000 if w & 0x8000 else w for w in (section[1], section[3]))
                    self.assertTrue(abs(a2) < 32768 and abs(2 * a1) < 32768 + a2)

    def test_no_script(self):
        self.assertEqual(a.find_sgold_scripts(b'\xff' * 0x1000), [])


if __name__ == '__main__':
    unittest.main()
