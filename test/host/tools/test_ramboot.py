# SPDX-License-Identifier: MIT
"""RAM-boot tools (doc/ramboot.md): mkram's payload layout, the flash-free check's deny list, and
the PMIC allow-list (hal/src/pmic/pmic_allow.c, compiled for the host per board) against the stock
writes in doc/hw/pmic-stock-writes.md."""

import hashlib
import importlib.util
import shutil
import struct
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TMP = ROOT / 'build/host-tests/ramboot'


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


mkram = load('mkram', ROOT / 'tools/ramboot/mkram.py')
check = load('check_flash_free', ROOT / 'tools/ramboot/check_flash_free.py')
ramboot_test = load('ramboot_test', ROOT / 'test/emu/ramboot_test.py')


def elf(segments, entry=0xA8000100):
    """A minimal 32-bit ARM ELF with one PT_LOAD per (paddr, bytes)."""
    phoff = 0x34
    data_at = phoff + 0x20 * len(segments)
    header = bytearray(b'\x7fELF\x01\x01\x01' + bytes(9))
    header += struct.pack('<HHIIIIIHHHHHH', 2, 40, 1, entry, phoff, 0, 0, 0x34, 0x20,
                          len(segments), 0x28, 0, 0)
    phdrs, blobs = bytearray(), bytearray()
    for addr, blob in segments:
        phdrs += struct.pack('<IIIIIIII', 1, data_at + len(blobs), addr, addr, len(blob),
                             len(blob), 5, 4)
        blobs += blob
    return bytes(header + phdrs + blobs)


class Mkram(unittest.TestCase):
    def test_layout(self):
        code = bytes(0x100) + b'\x01\x02\x03\x04' * 4
        data = b'\xAA' * 8
        p = mkram.make_payload(elf([(0xA8000000, code), (0xA8000200, data)]), 's75',
                               debug=True, git_id=0x12345678)
        self.assertEqual(len(p), 0x208)
        self.assertEqual(struct.unpack_from('<I', p, 0)[0], 0xEA00003E)  # b 0x100
        # The bsp host's header (third_party/bsp/host/src/header.ts): offset 4, no CJKT at 0x3C.
        self.assertEqual(p[4:11], b'PMB8876')
        self.assertEqual(p[11], 0)
        self.assertEqual(struct.unpack_from('<I', p, 12)[0], 0xB0000000)
        self.assertEqual(p[16:36].rstrip(b'\0'), b'siemens-s75')
        self.assertNotEqual(p[0x3C:0x40], b'CJKT')
        self.assertEqual(p[0x40:0x44], b'FW89')
        self.assertEqual(struct.unpack_from('<I', p, 0x4C)[0], 0x12345678)
        self.assertEqual(struct.unpack_from('<H', p, 0x50)[0], mkram.FLAG_RAM | mkram.FLAG_DEBUG)
        self.assertEqual(p[0x54:0x5C].rstrip(b'\0'), b's75')
        self.assertEqual(struct.unpack_from('<I', p, 0x5C)[0], len(p))
        zeroed = bytearray(p)
        zeroed[0x64:0x84] = bytes(32)
        self.assertEqual(p[0x64:0x84], hashlib.sha256(zeroed).digest())
        self.assertEqual(p[0x100:0x110], code[0x100:])
        self.assertEqual(p[0x200:], data)

    def test_refuses(self):
        code = bytes(0x100) + b'\0' * 4
        with self.assertRaisesRegex(mkram.MkramError, 'outside SDRAM'):
            mkram.make_payload(elf([(0xA8000000, code), (0xA0080000, b'x')]), 'el71', git_id=0)
        with self.assertRaisesRegex(mkram.MkramError, 'not linked for RAM boot'):
            mkram.make_payload(elf([(0xA0080000, code)], entry=0xA0080100), 'el71', git_id=0)
        with self.assertRaisesRegex(mkram.MkramError, 'not free'):
            mkram.make_payload(elf([(0xA8000000, b'\1' + code[1:])]), 'el71', git_id=0)


class FlashFree(unittest.TestCase):
    def test_deny_list(self):
        for name in ('hal_cfi_program', 'hal_cfi_init', 'cfi_write_buffer', 'flashmap_erase',
                     'flashmap_read', 'hal_boot_ebu', 'flash_set_rcr', 'up_progmem_write'):
            self.assertTrue(check.DENIED_RE.fullmatch(name), name)
        for name in ('hal_boot_ebu_ram', 'hal_pmic_allowed', 'dsp_stream_at', 'fw89_data_mount',
                     'sd_write', 'rammtd_initialize'):
            self.assertFalse(check.DENIED_RE.fullmatch(name), name)


class PmicAllowList(unittest.TestCase):
    def run_allow(self, board, body):
        out = TMP / board
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
        subprocess.run([sys.executable, ROOT / 'tools/boardgen/boardgen.py', '--board', board,
                        '--out', out / 'gen'], check=True, capture_output=True)
        main = out / 'main.c'
        main.write_text('#include <stdbool.h>\n#include <stdint.h>\n#include <stdio.h>\n'
                        'bool hal_pmic_allowed(uint8_t reg, uint8_t value);\n'
                        'bool hal_pmic_id_allowed(uint8_t id);\n'
                        f'int main(void) {{\n{body}\treturn 0;\n}}\n')
        exe = out / 'allow'
        subprocess.run(['cc', '-std=c17', '-Wall', '-Wextra', '-Werror', f'-I{out / "gen"}',
                        f'-I{ROOT / "hal/regs"}', f'-I{ROOT / "third_party/bsp/lib/gen"}', main,
                        ROOT / 'hal/src/pmic/pmic_allow.c', '-o', exe], check=True)
        text = subprocess.run([exe], check=True, capture_output=True, text=True).stdout
        return [tuple(map(int, line.split())) for line in text.splitlines()]

    def allowed_pairs(self, board):
        return self.run_allow(board, '\tfor (int r = 0; r < 256; r++)\n'
                                     '\t\tfor (int v = 0; v < 256; v++)\n'
                                     '\t\t\tif (hal_pmic_allowed(r, v))\n'
                                     '\t\t\t\tprintf("%d %d\\n", r, v);\n')

    def test_id_guard(self):
        # doc/hw/pmic.md facts 16-19: the stock's types 2 (Dialog 0x85) and 3 (ST 0x05) only;
        # 0x25 is the owner's S75, 0x85 the emulator's.
        for board in ('el71', 's75'):
            with self.subTest(board=board):
                ids = {i for (i,) in self.run_allow(
                    board, '\tfor (int i = 0; i < 256; i++)\n'
                           '\t\tif (hal_pmic_id_allowed(i))\n\t\t\tprintf("%d\\n", i);\n')}
                self.assertEqual(ids, {i for i in range(256) if i & 0x87 in (0x85, 0x05)})
                self.assertTrue({0x25, 0x85} <= ids)
                self.assertFalse({0x00, 0x84, 0x04, 0x86, 0x06, 0xFF} & ids)

    def test_only_stock_writes(self):
        for board in ('el71', 's75'):
            with self.subTest(board=board):
                stock = ramboot_test.stock_writes(board)
                pairs = self.allowed_pairs(board)
                self.assertGreater(len(pairs), 50)
                bad = [f'0x{r:02X}=0x{v:02X}' for r, v in pairs if v not in stock.get(r, ())]
                self.assertEqual(bad, [])
                self.assertFalse([p for p in pairs if p[0] == ramboot_test.CHARGE_CONTROL])

    def test_board_differences(self):
        s75 = set(self.allowed_pairs('s75'))
        el71 = set(self.allowed_pairs('el71'))
        self.assertIn((0x50, 0xA3), s75)       # S75 loudspeaker step 2
        self.assertNotIn((0x50, 0xA3), el71)
        self.assertIn((0x0E, 0x14), el71)      # the S75 never writes POWER
        self.assertNotIn((0x0E, 0x14), s75)
        self.assertNotIn((0x12, 0x30), s75)    # the S75 backlight stays at or below 0x28 or 0x40
        self.assertIn((0x12, 0x30), el71)

    def test_s75_boost_stays_off(self):
        # VBOOST feeds the S75's flash LED too (doc/hw/board-s75.md facts 45-47): LIGHT_CONTROL's
        # LED2 bit is EXTBOOST_EN; the stock's "on" values 0x3E and LIGHT_ENABLE 0x05 are EL71 only.
        s75 = set(self.allowed_pairs('s75'))
        el71 = set(self.allowed_pairs('el71'))
        self.assertEqual({v for r, v in s75 if r == 0x14}, {0x3A})
        self.assertEqual({v for r, v in s75 if r == 0x0C}, {0x07})
        self.assertIn((0x14, 0x3E), el71)
        self.assertIn((0x0C, 0x05), el71)


if __name__ == '__main__':
    unittest.main()
