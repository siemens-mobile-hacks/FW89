# SPDX-License-Identifier: MIT
"""tools/imei_cipher.py and tools/eeprom.py on synthetic data (doc/hw/imei.md, "The IMEI in the
EEPROM"): the cipher found by the shape of the code that uses it, the decrypt and the IMEI check
against an encrypt written from the facts, the hash refusing a cipher that isn't the stock's,
and EEPROM blocks read from made-up SG and NSG partitions. No stock bytes."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import eeprom  # noqa: E402
import imei_cipher  # noqa: E402

HI = bytes([9, 2, 14, 7, 0, 11, 4, 13, 6, 1, 15, 8, 3, 10, 5, 12])
LO = bytes([5, 12, 1, 8, 15, 6, 13, 2, 9, 0, 7, 14, 3, 10, 4, 11])
KEYS = bytes([0x3A, 0xC5, 0x71, 0x0E, 0x9B, 0x64, 0xD2, 0x28])


def bl(at, target):
    return 0xEB000000 | (((target - at - 8) >> 2) & 0xFFFFFF)


def ldr_pc(at, rd, lit):
    off = lit - at - 8
    return (0xE59F0000 if off >= 0 else 0xE51F0000) | rd << 12 | abs(off)


def flash_with_cipher():
    """A flash with the decrypt's eight calls at 0x1000, the round function at 0x2000 (its
    literal pool at 0x2100) and the tables at 0x3000 / 0x3010."""
    d = bytearray(0x4000)
    for r in range(8):
        at = 0x1000 + 12 * r
        struct.pack_into('<III', d, at, 0xE3A01000 | KEYS[r],
                         0xE1A0000D if r & 1 else 0xE28D000C, bl(at + 8, 0x2000))
    struct.pack_into('<II', d, 0x2000, 0xE92D4070, 0xE1A05001)
    struct.pack_into('<I', d, 0x2018, ldr_pc(0x2018, 3, 0x2100))
    struct.pack_into('<I', d, 0x201C, ldr_pc(0x201C, 14, 0x2104))
    struct.pack_into('<II', d, 0x2100, 0xA0003010, 0xA0003000)
    d[0x3000:0x3010], d[0x3010:0x3020] = HI, LO
    return bytes(d)


def encrypt(plain, first):
    x = list(plain)
    for k in reversed(KEYS[first::2]):
        t = [(HI[b >> 4] << 4 & 0xF0) | LO[b & 15] for b in x[:5]]
        f = [((~t[i] if i & 1 else t[i]) ^ k) & 0xFF for i in range(5)]
        x = [x[5 + i] ^ f[i] for i in range(5)] + x[:5]
    return bytes(x)


def plain_of(imei, bid):
    p = [int(imei[2 * i]) | int(imei[2 * i + 1]) << 4 for i in range(7)] + [int(imei[14]) << 4]
    odd = even = 0
    for i, b in enumerate(p):
        if i & 1:
            odd ^= b
        else:
            even ^= b
    return bytes(p + [even if bid == 76 else odd, ~(odd ^ even) & 0xFF])


def sg_eelite(blocks):
    """An SG EELITE partition (128 KiB, header at the start, 16-byte entries from the end)."""
    p = bytearray(b'\xff' * 0x20000)
    p[0:16] = b'EELITE\0\0' + b'\xff\xff' + b'\0\0' + struct.pack('<I', 0xFFFFFFF0)
    data_at = 0x100
    for n, (bid, version, data) in enumerate(blocks, 1):
        stored = data + bytes([version])
        p[data_at:data_at + len(stored)] = stored
        struct.pack_into('<IIII', p, len(p) - 16 * n, eeprom.VALID, bid, len(stored), data_at)
        data_at += 0x40
    return bytes(p)


def nsg_eefull(blocks):
    """An NSG EEFULL partition (256 KiB, header at the end, 32-byte entries downward from 64 bytes
    below the end, each inline record in the 16-byte halves of the slots under its entry: the last
    16 bytes right under it, the first ones right-aligned in the lowest slot)."""
    p = bytearray(b'\xff' * 0x40000)
    p[-32:-16] = b'EEFULL\0\0' + b'\xff\xff' + b'\0\0' + struct.pack('<I', 0xFFFFFFF0)
    at = len(p) - 64
    for bid, version, data in blocks:
        stored = bytes([version]) + data
        p[at:at + 16] = struct.pack('<IIII', eeprom.VALID, bid - 5000, len(stored), 0)
        for j, b in enumerate(stored):
            r = len(stored) - 1 - j
            p[at - 32 * (r // 16 + 1) + 15 - r % 16] = b
        at -= 32 * (1 + (len(stored) + 15) // 16)
    return bytes(p)


class ImeiCipher(unittest.TestCase):
    def test_find(self):
        self.assertEqual(imei_cipher.find(flash_with_cipher()), (HI, LO, KEYS))
        broken = bytearray(flash_with_cipher())
        struct.pack_into('<I', broken, 0x1000 + 12 * 5 + 4, 0xE28D000C)  # not `mov r0,sp`
        self.assertIsNone(imei_cipher.find(bytes(broken)))

    def test_decrypt(self):
        for bid, first in imei_cipher.BLOCKS:
            for imei in ('490154203237518', '001010123456780', '353456789012348'):
                block = encrypt(plain_of(imei, bid), first)
                self.assertEqual(imei_cipher.imei_of(
                    imei_cipher.decrypt(block, first, HI, LO, KEYS), bid), imei)
                self.assertIsNone(imei_cipher.imei_of(
                    imei_cipher.decrypt(block, 1 - first, HI, LO, KEYS), 5009 if bid == 76 else 76))
        bad = bytearray(plain_of('490154203237518', 76))
        bad[7] = 0x70
        self.assertIsNone(imei_cipher.imei_of(bytes(bad), 76))

    def test_hash_refuses_another_cipher(self):
        with self.assertRaisesRegex(ValueError, 'not the accepted one'):
            imei_cipher.check('el71', flash_with_cipher(), Path(tempfile.gettempdir()))

    def test_eeprom_sg(self):
        lite = sg_eelite([(75, 0, b'\x01\x02'), (76, 0, b'0123456789')])
        self.assertEqual(eeprom.read(lite, 76), (b'0123456789', 0))
        self.assertEqual(eeprom.read(lite, 75), (b'\x01\x02', 0))
        self.assertIsNone(eeprom.read(lite, 77))

    def test_eeprom_nsg_inline(self):
        data = bytes(range(0x40, 0x54))
        full = nsg_eefull([(5009, 0, b'ABCDEFGHIJ'), (5436, 1, data)])
        self.assertEqual(eeprom.read(full, 5009), (b'ABCDEFGHIJ', 0))
        self.assertEqual(eeprom.read(full, 5436), (data, 1))


if __name__ == '__main__':
    unittest.main()
