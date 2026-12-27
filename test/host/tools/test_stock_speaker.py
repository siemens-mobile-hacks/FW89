# SPDX-License-Identifier: MIT
"""tools/re/stock_speaker.py: the loudspeaker route, gain and key click of a synthetic PMIC trace, and
--check against tools/boardgen/r65_stock.py."""
import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_speaker', ROOT / 'tools/re/stock_speaker.py')
stock_speaker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_speaker)

CLEAR = '50=B9 53=B9 42=00 56=00 4F=00 55=00'


def trace(*groups):
    return ''.join(f'[   {t:.9f}] [PMIC] WRITE[1] {pair[:2]}: {pair[3:]} (REG) (PC: A0000000)\n'
                   for t, pairs in groups for pair in pairs.split())


def classify(*groups):
    return stock_speaker.classify(stock_speaker.audio(trace(*groups)))


class StockSpeakerTest(unittest.TestCase):
    def test_every_board(self):
        for board, (route, gain) in stock_speaker.r65_stock.R65_SPEAKER.items():
            got = classify((3, CLEAR), (3.01, stock_speaker.ROUTES[route]), (3.2, f'50={gain:02X}'),
                           (9, f'44=62 46=67 42=08 44=62 47=10'))
            self.assertEqual((got['route'], got['gain']), (stock_speaker.ROUTES[route], gain), board)
            self.assertEqual(got['click'], stock_speaker.CLICK)
            self.assertEqual(stock_speaker.check(board, got), [])

    def test_differences(self):
        mixed = classify((3, CLEAR), (3.01, stock_speaker.ROUTES['mixed'] + ' 50=8B'))
        self.assertTrue(any('route' in p for p in stock_speaker.check('c65', mixed)))
        loud = classify((3, CLEAR), (3.01, stock_speaker.ROUTES['mono'] + ' 50=99'))
        self.assertTrue(any('gain' in p for p in stock_speaker.check('c65', loud)))
        self.assertEqual(stock_speaker.check('s65', loud), [])  # FW89 keeps the S66's gain there
        click = classify((9, '44=63 46=67 42=08'))
        self.assertTrue(any('click' in p for p in stock_speaker.check('c65', click)))

    def test_silence(self):
        muted = classify((3, CLEAR), (3.01, stock_speaker.ROUTES['sirius'] + ' 50=B9'))
        self.assertIsNone(muted['gain'])
        self.assertEqual(stock_speaker.check('m75', muted), [])
        # A tone at 8 kHz (59 = 00) has a gain of its own.
        tone = classify((3, CLEAR), (3.01, stock_speaker.ROUTES['mono'].replace('59=30', '59=00') + ' 50=97'))
        self.assertIsNone(tone['gain'])
        self.assertEqual(stock_speaker.check('c6v', tone), [])
        self.assertTrue(stock_speaker.check('c65', classify((1, '42=00 50=39'))))


if __name__ == '__main__':
    unittest.main()
