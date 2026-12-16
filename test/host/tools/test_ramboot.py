# SPDX-License-Identifier: MIT
"""RAM-boot tools (doc/ramboot.md): mkram's payload layout and page CRC table (checked with
hal/src/boot/imgcheck_core.c compiled for the host), the flash-free check's deny list, and
the PMIC allow-list (hal/src/pmic/pmic_allow.c, compiled for the host per board) against the stock
writes in doc/hw/pmic-stock-writes.md."""

import hashlib
import importlib.util
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TMP = ROOT / 'build/host-tests/ramboot'


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


mkram = load('mkram', ROOT / 'tools/ramboot/mkram.py')
imgcrc = load('imgcrc', ROOT / 'tools/ramboot/imgcrc.py')
check = load('check_flash_writes', ROOT / 'tools/ramboot/check_flash_writes.py')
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
    def test_s66(self):
        p = mkram.make_payload(elf([(0xA8000100, b'code')]), 's66', git_id=1)
        self.assertEqual(p[4:11], b'PMB8875')
        self.assertEqual(p[16:36].rstrip(b'\0'), b'siemens-s66')
        self.assertEqual(struct.unpack_from('<I', p, 12)[0], 0xB0000000)
        with self.assertRaisesRegex(mkram.MkramError, 'outside SDRAM'):
            mkram.make_payload(elf([(0xA8000100, b'code'), (0xA8800000, b'code')]), 's66', git_id=1)
        with self.assertRaisesRegex(mkram.MkramError, 'including CRC'):
            mkram.make_payload(elf([(0xA8000100, b'code'), (0xA87FFFFC, b'code')]), 's66', git_id=1)

    def test_invalid_loads(self):
        code = (0xA8000100, b'abcdEFGH')
        good = elf([code])
        for case in (good[:5], good[:60], good[:-1], elf([]), elf([(0xA8000200, b'gap')]),
                     elf([code, (0xA8000104, b'overlap')]),
                     elf([code, (0xA8FFFFFC, b'full')])):
            with self.subTest(case=case), self.assertRaises(mkram.MkramError):
                mkram.make_payload(case, 's75', git_id=0)

    def test_never_overwrite_input(self):
        TMP.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=TMP) as work:
            src = Path(work) / 'input.elf'
            base = Path(work) / 'stock.bin'
            link = Path(work) / 'out.bin'
            data = elf([(0xA8000100, b'code')])
            src.write_bytes(data)
            base.write_bytes(b'fake')
            link.hardlink_to(base)
            for path in (src, base, link):
                proc = subprocess.run([sys.executable, mkram.__file__, '--elf', src,
                                       '--board', 's75', '--base', base, '--out', path],
                                      capture_output=True, text=True)
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn('refusing to overwrite input', proc.stderr)
                self.assertEqual(src.read_bytes(), data)
                self.assertEqual(base.read_bytes(), b'fake')


    def test_layout(self):
        code = bytes(0x100) + b'\x01\x02\x03\x04' * 4
        data = b'\xAA' * 8
        p = mkram.make_payload(elf([(0xA8000000, code), (0xA8000200, data)]), 's75',
                               debug=True, git_id=0x12345678)
        self.assertEqual(len(p), 0x208 + imgcrc.COPIES * imgcrc.table_size(0x208))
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
        self.assertEqual(p[0x200:0x208], data)
        # The page CRC descriptor in the flash map's place, the table after the loaded bytes.
        self.assertEqual(struct.unpack_from('<IIIBBH', p, 0x84), (0x43524349, 0x208, 1, 12, 8, 2))
        self.assertEqual(p[0x94:0x100], b'\xff' * 0x6C)
        self.assertEqual(struct.unpack_from('<I', p, 0x208)[0], zlib.crc32(zeroed[:0x208]))
        self.assertEqual(imgcrc.bad_pages(p), [])

    def test_refuses(self):
        code = bytes(0x100) + b'\0' * 4
        with self.assertRaisesRegex(mkram.MkramError, 'outside SDRAM'):
            mkram.make_payload(elf([(0xA8000000, code), (0xA0080000, b'x')]), 'el71', git_id=0)
        with self.assertRaisesRegex(mkram.MkramError, 'not linked for RAM boot'):
            mkram.make_payload(elf([(0xA0080000, code)], entry=0xA0080100), 'el71', git_id=0)
        with self.assertRaisesRegex(mkram.MkramError, 'not free'):
            mkram.make_payload(elf([(0xA8000000, b'\1' + code[1:])]), 'el71', git_id=0)


STOCK_ENTRY_DRIVER = r'''
#include <stdio.h>
#include <stdlib.h>
#include "stream.h"
int main(int argc, char **argv) {
	static uint8_t buf[0x10000];
	if (argc != 3)
		return 2;
	FILE *f = fopen(argv[1], "rb");
	size_t n = fread(buf, 1, sizeof(buf), f);
	struct dsp_stock_entry e;
	int ret = dsp_stock_entry(buf, n, (uint16_t)atoi(argv[2]), &e);
	if (ret)
		printf("%d\n", ret);
	else
		printf("0 %zu %zu %u %lx\n", (size_t)(e.data - buf), e.size, e.extra, (unsigned long)e.from);
	return 0;
}
'''


class AudioScript(unittest.TestCase):
    """mkram --base: the board's accepted script from the base into the payload's placeholder
    (platform/dsp/routing.c), as a stock region that platform/dsp/stream.c reads. Synthetic
    data: nothing stock is committed."""

    @staticmethod
    def script(words, fill=0x1234):
        s = bytearray(struct.pack('<H', 0x25) + struct.pack('<H', fill) * (words - 1))
        s[mkram.SCRIPT_FORMAT_AT:mkram.SCRIPT_FORMAT_AT + 8] = mkram.SCRIPT_FORMAT
        return bytes(s)

    def setUp(self):
        self.s = self.script(0x40)
        self.accepted = [(hashlib.sha256(self.s).hexdigest(), 0x40)]
        self.base = bytearray(b'\xff' * 0x4000)
        self.base[0x1002:0x1002 + len(self.s)] = self.s

    def test_find(self):
        self.assertEqual(mkram.find_audio_script(self.base, 0xA0001002, self.accepted),
                         (0x1002, 0x80))
        # Another version keeps it elsewhere: found by the format words.
        self.assertEqual(mkram.find_audio_script(self.base, 0xA0002000, self.accepted),
                         (0x1002, 0x80))
        # A patch changed a byte inside it: no accepted script anywhere.
        patched = bytearray(self.base)
        patched[0x1002 + 0x70] ^= 1
        self.assertIsNone(mkram.find_audio_script(patched, 0xA0001002, self.accepted))
        other = [(hashlib.sha256(self.script(0x40, 0x4321)).hexdigest(), 0x40)]
        self.assertIsNone(mkram.find_audio_script(self.base, 0xA0001002, other))

    def test_region_read_by_stream_c(self):
        TMP.mkdir(parents=True, exist_ok=True)
        src, exe, region = TMP / 'stock_entry.c', TMP / 'stock_entry', TMP / 'stock_region.bin'
        src.write_text(STOCK_ENTRY_DRIVER)
        subprocess.run(['cc', '-std=c17', '-O1', '-Wall', '-Wextra', '-Werror',
                        f'-I{ROOT / "platform/dsp"}', src, ROOT / 'platform/dsp/stream.c',
                        ROOT / 'platform/dsp/sha256.c', '-o', exe], check=True)
        r = mkram.script_region(self.s, 0xA0001002)
        region.write_bytes(r)
        out = subprocess.run([exe, region, '4'], check=True, capture_output=True,
                             text=True).stdout.split()
        self.assertEqual(out, ['0', '256', '128', str(0x25), 'a0001002'])
        self.assertEqual(r[256:], self.s)
        self.assertEqual(subprocess.run([exe, region, '1'], check=True, capture_output=True,
                                        text=True).stdout.strip(), '-2')

    def test_payload(self):
        size = 0x200
        holder = mkram.STOCK_MARKER + struct.pack('<I', size) + bytes(size - 16)
        code = bytes(0x100) + b'\x01\x02\x03\x04'
        e = elf([(0xA8000000, code), (0xA8000200, holder)])
        plain = mkram.make_payload(e, 'el71', git_id=0)
        self.assertEqual(plain[0x200:0x200 + size], holder)
        r = mkram.script_region(self.s, 0xA0001002)
        p = mkram.make_payload(e, 'el71', git_id=0, stock=r)
        self.assertEqual(p[0x200:0x200 + len(r)], r)
        self.assertEqual(imgcrc.bad_pages(p), [])
        zeroed = bytearray(p)
        zeroed[0x64:0x84] = bytes(32)
        self.assertEqual(p[0x64:0x84], hashlib.sha256(zeroed).digest())
        with self.assertRaisesRegex(mkram.MkramError, 'does not fit'):
            mkram.make_payload(e, 'el71', git_id=0, stock=mkram.script_region(
                self.script(0x100), 0xA0001002))
        with self.assertRaisesRegex(mkram.MkramError, 'no single'):
            mkram.make_payload(elf([(0xA8000000, code)]), 'el71', git_id=0, stock=r)

    def test_board_files(self):
        """Every board's listed script fits routing.c's placeholder."""
        holder = int(re.search(r'#define PAYLOAD_STOCK_SIZE (0x[0-9A-Fa-f]+)u',
                               (ROOT / 'platform/dsp/routing.c').read_text()).group(1), 16)
        for board in ('el71', 's75', 's68'):
            _, accepted = mkram.board_audio(board)
            for _, words in accepted:
                self.assertLessEqual(len(mkram.script_region(bytes(words * 2), 0)), holder, board)

    def test_base_refused(self):
        with self.assertRaisesRegex(mkram.MkramError, 'no audio script'):
            mkram.base_stock(bytes(0x1000), 'el71')


class PageCrcs(unittest.TestCase):
    """mkram's table against FW89's own check (hal/src/boot/imgcheck_core.c, compiled for the host
    with test/host/hal/test_imgcheck.c), and imgcrc.py explain on its report."""

    @classmethod
    def setUpClass(cls):
        TMP.mkdir(parents=True, exist_ok=True)
        cls.exe = TMP / 'test_imgcheck'
        subprocess.run(['cc', '-std=c17', '-O1', '-Wall', '-Wextra', '-Werror',
                        f'-I{ROOT / "hal/src/boot"}', ROOT / 'test/host/hal/test_imgcheck.c',
                        ROOT / 'hal/src/boot/imgcheck_core.c', '-o', cls.exe], check=True)
        noise = b''.join(hashlib.sha256(i.to_bytes(4, 'little')).digest() for i in range(0x300))
        code = bytes(0x100) + noise[:0x6000 - 0x100 - 0x40]
        cls.payload = mkram.make_payload(elf([(0xA8000000, code)]), 'el71', git_id=0x1234)

    def phone(self, payload):
        path = TMP / 'imgcheck.bin'
        path.write_bytes(payload)
        r = subprocess.run([self.exe, path], capture_output=True, text=True)
        return r.returncode, r.stdout

    def test_good(self):
        self.assertEqual(imgcrc.read_table(self.payload)[0], 0x5FC0)
        self.assertEqual(self.phone(self.payload), (0, 'imgcheck: a ok, 6 pages (24512 bytes) in 1000 us at 26 MHz\n'))

    def test_damage(self):
        p = bytearray(self.payload)
        p[0x2000:0x3000] = bytes(0x1000)
        p[0x4000:0x5000] = self.payload[0x1000:0x2000]
        p[0x5104] ^= 0x80
        self.assertEqual(imgcrc.bad_pages(self.payload, p), [2, 4, 5])
        rc, out = self.phone(bytes(p))
        self.assertEqual(rc, 1, out)
        self.assertIn('FAIL: 3 of 6 pages', out)
        self.assertIn('bad pages: +00002000-00002fff +00004000-00005fff\n', out)
        self.assertIn(': blocks ffff zeros', out)
        self.assertIn(': blocks ffff a copy of page +00001000', out)
        self.assertIn(': blocks 0002 data ', out)
        lines = imgcrc.explain(self.payload, out)
        self.assertIn('check a: page 0x00002000 (SDRAM 0xa8002000) crc', lines[0])
        self.assertIn(': blocks ffff zeros', lines[0])
        self.assertIn('first differing word in the dump at 0x00005104 (SDRAM 0xa8005104)',
                      ' '.join(lines))
        self.assertEqual(sum('first differing word' in line for line in lines), 1)

    def test_header_and_table(self):
        p = bytearray(self.payload)
        p[0x64:0x84] = bytes(32)
        self.assertEqual(self.phone(bytes(p))[0], 0, 'the SHA-256 field is not covered')
        p[-8] ^= 1
        rc, out = self.phone(bytes(p))
        self.assertEqual(rc, 0, out)
        self.assertIn('table copy 2 damaged', out)
        self.assertEqual(imgcrc.read_table(bytes(p))[0], 0x5FC0)
        size = imgcrc.table_size(0x5FC0)
        p[0x5FC0 + size - 8] ^= 1
        rc, out = self.phone(bytes(p))
        self.assertEqual(rc, 1)
        self.assertIn('both page CRC tables are damaged', out)
        with self.assertRaisesRegex(ValueError, 'table CRC'):
            imgcrc.read_table(bytes(p))
        p = bytearray(self.payload)
        p[0x84:0x94] = b'\xff' * 16
        self.assertEqual(self.phone(bytes(p))[0], 2)
        self.assertIsNone(imgcrc.read_table(bytes(p)))

    def test_add_table_refuses(self):
        with self.assertRaisesRegex(ValueError, 'not erased'):
            imgcrc.add_table(bytes(0x200))
        with self.assertRaisesRegex(ValueError, 'multiple of 4'):
            imgcrc.add_table(b'\xff' * 0x202)


class FlashWrites(unittest.TestCase):
    def test_deny_list(self):
        for name in ('hal_boot_ebu', 'flash_set_rcr', 'up_progmem_write', 'crashlog_write',
                     'exitflash_open', 'exitlog_write_crash', 'siesexit_append',
                     'hal_cfi_crash_program', 'hal_cfi_exit_erase', 'hal_cfi_crash_ready',
                     'cfi_exit_open', 'stock_code_foo'):
            self.assertTrue(check.DENIED_RE.fullmatch(name), name)
        for name in ('hal_boot_ebu_ram', 'hal_pmic_allowed', 'dsp_stream_at', 'fw89_data_mount',
                     'sd_write', 'hal_boot_flash_id', 'hal_cfi_program', 'flashmap_erase',
                     'crash_check', 'hal_pmic_wdt_poll_sram', 'exit_boot'):
            self.assertFalse(check.DENIED_RE.fullmatch(name), name)
        for name in ('hal_cfi_program', 'hal_cfi_init', 'cfi_write_buffer', 'flashmap_erase'):
            self.assertTrue(check.WRITERS_RE.fullmatch(name), name)

    PUT = ['a0000000 <hal_cfi_put>:',
           'a0000000:\tpush\t{r4, r5, r6, lr}',
           'a0000004:\tbl\ta0000100 <hal_cfi_writable>',
           'a0000008:\tbleq\ta0000200 <hal_panic>',
           'a000000c:\tldr\tr3, [pc, #8]\t@ a000001c <hal_cfi_put+0x1c>',
           'a0000010:\tstrh\tr5, [r4]',
           'a0000014:\tpop\t{r4, r5, r6, pc}',
           'a000001c:\t.word\t0xf00000c0',
           'a0000020 <other>:',
           'a0000020:\tbx\tlr']
    ADDR = {'hal_cfi_put': 0xA0000000, 'hal_cfi_writable': 0xA0000100, 'hal_panic': 0xA0000200}

    def guard(self, lines):
        return check.check_guard(check.functions('\n'.join(lines)), self.ADDR)

    def test_guard(self):
        self.assertEqual(self.guard(self.PUT), [])

    def test_guard_fails(self):
        no_call = [l for l in self.PUT if 'hal_cfi_writable>' not in l]
        self.assertIn('does not call', ' '.join(self.guard(no_call)))
        no_panic = [l for l in self.PUT if 'hal_panic>' not in l]
        self.assertIn('does not stop', ' '.join(self.guard(no_panic)))
        store_first = list(self.PUT)
        store_first[2], store_first[5] = store_first[5], store_first[2]
        self.assertIn('stores before', ' '.join(self.guard(store_first)))
        two = self.PUT[:6] + ['a0000012:\tstrh\tr5, [r4, #2]'] + self.PUT[6:]
        self.assertIn('2 halfword stores', ' '.join(self.guard(two)))

    def test_sgold_boot_separation(self):
        root = TMP / 'ebu-sgold'
        obj = root / 'hal/src/boot/sgold.c'
        obj.parent.mkdir(parents=True, exist_ok=True)
        obj.write_text('EBU_ADDRSEL(0) = 0xA0000010;')
        for name in ('sgold.c', 'hal_s66_ram_clocks', 'hal_sgold_start', 'hal_sgold_detect'):
            self.assertIn(name, ' '.join(check.check_ebu_users(root, linked={name})))
            self.assertEqual(check.check_ebu_users(root, s66_full=True, linked={name}), [])

    def test_ebu_users(self):
        self.assertEqual(check.check_ebu_users(), [])
        root = TMP / 'ebu'
        shutil.rmtree(root, ignore_errors=True)
        for rel, text in (('hal/src/cfi/cfi_bus.c', 'EBU_BUSCON(cs) = 0;'),
                          ('hal/src/cfi/cfi_amd.c', 'EBU_BUSCON(2) = 0;'),
                          ('hal/src/boot/ebu.c', 'EBU_ADDRSEL(4) = EBU_ADDRSEL(0);'),
                          ('platform/x/clean.c', 'int EBU_CLC_ok; uint32_t m = 0xF0000000;'),
                          ('platform/x/named.c', 'EBU_BUSCON(4) |= 1u << 31;'),
                          ('services/y/addr.h', '#define W (*(volatile uint32_t *)0xF00000C8)'),
                          ('apps/z/busap.S', 'ldr r0, =0xf0000100')):
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            (root / rel).write_text(text)
        errors = check.check_ebu_users(root)
        self.assertEqual(sorted(e.split(':')[0] for e in errors),
                         ['apps/z/busap.S', 'hal/src/cfi/cfi_amd.c', 'platform/x/named.c',
                          'services/y/addr.h'])

    # The AMD command set (hal/src/cfi/cfi_amd.c): hal_cfi_put asks cfi_amd_allowed first, which
    # asks hal_cfi_writable; the sequences store nothing themselves and call hal_cfi_put.
    AMD_PUT = ['a0000000 <hal_cfi_put>:',
               'a0000000:\tpush\t{r4, r5, r6, lr}',
               'a0000004:\tldr\tr3, [pc, #20]\t@ a0000020 <hal_cfi_put+0x20>',
               'a0000008:\tblx\tr3',
               'a000000c:\tbl\ta0000100 <hal_cfi_writable>',
               'a0000010:\tbleq\ta0000200 <hal_panic>',
               'a0000014:\tstrh\tr5, [r4]',
               'a0000018:\tpop\t{r4, r5, r6, pc}',
               'a0000020:\t.word\t0xa0000300',
               'a0000300 <cfi_amd_allowed>:',
               'a0000300:\tbl\ta0000100 <hal_cfi_writable>',
               'a0000304:\tstrh\tr3, [sp, #6]',
               'a0000308:\tbl\ta0000320 <cfi_amd_dyb_allowed>',
               'a0000320 <cfi_amd_dyb_allowed>:',
               'a0000320:\tbx\tlr',
               'a0000340 <hal_cfi_clear_stock_dyb>:',
               'a0000340:\tbl\ta0000360 <cfi_amd_stock_sector>',
               'a0000344:\tbl\ta0000000 <hal_cfi_put>',
               'a0000348:\tbl\ta0000401 <cfi_amd_protected>',
               'a0000360 <cfi_amd_stock_sector>:',
               'a0000360:\tbl\ta0000100 <hal_cfi_writable>',
               'a0000364:\tbl\ta0000370 <fw89_board>']
    AMD_ADDR = dict(ADDR, cfi_amd_allowed=0xA0000300)

    def amd(self, lines, senders=check.AMD_SENDERS):
        for i, name in enumerate(senders):
            lines = lines + [f'a00004{i:02x} <{name}>:',
                             f'a00004{i:02x}:\tbl\ta0000000 <hal_cfi_put>']
        return check.check_amd(check.functions('\n'.join(lines)), self.AMD_ADDR)

    def test_amd(self):
        self.assertEqual(self.amd(self.AMD_PUT), [])
        self.assertEqual(self.guard(self.AMD_PUT), [])

    def test_amd_fails(self):
        for address, target in [('0308', 'cfi_amd_dyb_allowed'), ('0340', 'cfi_amd_stock_sector'),
                                ('0348', 'cfi_amd_protected'), ('0364', 'fw89_board')]:
            lines = [l for l in self.AMD_PUT if not l.startswith(f'a000{address}:')]
            self.assertIn(f'does not call {target}', ' '.join(self.amd(lines)))
        no_call = [l for l in self.AMD_PUT if 'blx' not in l and '[pc, #20]' not in l]
        self.assertIn('does not call cfi_amd_allowed', ' '.join(self.amd(no_call)))
        late = list(self.AMD_PUT)
        late[2], late[6] = late[6], late[2]
        self.assertIn('stores before it calls cfi_amd_allowed', ' '.join(self.amd(late)))
        unchecked = [l for l in self.AMD_PUT if not l.startswith('a0000300:')]
        self.assertIn('cfi_amd_allowed: does not call hal_cfi_writable',
                      ' '.join(self.amd(unchecked)))
        store = self.AMD_PUT + ['a0000500 <cfi_amd_erase_start>:',
                                'a0000500:\tstrh\tr1, [r0, #170]']
        errors = self.amd(store, [n for n in check.AMD_SENDERS if n != 'cfi_amd_erase_start'])
        self.assertIn('cfi_amd_erase_start: stores a halfword', ' '.join(errors))
        self.assertIn('cfi_amd_erase_start: sends commands without', ' '.join(errors))
        missing = self.amd(self.AMD_PUT, check.AMD_SENDERS[1:])
        self.assertIn('missing', ' '.join(missing))


PROBE_SRC = ROOT / 'hal/src/boot/flash_id.S'


@unittest.skipUnless(shutil.which('arm-none-eabi-gcc'), 'no ARM toolchain')
class FlashIdProbe(unittest.TestCase):
    """check_flash_writes.py's ID-probe routine (D38 amended 2026-12-10): the real one passes
    with exactly CFI Query, Read Identifier and Read Array; any other command, any store it can't
    prove to be one of them, a call or a branch out fails, also inside that routine."""

    def probe(self, source):
        TMP.mkdir(parents=True, exist_ok=True)
        src, obj = TMP / 'flash_id.S', TMP / 'flash_id.o'
        src.write_text(source)
        subprocess.run(['arm-none-eabi-gcc', '-mcpu=arm926ej-s', '-marm', '-c', src, '-o', obj],
                       check=True)
        return check.check_probe(check.disassemble(obj))

    def mutated(self, old, new):
        source = PROBE_SRC.read_text()
        self.assertEqual(source.count(old), 1, old)
        return self.probe(source.replace(old, new))

    def test_real_routine(self):
        errors, commands = self.probe(PROBE_SRC.read_text())
        self.assertEqual(errors, [])
        self.assertEqual(commands, {0x90, 0x98, 0xFF, 0xAA, 0x55, 0xF0})

    def test_program_erase_lock_configuration_fail(self):
        for value, what in ((0x40, 'word program'), (0x41, 'word program'), (0xE8, 'buffered'),
                            (0xE9, 'buffered'), (0x10, 'word program'), (0x20, 'block erase'),
                            (0xD0, 'confirm or unlock'), (0x60, 'lock or configuration'),
                            (0x01, 'lock confirm'), (0x03, 'read configuration'),
                            (0x2F, 'lock-down'), (0xC0, 'protection'), (0x80, 'AMD erase'),
                            (0x12, 'not an ID command')):
            with self.subTest(command=hex(value)):
                errors, commands = self.mutated('mov\tr3, #0x90\n\tstrh\tr3, [r2]',
                                                f'mov\tr3, #0x{value:X}\n\tstrh\tr3, [r2]')
                self.assertEqual(len(errors), 1, errors)
                self.assertIn(what, errors[0])
                self.assertNotIn(value, commands)

    def test_extra_command_after_query(self):
        errors, _ = self.mutated('\tldrh\tr3, [r2, #0x20]\n',
                                 '\tmov\tr3, #0x60\n\tstrh\tr3, [r2]\n\tmov\tr3, #0x03\n'
                                 '\tstrh\tr3, [r2]\n\tldrh\tr3, [r2, #0x20]\n')
        self.assertEqual(len(errors), 2, errors)

    def test_unproven_stores_fail(self):
        cases = {
            'mov not right before': ('mov\tr3, #0x90\n\tstrh\tr3, [r2]',
                                     'mov\tr3, #0x90\n\tadd\tr3, r3, #0x10\n\tstrh\tr3, [r2]'),
            'other register': ('strh\tr3, [r2]\t\t@ Read Identifier',
                               'strh\tr1, [r2]'),
            'conditional mov': ('mov\tr3, #0x90\n\tstrh\tr3, [r2]',
                                'moveq\tr3, #0x90\n\tstrh\tr3, [r2]'),
            'word store': ('strh\tr3, [r2]\t\t@ Read Identifier', 'str\tr3, [r2]'),
            'byte store': ('strh\tr3, [r2]\t\t@ Read Identifier', 'strb\tr3, [r2]'),
            'push': ('mov\tr2, r0\n', 'push\t{r4, lr}\n\tmov\tr2, r0\n'),
            'multiple store': ('mov\tr2, r0\n', 'stmia\tr0, {r1, r3}\n\tmov\tr2, r0\n'),
        }
        for label, (old, new) in cases.items():
            with self.subTest(label):
                errors, _ = self.mutated(old, new)
                self.assertTrue(errors, label)

    def test_amd_unlock_only_for_autoselect(self):
        cases = {
            'program after the unlock': ('mov\tr3, #0x90\n\tstrh\tr3, [r1, #0xAA]',
                                         'mov\tr3, #0xA0\n\tstrh\tr3, [r1, #0xAA]'),
            'erase setup after the unlock': ('mov\tr3, #0x90\n\tstrh\tr3, [r1, #0xAA]',
                                             'mov\tr3, #0x80\n\tstrh\tr3, [r1, #0xAA]'),
            'reset after the unlock': ('mov\tr3, #0x90\n\tstrh\tr3, [r1, #0xAA]',
                                       'mov\tr3, #0xF0\n\tstrh\tr3, [r1, #0xAA]'),
            '0x55 without 0xAA': ('mov\tr3, #0xAA\n', 'mov\tr3, #0x98\n'),
            'conditional unlock': ('mov\tr3, #0x55\n\tstrh\tr3, [r1, #0x54]',
                                   'mov\tr3, #0x55\n\tstrheq\tr3, [r1, #0x54]'),
            'a branch in the sequence': ('\tadd\tr1, r2, #0x500\n',
                                         '\tcmp\tr0, #0\n\tbxeq\tlr\n\tadd\tr1, r2, #0x500\n'),
            'a second unlock': ('mov\tr3, #0xF0\n', 'mov\tr3, #0xAA\n'),
        }
        for label, (old, new) in cases.items():
            with self.subTest(label):
                errors, _ = self.mutated(old, new)
                self.assertTrue(errors, label)

    def test_calls_and_jumps_fail(self):
        for label, new in (('call', '\tbl\thal_boot_flash_id\n\tbx\tlr\n\t.size'),
                           ('register jump', '\tbx\tr2\n\t.size'),
                           ('pc write', '\tmov\tpc, lr\n\t.size'),
                           ('branch out', '\tb\t.+0x100\n\t.size')):
            with self.subTest(label):
                errors, _ = self.mutated('\tbx\tlr\n\t.size', new)
                self.assertTrue(errors, label)


OTP_SRC = ROOT / 'hal/src/boot/flash_otp.S'


@unittest.skipUnless(shutil.which('arm-none-eabi-gcc'), 'no ARM toolchain')
class FlashOtpRead(unittest.TestCase):
    """check_flash_writes.py's IMEI OTP read (D38 amended 2026-12-11, the IMEI): the real one
    passes with CFI Query, Read Array and AMD's Secured Silicon entry and exit; a protection
    program, any other command, or the entry or exit commands outside their sequences fail."""

    def otp(self, source):
        TMP.mkdir(parents=True, exist_ok=True)
        src, obj = TMP / 'flash_otp.S', TMP / 'flash_otp.o'
        src.write_text(source)
        subprocess.run(['arm-none-eabi-gcc', '-mcpu=arm926ej-s', '-marm', '-c', src, '-o', obj],
                       check=True)
        return check.check_otp(check.disassemble(obj, check.OTP_READ))

    def mutated(self, old, new):
        source = OTP_SRC.read_text()
        self.assertEqual(source.count(old), 1, old)
        return self.otp(source.replace(old, new))

    def test_real_routine(self):
        errors, commands = self.otp(OTP_SRC.read_text())
        self.assertEqual(errors, [])
        self.assertEqual(commands, {0x98, 0xFF, 0xAA, 0x55, 0x88, 0x90, 0x00})

    def test_other_commands_fail(self):
        for old, value, what in (('mov\tr3, #0x98\n', 0xC0, 'protection'),
                                 ('mov\tr3, #0x98\n', 0x90, 'outside its sequence'),
                                 ('mov\tr3, #0x88\n', 0xA0, 'AMD program'),
                                 ('mov\tr3, #0x88\n', 0x40, 'word program'),
                                 ('mov\tr3, #0x88\n', 0xE0, 'DYB'),
                                 ('mov\tr3, #0x90\n', 0xF0, 'not an ID command')):
            with self.subTest(command=hex(value)):
                errors, _ = self.mutated(old, f'mov\tr3, #0x{value:X}\n')
                self.assertTrue(errors)
                self.assertIn(what, ' '.join(errors))

    def test_sequences(self):
        cases = {
            'exit without 0x00': ('\tmov\tr3, #0\n\tstrh\tr3, [r2]', '\tnop'),
            '0x00 without the exit': ('\tmov\tr3, #0xFF\n', '\tmov\tr3, #0\n'),
            '0x88 without the unlock': ('\tadd\tr12, r2, #0x100\n\tldrh\tr0, [r12]\t',
                                        '\tmov\tr3, #0x88\n\tstrh\tr3, [r2]\n'
                                        '\tadd\tr12, r2, #0x100\n\tldrh\tr0, [r12]\t'),
            'conditional entry': ('mov\tr3, #0x88\n\tstrh\tr3, [r12, #0xAA]',
                                  'mov\tr3, #0x88\n\tstrhne\tr3, [r12, #0xAA]'),
            'a branch in the entry': ('\tmov\tr3, #0x88\n',
                                      '\tcmp\tr0, #0\n\tbxeq\tlr\n\tmov\tr3, #0x88\n'),
            'a word store': ('\tstrh\tr3, [r2]\t\t@ Read Array', '\tstr\tr3, [r2]'),
            'a call': ('\tbx\tlr\n\t.size', '\tbl\thal_boot_flash_id\n\tbx\tlr\n\t.size'),
        }
        for label, (old, new) in cases.items():
            with self.subTest(label):
                errors, _ = self.mutated(old, new)
                self.assertTrue(errors, label)


def gpio(t, pin, value):
    return f'[{t:12.9f}] [GPIO] WRITE[4] F4300000: {value:08X} (GPIO_PIN{pin}_X): PS(MANUAL)'


def mmicif(t, kind, width, addr, value):
    digits = 4 if width == 2 else 8
    return (f'[{t:12.9f}] [MMICIF] {kind:>5}[{width}] {addr:08X}: {value:0{digits}X} '
            f'(MMICIF_MMAP) (PC: A8000000, LR: A8000000)')


def pmic(t, reg, value):
    return f'[{t:12.9f}] [PMIC] WRITE[1] {reg:02X}: {value:02X}'


def w2182_write(t, reg, value):
    return [mmicif(t, 'WRITE', 2, 0xFA020000, 0), mmicif(t, 'WRITE', 4, 0xFA000000, 0x10000 + reg),
            mmicif(t, 'WRITE', 4, 0xFA000000, value)]


def w2182_read(t, reg, value):
    return [mmicif(t, 'WRITE', 2, 0xFA020000, 0), mmicif(t, 'WRITE', 4, 0xFA000000, 0x10000 + reg),
            mmicif(t, ' READ', 2, 0xFA020000, 0x80), mmicif(t, 'READ', 4, 0xFA000000, value)]


SETUP = [(0x41C, 0x02080000), (0x420, 0x00060000), (0x424, 0x000013F7), (0x42C, 0x00000008),
         (0x428, 0x003C0000), (0x830, 0x00010000), (0x834, 0x0000FF02), (0x838, 0x003C0000)]


def held_off(t=1.0, gpio_0_15=0x02080000):
    """Power-up, the stock's GPIO block and FW89's read-back, as hal_w2182_hold_flash_off()."""
    lines = [gpio(t, 89, 0x500), gpio(t, 112, 0x700), gpio(t, 89, 0x700),
             mmicif(t, 'WRITE', 2, 0xFA0F0000, 0), mmicif(t, 'WRITE', 4, 0xFA000000, 0x10000),
             mmicif(t, 'READ', 4, 0xFA000000, 0x574B1002)]
    for reg, value in SETUP:
        lines += w2182_write(t, reg, value)
    return lines + w2182_read(t, 0x41C, gpio_0_15) + w2182_read(t, 0x420, 0x00060000)


class PoweroffTrace(unittest.TestCase):
    POWER = '[ 123.45] [PMIC] WRITE[1] 0E: 14 (PMIC_POWER)\n'

    def test_delayed_split_write(self):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / 'trace.log'
            path.write_text(self.POWER.replace('0E:', '14:'))
            chunks = iter([self.POWER[:20], self.POWER[20:]])

            def append(_delay):
                with path.open('a') as out:
                    out.write(next(chunks))

            with path.open() as trace, patch.object(ramboot_test.time, 'sleep', append):
                self.assertTrue(ramboot_test.wait_poweroff(trace))
                self.assertEqual(next(chunks, None), None)

    def test_stale_or_wrong_value(self):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / 'trace.log'
            path.write_text(self.POWER)
            with path.open() as trace:
                trace.seek(0, 2)
                with path.open('a') as out:
                    out.write(self.POWER.replace('0E: 14', '0E: 04'))
                self.assertFalse(ramboot_test.wait_poweroff(trace, 0))


class AmdFlashTrace(unittest.TestCase):
    """ramboot_test.check_flash_ids() on the emulator's AMD log (an S75 with the Spansion part):
    autoselect and CFI query are the ID probe, programs and erases must lie in the volumes, and
    only an in-volume DYB clear is allowed among protection commands."""
    FFS = [('FFS_0', 0x01C00000, 0x01BC0000)]
    MODELS = ['[   0.000000000] [FLASH0]: FLASH 0001:227E:2230:2200, 0x00000000 ... 0x01FFFFFF',
              '[   0.000000000] [FLASH1]: FLASH 0001:227E:2230:2200, 0x02000000 ... 0x03FFFFFF']
    PROBE = [f'[  62.8] [FLASH{n}]: <0> {m} mode' for n in (0, 1)
             for m in ('CFI query', 'read array', 'autoselect', 'read array')] + \
        ['[  62.8] [FLASH0]: <0> SecSi sector mode', '[  62.8] [FLASH0]: <0> read array mode']
    TEXT = ('flash: cs0 32 MiB, cs2 32 MiB at 0xa2000000 by board (00000000 00000000 00000000)\n'
            'flash id: cs0 0001:227e:2230 cfi 0002 32 MiB, cs2 0001:227e:2230 cfi 0002 32 MiB\n')

    def run_check(self, lines, kind='fw89', text=TEXT):
        rundir = TMP / 'amd-trace'
        rundir.mkdir(parents=True, exist_ok=True)
        (rundir / 'trace.log').write_text('\n'.join(self.MODELS + self.PROBE + lines) + '\n')
        failures = []
        ramboot_test.check_flash_ids(rundir, kind, text, self.FFS, failures)
        return failures

    def test_dyb(self):
        entry = '[  65.0] [FLASH0]: <14> DYB mode'
        clear = '[  65.1] [FLASH0]: <14> DYB 01C20000: unprotected'
        self.assertEqual(self.run_check([entry, clear]), [])
        for bad in ('00040000', '01C20002', '03FA0000', '01800000'):
            self.assertTrue(self.run_check([entry, clear.replace('01C20000', bad)]))
        self.assertTrue(self.run_check([entry, clear.replace('unprotected', 'protected')]))
        self.assertTrue(self.run_check([entry, clear], kind='bare'))

    def test_writes_in_the_volume(self):
        lines = ['[  65.0] [FLASH0]: <14> erase sector 01C20000...01C3FFFF',
                 '[  65.1] [FLASH0]: <14> write to buffer at page 01C20040',
                 '[  65.1] [FLASH0]: <14> program buffer to flash at page 01C20040',
                 '[  65.2] [FLASH1]: <3> program word 1234 to 02600000']
        self.assertEqual(self.run_check(lines), [])

    def test_bare_probe_only(self):
        self.assertEqual(self.run_check([], 'bare'), [])

    def test_otp_read(self):
        """CS0's one Secured Silicon entry is the IMEI read (D38 amended 2026-12-11, the IMEI);
        another one, or one on CS2, fails."""
        self.assertEqual(self.run_check([]), [])
        for kind in ('fw89', 'bare'):
            with self.subTest(kind):
                twice = self.run_check(['[  65.0] [FLASH0]: <0> SecSi sector mode'], kind)
                self.assertTrue(twice)
                cs2 = self.run_check(['[  65.0] [FLASH1]: <0> SecSi sector mode'], kind)
                self.assertTrue(cs2)
        self.PROBE = self.PROBE[:-2]
        self.assertIn('FLASH0 got', ' '.join(self.run_check([], 'bare')))

    def test_outside(self):
        failures = self.run_check(['[  65.0] [FLASH0]: <0> erase sector 00040000...0005FFFF'])
        self.assertIn('outside the stock FFS', ' '.join(failures))

    def test_forbidden(self):
        for line in ('<0> DYB 01C20000: unprotected', '<0> DYB mode', '<0> PPB lock bit set',
                     '<0> lock register: FFFC', '<0> configuration register: 1FCB',
                     '<0> chip erase', '<0> unlock bypass',
                     '<0> erase suspend', '<0> write 00FF at 01800000 ignored',
                     '<14> program in a protected sector ignored'):
            with self.subTest(line):
                failures = self.run_check([f'[  65.0] [FLASH0]: {line}'])
                self.assertIn('no FFS write needs', ' '.join(failures))

    def test_id_line(self):
        wrong = self.TEXT.replace('cs2 0001:227e:2230', 'cs2 0000:0000')
        self.assertIn('flash id: cs2', ' '.join(self.run_check([], text=wrong)))


class BoostGate(unittest.TestCase):
    """ramboot_test.boost_gate(): the S75 boost only after GPIO3 was read back held low (D46)."""
    BOOST, IDLE = pmic(2.0, 0x14, 0x3E), pmic(2.0, 0x14, 0x3A)

    def gate(self, lines):
        return ramboot_test.boost_gate(lines)

    def test_held_off_then_boost(self):
        self.assertEqual(self.gate(held_off() + [self.BOOST]), (1, 1, []))

    def test_no_chip(self):
        # The emulator: the id read times out, the chip is powered down, nothing is lit.
        lines = [gpio(1, 112, 0x700), mmicif(1, 'WRITE', 2, 0xFA0F0000, 0),
                 mmicif(1, 'WRITE', 4, 0xFA000000, 0x10000), gpio(1, 112, 0x500), self.IDLE]
        self.assertEqual(self.gate(lines), (0, 0, []))

    def test_boost_without_read_back(self):
        boosts, reads, problems = self.gate([gpio(1, 112, 0x700), self.BOOST])
        self.assertEqual((boosts, reads, len(problems)), (1, 0, 1))
        lines = held_off()
        del lines[-8:]  # no read-back of 0x41C and 0x420
        self.assertEqual(len(self.gate(lines + [self.BOOST])[2]), 1)

    def test_gpio3_high_or_input(self):
        self.assertEqual(len(self.gate(held_off(gpio_0_15=0x02080008) + [self.BOOST])[2]), 1)
        self.assertEqual(len(self.gate(held_off(gpio_0_15=0x02000000) + [self.BOOST])[2]), 1)

    def test_setup_incomplete(self):
        lines = held_off()
        i = lines.index(mmicif(1.0, 'WRITE', 4, 0xFA000000, 0x10838))
        del lines[i - 1:i + 2]
        self.assertEqual(len(self.gate(lines + [self.BOOST])[2]), 1)

    def test_reset_or_power_down_after_read_back(self):
        for pin in (89, 112):
            with self.subTest(pin=pin):
                lines = held_off() + [gpio(1.5, pin, 0x500), self.BOOST]
                self.assertEqual(len(self.gate(lines)[2]), 1)

    def test_other_register_write_after_read_back(self):
        lines = held_off() + w2182_write(1.5, 0x85C, 0x20000000) + [self.BOOST]
        self.assertEqual(len(self.gate(lines)[2]), 1)
        # Writing a GPIO-block value again doesn't lift the hold, other bus writes do.
        lines = held_off() + w2182_write(1.5, 0x41C, 0x02080000) + [self.BOOST]
        self.assertEqual(self.gate(lines)[2], [])
        lines = held_off() + [mmicif(1.5, 'WRITE', 1, 0xFA000000, 0x01), self.BOOST]
        self.assertEqual(len(self.gate(lines)[2]), 1)

    def test_boost_off_is_free(self):
        self.assertEqual(self.gate([self.IDLE, pmic(1, 0x14, 0x3A)]), (0, 0, []))


class PmicAllowList(unittest.TestCase):
    def run_allow(self, board, body, held_off=False):
        """held_off: what the stub hal_w2182_flash_held_off() answers (D46's boost gate)."""
        out = TMP / f'{board}-{int(held_off)}'
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
        subprocess.run([sys.executable, ROOT / 'tools/boardgen/boardgen.py', '--board', board,
                        '--out', out / 'gen'], check=True, capture_output=True)
        main = out / 'main.c'
        main.write_text('#include <stdbool.h>\n#include <stdint.h>\n#include <stdio.h>\n'
                        '#include <hal/w2182.h>\n'
                        'bool hal_pmic_allowed(uint8_t id, uint8_t reg, uint8_t value);\n'
                        'bool hal_w2182_flash_held_off(void) {\n'
                        f'\treturn {"true" if held_off else "false"};\n}}\n'
                        f'int main(void) {{\n{body}\treturn 0;\n}}\n')
        exe = out / 'allow'
        subprocess.run(['cc', '-std=c17', '-Wall', '-Wextra', '-Werror', f'-I{out / "gen"}',
                        f'-I{ROOT / "hal/include"}', f'-I{ROOT / "hal/regs"}',
                        f'-I{ROOT / "third_party/bsp/lib/gen"}', main,
                        ROOT / 'hal/src/pmic/pmic_allow.c', ROOT / 'hal/src/pmic/pmic_type.c',
                        out / 'gen/board.c', '-o', exe], check=True)
        text = subprocess.run([exe], check=True, capture_output=True, text=True).stdout
        return [tuple(map(int, line.split())) for line in text.splitlines()]

    def allowed_pairs(self, board, held_off=False, pmic_id=0x85):
        return self.run_allow(board, '\tfor (int r = 0; r < 256; r++)\n'
                                     '\t\tfor (int v = 0; v < 256; v++)\n'
                                     f'\t\t\tif (hal_pmic_allowed({pmic_id}, r, v))\n'
                                     '\t\t\t\tprintf("%d %d\\n", r, v);\n', held_off)

    # doc/hw/pmic.md facts 25, 28, 35, 36: the registers whose stock values depend on the type.
    TYPE_REGS = (0x06, 0x09, 0x0B, 0x14)
    # One identification per type (fact 16): 0x25 is the owner's S75 (type 3), 0x85 the emulator's.
    IDS = (0x84, 0x04, 0x85, 0x25, 0x86, 0x06, 0x00, 0xFF)

    def test_every_identification(self):
        # Fact 35: the stock runs with every identification, so every one has a list; apart from
        # the type-dependent registers (test/host/hal/test_pmic_types.c checks their values) it is
        # the traced type 2's.
        for board in ('el71', 's75', 's68'):
            type2 = {p for p in self.allowed_pairs(board) if p[0] not in self.TYPE_REGS}
            for pmic_id in self.IDS:
                with self.subTest(board=board, id=hex(pmic_id)):
                    pairs = set(self.allowed_pairs(board, pmic_id=pmic_id))
                    self.assertEqual({p for p in pairs if p[0] not in self.TYPE_REGS}, type2)
                    if board != 'el71' or pmic_id & 0x87 in (0x85, 0x05):
                        self.assertEqual(pairs, set(self.allowed_pairs(board)))

    def test_el71_types(self):
        el71 = {i: {p for p in self.allowed_pairs('el71', pmic_id=i) if p[0] in self.TYPE_REGS}
                for i in (0x84, 0x86, 0x00)}
        self.assertEqual(el71[0x84], {(0x06, 0x0D), (0x06, 0x1D), (0x09, 0xB7), (0x0B, 0x00),
                                      (0x0B, 0x08), (0x14, 0x01), (0x14, 0x05)})
        self.assertEqual(el71[0x86], {(0x06, 0x0D), (0x06, 0x1D), (0x0B, 0x12), (0x0B, 0x1A),
                                      (0x14, 0xBA), (0x14, 0xBE)})
        self.assertEqual(el71[0x00], {(0x06, 0x00), (0x06, 0x10), (0x0B, 0x00), (0x0B, 0x08),
                                      (0x14, 0x00), (0x14, 0x04)})

    def test_only_stock_writes(self):
        # The traced part is the emulator's 0x85 (type 2); 0x25 (type 3) gets the same list.
        for board, held_off in (('el71', False), ('s75', False), ('s75', True), ('s68', False)):
            for pmic_id in (0x85, 0x25):
                with self.subTest(board=board, held_off=held_off, id=hex(pmic_id)):
                    stock = ramboot_test.stock_writes(board)
                    pairs = self.allowed_pairs(board, held_off, pmic_id)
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
        self.assertIn((0x09, 0xFF), s75)       # SUPPLY_CONTROL_1: the S75's and S68's boot value
        self.assertIn((0x09, 0xFF), set(self.allowed_pairs('s68')))
        self.assertFalse([p for p in el71 if p[0] == 0x09])
        self.assertNotIn((0x12, 0x30), s75)    # the S75 backlight stays at or below 0x28 or 0x40
        self.assertIn((0x12, 0x30), el71)

    def test_s75_boost_gated(self):
        # VBOOST feeds the S75's flash LED too (doc/hw/board-s75.md facts 45-47): LIGHT_CONTROL's
        # LED2 bit is EXTBOOST_EN. The stock's "on" values 0x3E and LIGHT_ENABLE 0x05 are allowed
        # on the S75 only while the W2182 holds the flash LED off (D46); nothing else changes.
        s75 = set(self.allowed_pairs('s75'))
        held = set(self.allowed_pairs('s75', held_off=True))
        el71 = set(self.allowed_pairs('el71'))
        self.assertEqual({v for r, v in s75 if r == 0x14}, {0x3A})
        self.assertEqual({v for r, v in s75 if r == 0x0C}, {0x07})
        self.assertEqual(held - s75, {(0x14, 0x3E), (0x0C, 0x05)})
        self.assertEqual(s75 - held, set())
        self.assertIn((0x14, 0x3E), el71)
        self.assertIn((0x0C, 0x05), el71)
        self.assertEqual(el71, set(self.allowed_pairs('el71', held_off=True)))

    def test_s68(self):
        # The stock S68 (pmic-stock-writes.md, S-S68): its own loudspeaker steps, the boost values
        # without a W2182 gate, 44.1/48 kHz rates, no DAC 0x70 and no headset values.
        s68 = set(self.allowed_pairs('s68'))
        self.assertEqual({v for r, v in s68 if r == 0x50} - {0x39, 0xB9}, set(range(0x84, 0xA1, 2)))
        self.assertTrue({(0x14, 0x3E), (0x0C, 0x05), (0x0E, 0x14)} <= s68)
        self.assertTrue({(0x59, 0x70), (0x59, 0x80)} <= s68)
        self.assertFalse({(0x52, 0x70), (0x55, 0x0C), (0x43, 0x01)} & s68)
        self.assertEqual(s68, set(self.allowed_pairs('s68', held_off=True)))


if __name__ == '__main__':
    unittest.main()
