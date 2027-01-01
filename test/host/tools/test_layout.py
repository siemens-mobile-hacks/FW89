# SPDX-License-Identifier: MIT
"""tools/sdk/layout.py: a small image linked with everything at its own place, then changed as a
firmware update would change it: only what changed may move or differ."""
import contextlib
import io
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/sdk'))
import layout  # noqa: E402
import slots  # noqa: E402
import update_cost  # noqa: E402

CC = shutil.which('arm-none-eabi-gcc')
QEMU = shutil.which('qemu-arm')

# SDRAM is out of a call's reach from the flash, as on the phone.
SCRIPT = '''
MEMORY { flash (rx) : ORIGIN = 0x10000, LENGTH = 1M
         sdram (rwx) : ORIGIN = 0x8000000, LENGTH = 1M }
ENTRY(_start)
SECTIONS {
  .text : {
    INCLUDE layout-boot.ld
    *libcore.a:boot.o(.text .text.*)
    _fw89_layout_boot_end = .;
    . = 0x1000;
    INCLUDE slots-flash.ld
    INCLUDE layout-text.ld
    EXCLUDE_FILE(*libcore.a:fast.o) *(.text .text.*)
    *(.rodata .rodata.*)
  } > flash
  .sdram_text : ALIGN(4096) {
    INCLUDE slots-sdram.ld
    INCLUDE layout-sdram_text.ld
    *libcore.a:fast.o(.text .text.*)
  } > sdram
  .data : { INCLUDE layout-data.ld
            *(.data .data.*) } > sdram
  .bss : ALIGN(4096) { INCLUDE layout-bss.ld
         *(.bss .bss.*) } > sdram
}
'''

FAST = '''
int from_flash(int);
int plain_fast(int x) { return x * 3; }
int fast(int x) { return from_flash(x) + 1; }
'''
ONE = '''
int fast(int); extern int count;
static char buffer[64];
static int calls = 5;
__attribute__((noinline)) static int hidden(int x) { %(hidden)s return x + calls; }
int from_flash(int x) { return x + 10; }
const char *title(void) { return "a title"; }
const char *name(int i) { return i ? "%(string)s" : "another"; }
int one(int x) { calls++; buffer[x] = 7; count += buffer[x]; return hidden(fast(x)); }
'''
WRAP = '''
int __real_plain_fast(int);
int __wrap_plain_fast(int x) { return __real_plain_fast(x + 1) - 3; }
'''
MAIN = '''
int one(int); int two(int); int plain_fast(int); extern int count;
const char *title(void); const char *name(int);
%(refs)s
int main_(void) {
	if (one(1) != 18) return 1;
	if (two(2) != 104) return 2;
	if (plain_fast(4) != 12) return 3;
	if (count != 107) return 4;
	if (title()[2] != 't' || name(0)[1] != 'n') return 5;
	return 0;
}
__attribute__((naked, target("arm"))) void _start(void) {
	__asm__("bl main_\\n mov r7, #1\\n svc 0");
}
'''


def grow(n):
    return ''.join(f'__asm__ volatile("add %0, #{i % 200 + 1}\\n sub %0, #{i % 200 + 1}" : "+l"(x));'
                   for i in range(n))


@unittest.skipUnless(CC, 'no arm-none-eabi-gcc')
class Layout(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix='layout-'))
        self.addCleanup(shutil.rmtree, self.tmp)
        self.file = self.tmp / 'layout.txt'
        self.count = 0

    def link(self, hidden=0, string='one', new=False, filler=40, slotted=(), sdram=0, values=0, wrap=False, ok=True):
        """Links the image as an update of the last recorded one; {symbol: address}."""
        self.count += 1
        d = self.tmp / f'{self.count}'
        d.mkdir()
        # An object outside a library is known by its last two folders.
        (d / 'image/src').mkdir(parents=True)

        def compile_(name, content, *flags):
            (d / f'{name}.c').write_text(content)
            subprocess.run([CC, '-c', '-mcpu=arm926ej-s', '-Os', '-ffunction-sections',
                            '-fdata-sections', '-fno-common', *(flags or ['-mthumb']),
                            d / f'{name}.c', '-o', d / f'{name}.o'], check=True)
            return d / f'{name}.o'
        two = 'int count = 100;\nint two(int x) { return x + 102; }\n' + ''.join(
            f'int filler{i}(int x) {{ {grow(20)} return x + {i}; }}\n' for i in range(filler))
        main = MAIN % {'refs': f'int filler0(int); {"int later(int);" if new else ""}'
                       'int (*const keep[])(int) = {' +
                       ', '.join([*(f'filler{i}' for i in range(filler)), *(['later'] * new)]) + '};\n' +
                       ('int slow(int); int (*const keep_slow)(int) = slow;\n' if sdram else '') +
                       ('extern int table[]; int *const keep_table = table;\n' if values else '')}
        for name, used in (('keep_slow', sdram), ('keep_table', values)):
            if used:
                main = main.replace('if (one(1)', f'if (!*(void *const volatile *)&{name}) return 7;\n\tif (one(1)')
        main = '\n'.join(f'int filler{i}(int);' for i in range(filler)) + main.replace(
            'if (one(1)', 'if (!keep[*(volatile int *)&count - 100]) return 6;\n\tif (one(1)')
        objects = [compile_('boot', 'int booted(int x) { return x + 1002; }'),
                   compile_('fast', FAST + (f'int slow(int x) {{ {grow(sdram)} return x; }}\n' if sdram else '') +
                            (f'int table[{values}] = {{1}};\n' if values else ''), '-marm'),
                   compile_('one', ONE % {'hidden': grow(hidden), 'string': string} + (WRAP if wrap else '')),
                   compile_('two', two),
                   compile_('standins', '\n'.join(f'void {n}(void) {{}}' for n in slots.STANDINS))]
        if new:
            objects.insert(0, compile_('later', 'static int state = 3; const char *text(void) '
                                       '{ return "later"; }\nint later(int x) { return state += x; }'))
        lib = d / 'libcore.a'
        subprocess.run(['arm-none-eabi-ar', 'rcs', lib, *objects], check=True)
        (d / 'image.ld').write_text(SCRIPT)
        (d / 'names.txt').write_text('\n'.join(['booted', *slotted]) + '\n')
        elf = d / 'image.elf'
        self.err = io.StringIO()
        with mock.patch.object(sys, 'argv', [str(x) for x in (
                'slots.py', '--slots', self.tmp / 'slots.txt', 'link', '--layout', self.file,
                '--block', '0x1000', '--out', d / 'out', '--ldscript', d / 'image.ld', '--names',
                d / 'names.txt', '--', CC, '-nostdlib', '-mcpu=arm926ej-s',
                f'-T{d / "image.ld"}', '-Wl,--gc-sections', f'-Wl,-Map={d / "image.map"}',
                *(['-Wl,--wrap=plain_fast'] if wrap else []),
                compile_('main', main).rename(d / 'image/src/main.o'), '-o', elf, lib)]), contextlib.redirect_stderr(self.err):
            status = slots.main()
        self.assertEqual(status == 0, ok, self.err.getvalue())
        if not ok:
            return None
        self.assertFalse((d / 'out/work').exists())
        if QEMU:
            self.assertEqual(subprocess.run([QEMU, elf]).returncode, 0)
        self.map = (d / 'image.map').read_text()
        shutil.copy(d / 'out/layout.txt', self.file)
        flash = d / 'flash.bin'
        subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', '-j', '.text', elf, flash],
                       check=True)
        self.flash = flash.read_bytes()
        out = subprocess.run(['arm-none-eabi-nm', elf], check=True, capture_output=True, text=True)
        return {n: int(a, 16) for a, _, n in map(str.split, out.stdout.splitlines())
                if not re.match(r'__near_|_fw89_', n)}

    def changed(self, before):
        """The pages of the flash that differ from BEFORE."""
        size = max(len(before), len(self.flash))
        a, b = before.ljust(size, b'\xff'), self.flash.ljust(size, b'\xff')
        return [i for i in range(0, size, 0x1000) if a[i:i + 0x1000] != b[i:i + 0x1000]]

    def test_the_same_again(self):
        first, flash = self.link(), None
        flash, text = self.flash, self.file.read_text()
        self.assertEqual(self.link(), first)
        self.assertEqual(self.flash, flash)
        self.assertEqual(self.file.read_text(), text)
        self.assertNotIn('~', self.map)

    def test_a_change_that_fits_moves_nothing(self):
        first = self.link()
        flash = self.flash
        self.assertEqual(self.link(hidden=1, string='two'), first)
        self.assertLessEqual(len(self.changed(flash)), 2)

    def test_an_outgrown_function_moves_alone(self):
        first = self.link()
        flash, end = self.flash, len(self.flash)
        second = self.link(hidden=60)
        self.assertEqual({n for n in first if first[n] != second[n]}, {'hidden'})
        self.assertLessEqual(len(self.changed(flash)), 2)
        self.assertEqual(len(self.flash), end)

    def test_a_new_file_moves_nothing(self):
        first = self.link()
        flash = self.flash
        second = self.link(new=True)
        self.assertEqual({n for n in first if first[n] != second[n]} - {'main_'}, set())
        self.assertIn('later', second)
        # Gone again: its place is free, and nothing else notices.
        self.assertEqual(self.link(), first)
        self.assertEqual(self.changed(flash), [])

    def test_more_than_the_spare_room(self):
        first = self.link()
        flash, end = self.flash, len(self.flash)
        second = self.link(filler=640)
        self.assertEqual({n for n in first if first[n] != second[n]} - {'main_', 'keep'}, set())
        self.assertGreater(len(self.flash), end)
        self.assertEqual(len(self.flash) % 0x1000, 0)
        self.assertEqual(self.flash[0x1000:0x1100], flash[0x1000:0x1100])

    def test_growing_code_and_data_in_sdram_moves_no_other_variable(self):
        first = self.link()
        self.link(sdram=60)
        second = self.link(sdram=60, values=700)
        fixed = ('count', 'calls', 'fast', 'plain_fast', 'one', 'two')
        self.assertEqual({n: second[n] for n in fixed}, {n: first[n] for n in fixed})

    @mock.patch.dict(layout.SLOTS_SPARE, {'.text': 0x1000})
    def test_new_slots_move_only_what_was_in_their_way(self):
        first = self.link(filler=80)
        fixed = [n for n in first if not n.startswith('fw89_slot_') and n not in slots.STANDINS]
        second = self.link(filler=80, slotted=['filler70'])
        self.assertEqual([n for n in fixed if first[n] != second[n]], ['filler70'])
        # 60 slots of 256 bytes are more than the room kept for them.
        names = [f'filler{i}' for i in range(20, 80)]
        second = self.link(filler=80, slotted=names)
        moved = {n for n in fixed if first[n] != second[n]} - set(names)
        self.assertGreater(len(moved), 0)
        end = max(v for n, v in second.items() if n.startswith('fw89_slot_')) + 256
        table = min(v for n, v in second.items() if n.startswith('__far_text'))
        self.assertEqual([n for n in moved if first[n] >= end and not n.startswith('__far') and
                          not table <= first[n] < table + layout.FAR_SIZE['.text']], [])

    def test_far_calls_keep_their_entries(self):
        first = self.link()
        far = {n for n in first if n.startswith('__far')}
        self.assertEqual(far, {'__far_text__fast', '__far_text__plain_fast',
                               '__far_sdram_text__from_flash'})
        second = self.link(new=True, filler=60)
        self.assertEqual({n: second[n] for n in far}, {n: first[n] for n in far})

    def test_linker_stubs_follow_the_last_constant(self):
        # Leave the Thumb calls into SDRAM to ld, as for a caller out of reach of
        # the far table. Its stubs must fit even with constants after the code.
        with mock.patch.dict(layout.REACH, {layout.THM_CALL: 0x20000000}):
            syms = self.link()
        stubs = [a for n, a in syms.items() if n.endswith(('_from_thumb', '_veneer'))
                 and a < 0x8000000]
        self.assertTrue(stubs)
        self.assertGreater(min(stubs), syms['keep'])

    def test_places_that_do_not_fit_the_flash(self):
        first = self.link(filler=300)
        with mock.patch.dict(globals(), SCRIPT=SCRIPT.replace('LENGTH = 1M', 'LENGTH = 96K', 1)):
            second = self.link(filler=1)
        self.assertLess(second['_start'], 0x10000 + (96 << 10))
        self.assertGreater(first['_start'], second['_start'])

    def test_a_wrapped_function_out_of_reach(self):
        syms = self.link(wrap=True)
        self.assertIn('__far_text____real_plain_fast', syms)
        self.assertEqual([n for n in syms if n.endswith(('_from_thumb', '_veneer'))], [])

    def test_a_larger_table_moves_only_what_was_behind_it(self):
        with mock.patch.dict(layout.FAR_SIZE, {'.text': 8}):
            self.link(filler=350, ok=False)
            self.assertIn('2 far calls, room for 1', self.err.getvalue())
        with mock.patch.dict(layout.FAR_SIZE, {'.text': 16}):
            first = self.link(filler=350)
        with mock.patch.dict(layout.FAR_SIZE, {'.text': 0x400}):
            second = self.link(filler=350)
        table = first['__far_text__fast'] & ~0xF
        moved = [n for n in first if first[n] != second[n]]
        self.assertTrue(moved)
        self.assertEqual([n for n in moved if not table <= first[n] < table + 0x400], [])

    def test_a_static_function_out_of_reach(self):
        with mock.patch.dict(layout.REACH, {layout.THM_CALL: 0x5000}):
            syms = self.link(filler=350)
            moved = self.link(filler=350, hidden=200)
        self.assertNotEqual(syms['hidden'], moved['hidden'])
        self.assertTrue(any(re.fullmatch(r'__far_text_\d+_hidden', n) for n in moved), moved)

    def test_a_broken_file_is_refused(self):
        self.link()
        self.file.write_text(self.file.read_text() + 'nonsense\n')
        self.link(ok=False)
        self.assertIn('layout line', self.err.getvalue())


MODULE = '''
extern int far_away(int);
static int count = 3; static int seen[40];
static const char *const words[] = {"%(word)s", "end"};
int work%(n)d(int x) { %(body)s seen[x & 31]++; return far_away(x) + count++ + words[x & 1][0]; }
'''


@unittest.skipUnless(CC, 'no arm-none-eabi-gcc')
class Module(unittest.TestCase):
    """The relocatable link of a package's module (fw89pkg.py)."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix='module-'))
        self.addCleanup(shutil.rmtree, self.tmp)
        self.places, self.count = '', 0

    def link(self, grown=0, word='first', files=12, compact=False):
        self.count += 1
        d = self.tmp / f'{self.count}'
        d.mkdir()
        objects = []
        for n in range(files):
            (d / f'{n}.c').write_text(MODULE % {'n': n, 'body': grow(20 + (grown if n == 2 else 0)),
                                                'word': word if n == 1 else f'word {n}'})
            subprocess.run([CC, '-c', '-mcpu=arm926ej-s', '-marm', '-Os', '-ffunction-sections',
                            '-fdata-sections', d / f'{n}.c', '-o', d / f'{n}.o'], check=True)
            objects.append(('-', f'{n}.o', d / f'{n}.o'))
        roots = [f'--undefined=work{n}' for n in range(files)]
        self.places = layout.link_module('arm-none-eabi-ld', layout.ROOT / 'sdk/elf/module.ld', objects,
                                         ['-r', '-d', '--gc-sections', *roots], d / 'module.o',
                                         self.places, d / 'work', compact=compact)
        out = subprocess.run(['arm-none-eabi-nm', d / 'module.o'], check=True, capture_output=True,
                             text=True).stdout
        found = {f[-1]: int(f[0], 16) for f in map(str.split, out.splitlines()) if len(f) == 3}
        sizes = subprocess.run(['arm-none-eabi-size', '-A', d / 'module.o'], check=True,
                               capture_output=True, text=True).stdout
        return ({n: v for n, v in found.items() if n.startswith('work')},
                re.findall(r'^\.(?:text|rodata|data|bss) +(\d+)', sizes, re.M))

    def test_the_same_again(self):
        first, places = self.link(), self.places
        self.assertEqual(self.link(), first)
        self.assertEqual(self.places, places)

    def test_a_change_moves_only_what_outgrew_its_place(self):
        first, sizes = self.link()
        self.assertEqual(self.link(word='other'), (first, sizes))
        second, _ = self.link(grown=20)
        self.assertEqual({n for n in first if first[n] != second[n]}, {'work2'})

    def test_a_new_file_moves_nothing(self):
        first, _ = self.link()
        second, _ = self.link(files=13)
        self.assertEqual({n: second[n] for n in first}, first)

    def test_reclaim_removed_code(self):
        first = self.link()
        old = layout.parse(self.places)
        end, _ = old['.text end']
        old['.text - removed.o .text.removed'] = (end, 8192)
        old['.text end'] = (end + 8192, 0)
        self.places = layout.render(old)
        self.assertNotEqual(self.link(), first)
        self.places = layout.render(old)
        self.assertEqual(self.link(compact=True), first)
        self.assertNotIn('removed.o', self.places)
        self.assertEqual(self.link(compact=True), first)

    def test_a_closed_gap_keeps_the_cache_lines(self):
        old = {'.text a': (0, 100), '.text gone': (100, 20000), '.text b': (20100, 40),
               '.text c': (20200, 8), '.text end': (0x5000, 0), '.bss d': (0, 4), '.bss end': (64, 0)}
        new = layout.close_gaps(old, set(old) - {'.text gone'})
        self.assertEqual(new, {'.text a': (0, 100), '.text b': (20100 - 0x4000, 40),
                               '.text c': (20200 - 0x4000, 8), '.text end': (0x1000, 0),
                               '.bss d': (0, 4), '.bss end': (64, 0)})
        self.assertEqual(layout.close_gaps(new, new), new)


class Updates(unittest.TestCase):
    def test_dirty_hole_before_clean_tail(self):
        a = layout.Area('.text', {'.text end': (40960, 0)}, 8192, optimize=True)
        a.keep([(0, 8192), (8704, 24576)])
        a.mark(8192, 10)
        self.assertEqual(a.put(128, 4, 0)[0], 8192)
        self.assertEqual(a.put(100, 4, 0, previous=8448)[0], 8448)
        self.assertEqual(a.put(1024, 4, 0)[0], 24576)
        self.assertEqual(a.finish(0), 40960)

    def test_growth_respects_tail(self):
        a = layout.Area('.text', {'.text end': (20480, 0)}, 4096, optimize=True)
        a.keep([(0, 12000)])
        self.assertEqual(a.put(260, 4, 0, extra=64), (12000, layout.room(260)))
        self.assertEqual(a.finish(0), 20480)

    def test_literals(self):
        _, _, old = layout.pack_strings(b'abcdef\0unchanged\0last\0', 'pool ', {}, 24)
        new, offsets, saved = layout.pack_strings(b'xy\0unchanged\0last\0', 'pool ', old, 24)
        self.assertEqual(new, b'xy\0\0\0\0\0unchanged\0last\0')
        self.assertEqual(offsets, {0: 0, 3: 7, 13: 17})
        self.assertEqual(layout.pack_strings(b'xy\0unchanged\0last\0', 'pool ', saved, 24)[0], new)
        compact = b'abcdefgh\0unchanged\0last\0'
        self.assertEqual(layout.pack_strings(compact, 'pool ', old, 24)[0], compact)

    def test_word_aligned_pool(self):
        old = b'first\0\0\0two\0last\0'
        _, _, saved = layout.pack_strings(old, 'pool ', {}, 20, 4)
        body, offsets, _ = layout.pack_strings(b'a\0\0\0two\0last\0', 'pool ', saved, 20, 4)
        self.assertEqual((offsets, body[8:]), ({0: 0, 4: 8, 8: 12}, b'two\0last\0'))
        self.assertIsNone(layout.pack_strings(b'a\0xyb\0', 'pool ', {}, 20, 4))

    def test_erase_and_program(self):
        cost = update_cost.measure(b'abcdefgh' + b'\xff' * 8, b'abcDefghxyz', 8, 4)
        self.assertEqual((cost.blocks, cost.touched, cost.changed), (2, 2, 4))
        self.assertEqual((cost.erased, cost.written, cost.programmed), (1, 11, 12))
        # A shrinking update preserves everything after its last byte.
        cost = update_cost.measure(b'abcdefgh', b'abcd', 8, 4)
        self.assertEqual((cost.touched, cost.programmed), (0, 0))
        cost = update_cost.measure(b'abcdefgh', b'\xff' * 4, 8, 4)
        self.assertEqual((cost.erased, cost.programmed), (1, 4))

    def test_report_references(self):
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()) as out:
            root = Path(folder)
            main, release, build = root / 'main', root / 'release', root / 'sgold'
            release.mkdir()
            build.mkdir()
            name = 'fw89-sgold.img'
            (release / name).write_bytes(b'0')
            (build / name).write_bytes(b'1')
            update_cost.compare_builds([build], main, save=True)
            (build / name).write_bytes(b'2')
            update_cost.compare_builds([build], main, release)
            self.assertEqual(out.getvalue().count('1 changed bytes'), 2)
            self.assertEqual((main / name).read_bytes(), b'1')
            update_cost.compare_builds([build], main, release, save=True)
            self.assertEqual((main / name).read_bytes(), b'2')
            self.assertEqual((release / name).read_bytes(), b'0')

    def test_map_uses_load_addresses(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'image.map'
            path.write_text('Linker script and memory map\n.text 0x1000 0x400\n'
                            ' .text.main 0x1080 0x10 path/main.o\n'
                            '.data 0x9000 0x100 load address 0x1400\n'
                            ' .data.table\n   0x9004 0x10 path/table.o\n')
            self.assertEqual(list(update_cost.ranges(path)), [
                (128, 144, 'main.o .text.main'), (1028, 1044, 'table.o .data.table')])

    def test_sgold_gap(self):
        img = bytearray(b'\xff' * (0x7c0000 + 256))
        img[0xe0:0xe4] = b'STRT'
        img[0x7c00e0:0x7c00e4] = b'BODY'
        old = img.copy()
        old[0x60000] = old[-1] = 0
        cost = update_cost.measure(old, img)
        self.assertEqual((cost.blocks, cost.touched, cost.erased, cost.written), (2, 1, 1, 256))

    @unittest.skipUnless(CC, 'no arm-none-eabi-gcc')
    def test_abs32_pool_and_unsupported_reference(self):
        def compile_pool(first, saved, addend=0, marker=''):
            asm = ('.section .rodata.str1.1,"aMS",%progbits,1\n'
                   f'{marker}.asciz "{first}"\n.Lend: .asciz "second"\n'
                   f'.section .rodata.ptr,"a"\n.word .rodata.str1.1+{len(first) + 1 + addend}\n')
            with tempfile.TemporaryDirectory() as folder:
                obj = Path(folder) / 'test.o'
                subprocess.run([CC, '-x', 'assembler', '-c', '-', '-o', obj], input=asm,
                               text=True, check=True)
                o = layout.Object('-', 'test.o', obj.read_bytes())
            unique = {}
            o.rename(unique)
            pool, ptr = unique
            sections = {k: ('.text', 0, 32) for k in unique}
            named = layout.keys(sections, unique)
            saved[named[pool]] = (0, 32)
            _, _, entries = layout.references([o], sections, named, saved)
            data = o.body(o.names.index(pool))
            offset = int.from_bytes(o.body(o.names.index(ptr)), 'little')
            return entries, data, offset

        old, _, _ = compile_pool('long name', {}, marker='$d:\n')
        self.assertEqual(len(old), 2)
        saved, data, offset = compile_pool('new', old)
        self.assertEqual((offset, data[offset:]), (10, b'second\0'))
        skipped, data, offset = compile_pool('new', old, 1)
        self.assertEqual((skipped, offset, data[offset:]), ({}, 5, b'econd\0'))


class Order(unittest.TestCase):
    def test_what_changes_often_is_last(self):
        unique = {f'{n}~{i}': (lib, f'{n[6:]}.o', n, 1) for i, (lib, n) in enumerate([
            ('a.a', '.text.busy'), ('a.a', '.text.calm'), ('a.a', '.rodata.busy.str1.1'),
            ('b.a', '.rodata.table')])}
        unique['.rodata.busy.str1.1~2'] = ('a.a', 'busy.o', '.rodata.busy.str1.1', 1)
        sections = {'.text.busy~0': ('.text', 0, 40), '.text.calm~1': ('.text', 40, 40),
                    '.rodata.busy.str1.1~2': ('.text', 80, 9), '.rodata.table~3': ('.text', 96, 9000)}
        days = {'.text.busy~0': 9, '.rodata.busy.str1.1~2': 9}
        self.assertEqual(sorted(sections, key=layout.reading_order(sections, unique, days)),
                         ['.rodata.table~3', '.text.calm~1', '.text.busy~0',
                          '.rodata.busy.str1.1~2'])


class TextTail(unittest.TestCase):
    def test_reserved_tail(self):
        end = 0x20000
        area = layout.Area('.text', {'.text end': (end, 0)}, end)
        area.keep([(0, end - 0x800)])
        at, size = area.put(16, 4, 0)
        self.assertEqual(at, end - 0x800)
        self.assertLessEqual(at + size + layout.DETOURS, area.finish(0))


class Saved(unittest.TestCase):
    def test_check_and_save(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            build, made = root / 'build/one', {'.text a.a f.o .text.f': (0, 8)}
            (build / 'sdk/slots').mkdir(parents=True)
            (build / 'packages/layout').mkdir(parents=True)
            image, module = build / 'sdk/slots/layout.txt', build / 'packages/layout/big.txt'
            image.write_text(layout.render(made))
            module.write_text(layout.render(made))
            args = mock.Mock(builds=[build])

            def run(what):
                with mock.patch.object(layout, 'LAYOUTS', root / 'saved'), \
                        contextlib.redirect_stdout(io.StringIO()) as out:
                    return what(args), out.getvalue()

            status, said = run(layout.check)
            self.assertEqual(status, 1)
            self.assertIn('one: 2 places are not in sdk/layout', said)
            run(layout.save)
            self.assertEqual(run(layout.check), (0, 'one: every place is in sdk/layout\n'))
            module.write_text(layout.render(made | {'.text a.a g.o .text.g': (8, 8)}))
            self.assertIn('one: 1 places', run(layout.check)[1])
            image.write_text(layout.render({'.text a.a f.o .text.f': (16, 8)}))
            self.assertIn('one: 2 places', run(layout.check)[1])
            image.unlink()
            with self.assertRaises(layout.Error):
                layout.unsaved(build)


class Files(unittest.TestCase):
    def test_the_boot_area_does_not_follow_the_build_texts(self):
        """Their length changes with the version: unaligned, all in the area moved with them."""
        script = (ROOT / 'os/nuttx/boards/pmb887x/scripts/ld.script').read_text()
        self.assertRegex(script, r'\. = ALIGN\(0x800\);\s+INCLUDE layout-boot\.ld')

    def test_numbers_of_the_compiler_do_not_matter(self):
        unique = {'.bss.state.12~1': ('libx.a', 'a.o', '.bss.state.12', 1),
                  '.bss.state.14~2': ('libx.a', 'a.o', '.bss.state.14', 1),
                  '.text.f.isra.0~3': ('libapps.a', 'x.c.home.me.nuttx-fw89.apps.netutils.d_6.o',
                                       '.text.f.isra.0', 1)}
        sections = {s: ('.bss' if 'bss' in s else '.text', 0, 4) for s in unique}
        self.assertEqual(list(layout.keys(sections, unique).values()),
                         ['.bss libx.a a.o .bss.state', '.bss libx.a a.o .bss.state#2',
                          '.text libapps.a x.c.apps.netutils.d.o .text.f.isra'])


if __name__ == '__main__':
    unittest.main()
