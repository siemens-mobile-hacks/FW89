# SPDX-License-Identifier: MIT
"""Offline checks for the Linux USB summary builder."""
import hashlib
import unittest
import zlib

from usbmon import Capture, HEADER


class TestCapture(unittest.TestCase):
    def setUp(self):
        self.capture = Capture(1, 4)

    def event(self, kind, size=64, dev=4, endpoint=2, transfer=3, status=0, data=None):
        if data is None:
            data = b'\xff' * size if kind == 'S' else b''
        h = HEADER.pack(1, ord(kind), transfer, endpoint, dev, 1, 0, 0, 100, 1, status, size, len(data))
        self.capture.event(h, data)

    def test_content_and_filter(self):
        self.event('S', dev=5)
        self.event('S', endpoint=0x81)
        self.event('S', transfer=2)
        for n in (64, 64, 63):
            self.event('S', size=n)
            self.event('C', size=n)
        r = self.capture.report(0)
        self.assertTrue(r['valid'])
        self.assertEqual(r['sizes'], {64: 2, 63: 1})
        self.assertEqual(r['completed'], 191)
        self.assertEqual(r['submitted'], 191)
        self.assertEqual(r['sha256'], hashlib.sha256(b'\xff' * 191).hexdigest())
        self.assertEqual(r['crc32'], zlib.crc32(b'\xff' * 191))
        self.assertFalse(self.capture.report(1)['valid'])

    def test_incomplete(self):
        self.assertFalse(self.capture.report(0)['valid'])
        self.event('S')
        self.assertFalse(self.capture.report(0)['valid'])
        self.event('C', size=63)
        self.assertFalse(self.capture.report(0)['valid'])

    def test_truncated(self):
        self.event('S', data=b'123')
        self.event('C')
        self.assertFalse(self.capture.report(0)['valid'])
        self.assertIsNone(self.capture.report(0)['sha256'])

    def test_failed(self):
        self.event('S')
        self.event('E', status=-1)
        self.assertFalse(self.capture.report(0)['valid'])


if __name__ == '__main__':
    unittest.main()
