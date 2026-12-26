# SPDX-License-Identifier: MIT
"""The simulated radio's clock follows the phone's, also when the host holds the emulator up."""
import sys
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / 'test/emu'), str(ROOT / 'tools/emu')]
import bt_air  # noqa: E402


class PhoneClock(unittest.TestCase):
    def test_a_phone_that_stands_still(self):
        """The emulator and its monitor hang for a second: the clock mustn't have run on."""
        start, hang = time.monotonic(), threading.Event()
        stood = [0.0]

        def phone_us(name):
            if hang.is_set() and not stood[0]:
                time.sleep(1)
                stood[0] = 1.0
            return int((time.monotonic() - start - stood[0]) * 1e6)

        with mock.patch.object(bt_air, 'PHONE_US', phone_us):
            clock = bt_air.Clock('none')
            time.sleep(.3)
            hang.set()
            while not stood[0]:
                before = clock.now()
                time.sleep(.01)
            phone, clock.on = clock.at[1], False
        self.assertLess(before - phone, .3)


if __name__ == '__main__':
    unittest.main()
