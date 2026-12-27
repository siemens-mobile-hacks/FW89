# SPDX-License-Identifier: MIT
"""tools/re/stock_microphone.py on made-up routes, and FW89's recorder filters
(tools/boardgen/r65_stock.py)."""
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools/re'))
import stock_microphone  # noqa: E402

r65 = stock_microphone.r65_stock
FLAT = [0, 0, 0, 0, 0x4000] * 2


def route(mic, words):
    """The events of a script that records as FW89's board data MIC says."""
    chain = [[2, 0x13, mic['levels'][0]], [2, 0x15, mic['levels'][1]], [11, 8, *words],
             [5, 0x11, 0x80, 0x7F80, *mic['gate'][1:]], [2, 0x16, mic['levels'][2]], [1, 0], [1, 3]]
    chain = [r for r in chain if r[0] != 2 or r[2]]
    if mic['gate'][0]:
        gate = chain.pop(next(i for i, r in enumerate(chain) if r[1] == 0x11))
        chain.append([5, mic['gate'][0], *gate[2:]])
    for number, record in enumerate(chain):
        if record[1] < 0x100:
            record[1] |= number << 8
    front = [4, mic['front'][0], 4, mic['front'][1]] + [0] * 10
    clock = [0xC, 1, 7, 0x47, 0x1010, 0x659, 0x1010, 0x659, 0x15, mic['clock'], 0x808]
    return [('dsp', 43, 1, [1, 1]), ('dsp', 44, 1, front), *(('dsp', 43, 1, r) for r in chain),
            ('pmic', 0x4A, mic['gain']), ('dsp', 37, 1, clock)], []


class StockMicrophoneTest(unittest.TestCase):
    def problems(self, board, mic, words):
        with mock.patch.object(stock_microphone, 'requests', lambda script: route(mic, words)):
            return stock_microphone.check(board, *stock_microphone.microphone(None))

    def test_check(self):
        for board, mic in r65.R65_MICROPHONE.items():
            words = r65.microphone_filter(board)
            if words:
                self.assertEqual(self.problems(board, mic, words), [])
            # Without a filter of its own a phone must have the S66's.
            found = self.problems(board, {**mic, 'gain': 7, 'clock': 1}, FLAT)
            for what in ('gain', 'clock', 'filter'):
                self.assertTrue(any(what in p for p in found), (board, what))

    def test_filters_are_stable(self):
        for board in r65.R65_MICROPHONE_FILTER:
            words = r65.microphone_filter(board)
            for section in (words[:5], words[5:]):
                a1, a2 = (w - 0x10000 if w & 0x8000 else w for w in (section[1], section[3]))
                self.assertTrue(abs(a2) < 32768 and abs(2 * a1) < 32768 + a2)


if __name__ == '__main__':
    unittest.main()
