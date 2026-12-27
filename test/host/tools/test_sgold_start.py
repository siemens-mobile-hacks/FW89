# SPDX-License-Identifier: MIT
"""The SGOLD phones' Start piece (os/start, tools/sgold/contract.py): its hash guard, the header
older updaters read in it, and its own code under qemu-arm: which bodies it jumps into, and that its
service hook finds the boot key where the EEPROM library does."""
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
from sgold import contract, start  # noqa: E402

JUMPED, KEY_AT = 42, 0x10100
BASE = contract.BASE
EELITE = 0xFE0000, 0x20000
QEMU = shutil.which('qemu-arm')


def words(*values):
    return struct.pack(f'<{len(values)}I', *values)


# exit(JUMPED)
STUB = words(0xE3A0002A, 0xE3A07001, 0xEF000000)
# r0 = the hook's result, stored at KEY_AT; write(1, KEY_AT, 4); exit(0)
CALL_HOOK = words(0xE59F3024, 0xE12FFF33, 0xE59F1020, 0xE5810000, 0xE3A00001, 0xE3A02004,
                  0xE3A07004, 0xEF000000, 0xE3A00000, 0xE3A07001, 0xEF000000)


def elf(entry, segments):
    """An executable of (address, bytes) SEGMENTS, all readable, writable and executable."""
    at = 0x1000
    head, data = b'', b''
    for address, content in segments:
        head += words(1, at + len(data), address, address, len(content), len(content), 7, 0x1000)
        data += content + bytes(-len(content) % 0x1000)
    ident = b'\x7fELF\x01\x01\x01'.ljust(16, b'\0')
    out = ident + struct.pack('<HHIIIIIHHHHHH', 2, 40, 1, entry, 52, 0, 0x5000000, 52, 32,
                              len(segments), 0, 0, 0) + head
    return out.ljust(at, b'\0') + data


def run(entry, segments):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / 'start.elf'
        path.write_bytes(elf(entry, segments))
        path.chmod(0o700)
        return subprocess.run([QEMU, '-cpu', 'arm926', path], cwd=tmp, capture_output=True)


def linked(size, entry=0x200, seed=1):
    """What fw89img makes for 0x840000, as far as the Start and contract.py look at it."""
    image = bytearray(random.Random(seed).randbytes(size))
    image[:0x100] = b'\xff' * 0x100
    struct.pack_into('<II', image, 0, 0xE51FF004, BASE + contract.BODY + entry)
    image[0x3C:0x44] = b'CJKTFW89'
    image[0x54:0x5C] = b's66full\0'
    image[entry:entry + len(STUB)] = STUB
    return bytes(image)


def record(data, version=0):
    return data + bytes([version])


def eelite(records, state=0xFFFFFFF0, unfinished=None):
    """An EELITE partition with RECORDS (id, state, bytes) in the order they were written."""
    region = bytearray(b'\xff' * 0x20000)
    region[:16] = b'EELITE\0\0' + struct.pack('<HHI', 3, 0, state)
    entry, end = 0x20000, 16
    for ident, st, data in records:
        entry -= 16
        region[entry:entry + 16] = words(st, ident | 0x5A000000, len(data), end)
        region[end:end + len(data)] = data
        end += (len(data) + 3) & ~3
    if unfinished is not None:
        region[entry - 16:entry] = words(unfinished, 1, 4, end)
    return bytes(region)


class Guard(unittest.TestCase):
    def test_the_tree_makes_the_one_start(self):
        piece = start.make()
        self.assertEqual(len(piece), contract.SECTOR)
        self.assertEqual(contract.start_number(piece), contract.START_NUMBER)

    def test_a_changed_byte_is_refused(self):
        piece = bytearray(start.assemble())
        piece[0x200] ^= 1
        with mock.patch.object(start, 'assemble', lambda: bytes(piece)), \
                self.assertRaisesRegex(ValueError, 'Every phone would need the new one'):
            start.make()

    def test_older_updaters_take_its_header(self):
        """An FW89 from before the Start checks its first file so (lib/upd89 then, os/updater)."""
        piece = start.make()
        gap = contract.BODY - contract.START
        self.assertEqual(piece[0x3C:0x44], b'CJKTFW89')
        self.assertEqual(piece[0x54:0x5C], b's66full\0')
        size, = struct.unpack_from('<I', piece, 0x5C)
        self.assertTrue(gap < size <= gap + 0x1000)

    def test_no_part_of_it_names_a_build(self):
        piece = start.make()
        self.assertEqual(piece[0x48:0x52], bytes(10))
        self.assertEqual(set(piece[0x800:]), {0xFF})


class Body(unittest.TestCase):
    def test_a_sealed_body_passes(self):
        for size in (0x3000, 0x20000 - 16, 0x20000, 0x20000 + 4, 0x51234):
            contract.check_body(contract.seal(linked(size)))

    def test_every_damage_is_found(self):
        body = contract.seal(linked(0x51234))
        for at in (4, 0x48, 0x5C, 0x70, 0xE4, 0xFC, 0x300, 0x30001, len(body) - 1):
            bad = bytearray(body)
            bad[at] ^= 1
            with self.subTest(at=at), self.assertRaises(ValueError):
                contract.check_body(bytes(bad))

    def test_a_body_for_a_later_start_is_refused(self):
        with self.assertRaisesRegex(ValueError, f'needs Start {contract.START_NUMBER + 1}'):
            contract.check_body(contract.seal(linked(0x3000), contract.START_NUMBER + 1))


@unittest.skipUnless(QEMU, 'no qemu-arm')
class Jump(unittest.TestCase):
    """Refusing starts with the GPIO block, which isn't there under qemu-arm: signal 11."""

    def start(self, flash):
        r = run(BASE + contract.START, [(BASE + contract.START, start.make()),
                                        (BASE + contract.BODY, flash.ljust(0xA0000, b'\xff'))])
        self.assertIn(r.returncode, (JUMPED, -11), r.stderr)
        return r.returncode == JUMPED

    def test_it_jumps_to_the_entry_in_the_header(self):
        for size, entry in ((0x3000, 0x100), (0x20000 - 16, 0x1000), (0x20000, 0x1FF00),
                            (0x51234, 0x30000), (0x7FFF0, 0x7FF00)):
            with self.subTest(size=size, entry=entry):
                self.assertTrue(self.start(contract.seal(linked(size, entry))))

    def test_it_jumps_into_a_body_that_wants_a_later_start(self):
        """Which then says so on the screen."""
        self.assertTrue(self.start(contract.seal(linked(0x3000), contract.START_NUMBER + 1)))

    def test_no_body(self):
        for name, flash in (('erased', b'\xff'), ('zeros', bytes(0xA0000)),
                            ('stock code', random.Random(5).randbytes(0xA0000)),
                            ('an image from before the Start', linked(0x51234))):
            with self.subTest(name):
                self.assertFalse(self.start(flash))

    def test_a_header_it_must_not_follow(self):
        def with_word(at, value):
            linked_ = bytearray(linked(0x51234))
            if at == contract.ENTRY:
                struct.pack_into('<I', linked_, at, value)
            body = bytearray(contract.seal(linked_))
            struct.pack_into('<I', body, at, value)
            struct.pack_into('<I', body, contract.CHECK, contract.check_sum(body))
            return bytes(body)
        entry = BASE + contract.BODY
        for name, at, value in (
                ('entry in the header', 4, entry + 0xFC), ('entry after the end', 4, entry + 0x52000),
                ('entry in RAM', 4, 0xA8000000), ('Thumb entry', 4, entry + 0x201),
                ('entry below', 4, entry - 4), ('erased entry', 4, 0xFFFFFFFF),
                ('size too large', 0x5C, 0x7A0004), ('odd size', 0x5C, 0x51235),
                ('no size', 0x5C, 0), ('erased size', 0x5C, 0xFFFFFFFF),
                ('format 2', 0xE4, 0x00010002)):
            with self.subTest(name):
                self.assertFalse(self.start(with_word(at, value)))

    def test_a_write_cut_anywhere(self):
        """From the lowest address up, as flashers and the updater write: the sector being written is
        erased from the cut on, those after it are the old body's, the stock's or erased."""
        new = contract.seal(linked(0x51234, 0x400, seed=2)).ljust(0x60000, b'\xff')
        olds = {'an older FW89': contract.seal(linked(0x51234, 0x200, seed=3)),
                'a longer one': contract.seal(linked(0x7F000, 0x200, seed=4)),
                'the stock': random.Random(6).randbytes(0x80000), 'nothing': b''}
        for name, old in olds.items():
            old = old.ljust(0x80000, b'\xff')
            for cut in (0, 0x40, 0xF0, 0x100, 0x410, 0x1FFE0, 0x20000, 0x20400, 0x40000, 0x51200,
                        0x51230, 0x5123C):
                end = -(-(cut + 1) // contract.SECTOR) * contract.SECTOR
                flash = new[:cut] + b'\xff' * (end - cut) + old[end:]
                with self.subTest(old=name, cut=hex(cut)):
                    self.assertFalse(self.start(flash))

    def test_the_same_body_again_cut(self):
        body = contract.seal(linked(0x51234)).ljust(0x60000, b'\xff')
        for cut in (0x400, 0x25000, 0x51000):
            end = -(-cut // contract.SECTOR) * contract.SECTOR
            with self.subTest(cut=hex(cut)):
                self.assertFalse(self.start(body[:cut] + b'\xff' * (end - cut) + body[end:]))


@unittest.skipUnless(QEMU, 'no qemu-arm')
class Hook(unittest.TestCase):
    KEY = bytes(range(0x30, 0x40))
    VALID, OBSOLETE, WRITING, ALLOCATED = 0xFFFFFFC0, 0xFFFFFF00, 0xFFFFFFF0, 0xFFFFFFFC

    def find(self, *regions):
        """The key's offset in the flash as the hook returns it, or None."""
        piece = start.make()
        self.assertEqual(struct.unpack_from('<I', piece, 0x100)[0], 0x534C0200)
        hook = struct.unpack_from('<I', piece, 0x104)[0]
        # The literals of CALL_HOOK, behind it as its loads want them.
        code = CALL_HOOK + words(hook, KEY_AT)
        r = run(0x10000, [(0x10000, code.ljust(0x1000, b'\0')), (BASE + contract.START, piece)] +
                [(BASE + at, region or b'\xff' * 0x20000) for at, region in zip(EELITE, regions)])
        self.assertEqual(r.returncode, 0, r.stderr)
        found, = struct.unpack('<I', r.stdout)
        return found - BASE if found else None

    def expect(self, region, index, at=16):
        for regions, base in (((region, None), EELITE[0]), ((None, region), EELITE[1])):
            self.assertEqual(self.find(*regions), None if index is None else base + at)

    def test_a_key(self):
        other = record(b'x' * 5)
        key = record(self.KEY)
        self.expect(eelite([(52, self.VALID, key)]), 0)
        self.expect(eelite([(320, self.VALID, key)]), 0)
        self.expect(eelite([(7, self.VALID, other), (52, self.VALID, key)]), 1, 16 + 8)
        self.expect(eelite([(52, self.VALID, key)], state=0xFFFFFFC0), 0)
        self.expect(eelite([(52, 0xFFFFFFE0, key)]), 0)  # a cut state counts as the next one

    def test_which_copy(self):
        key, old = record(self.KEY), record(b'o' * 16)
        self.expect(eelite([(52, self.OBSOLETE, old), (52, self.VALID, key)]), 1, 16 + 20)
        self.expect(eelite([(52, self.VALID, key), (52, self.VALID, old)]), 0)
        self.expect(eelite([(320, self.VALID, old), (52, self.VALID, key)]), 1, 16 + 20)
        self.expect(eelite([(52, self.VALID, record(b'\xff' * 16)), (320, self.VALID, key)]), 1, 16 + 20)
        self.assertEqual(self.find(eelite([(320, self.VALID, key)]), eelite([(52, self.VALID, key)])),
                         EELITE[0] + 16)

    def test_no_key(self):
        key = record(self.KEY)
        good = eelite([(52, self.VALID, key)])
        for name, region in (
                ('erased', b'\xff' * 0x20000), ('zeros', bytes(0x20000)),
                ('another partition', b'EEFULL' + good[6:]),
                ('a header state of nothing', eelite([(52, self.VALID, key)], state=0xFFFFFF00)),
                ('no record', eelite([])), ('another block', eelite([(53, self.VALID, key)])),
                ('obsolete', eelite([(52, self.OBSOLETE, key)])),
                ('being written', eelite([(52, self.WRITING, key)])),
                ('allocated', eelite([(52, self.ALLOCATED, key)])),
                ('behind an unfinished one', eelite([(1, self.WRITING, key), (52, self.VALID, key)])),
                ('behind a damaged one', eelite([(1, 0x12345678, key), (52, self.VALID, key)])),
                ('too short', eelite([(52, self.VALID, record(self.KEY[:15]))])),
                ('empty', eelite([(52, self.VALID, b'')])),
                ('all erased', eelite([(52, self.VALID, record(b'\xff' * 16))])),
                ('a trailer in it', eelite([(52, self.VALID, record(self.KEY, 0x80))])),
                ('offset outside', good[:0x1FFFC] + words(0x1FFF0) + b''),
                ('size outside', good[:0x1FFF8] + words(0x20001, 16))):
            with self.subTest(name):
                self.assertEqual(len(region), 0x20000)
                self.expect(region, None)


if __name__ == '__main__':
    unittest.main()
