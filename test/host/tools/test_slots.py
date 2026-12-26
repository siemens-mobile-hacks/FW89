# SPDX-License-Identifier: MIT
"""tools/sdk/slots.py: a small image linked with its exports in their slots, then changed as a
firmware update would change it: the addresses packages link to must not move."""
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/sdk'))
import slots  # noqa: E402

CC = shutil.which('arm-none-eabi-gcc')
QEMU = shutil.which('qemu-arm')

SCRIPT = '''
MEMORY { flash (rx) : ORIGIN = 0x10000, LENGTH = 1M
         sdram (rwx) : ORIGIN = 0x200000, LENGTH = 1M }
ENTRY(_start)
SECTIONS {
  .text : {
    *libcore.a:boot.o(.text .text.*)
    . = 0x1000;
    INCLUDE slots-flash.ld
    EXCLUDE_FILE(*libcore.a:fast.o) *(.text .text.*)
    *(.rodata .rodata.*)
  } > flash
  .sdram_text : {
    INCLUDE slots-sdram.ld
    *libcore.a:fast.o(.text .text.*)
  } > sdram
  .data : { *(.data .data.*) *(.bss .bss.*) } > sdram
}
'''

# Calls every export through its slot, as a package does, and exits with the number of the first
# wrong answer.
MAIN = '''
#define SLOT(ret, f) extern ret slot_##f(int) __asm__("fw89_slot_" #f)
SLOT(int, small); SLOT(int, big); SLOT(int, booted); SLOT(int, fast); SLOT(int, helper);
%(standins)s
int main_(void) {
	if (slot_small(1) != %(small)d) return 1;
	if (slot_big(1) != 1002) return 2;
	if (slot_booted(1) != 1003) return 3;
	if (slot_fast(1) != 1004) return 4;
	if (slot_helper(1) != %(helper)d) return 5;
	return 0;
}
__attribute__((naked, target("arm"))) void _start(void) {
	__asm__("bl main_\\n mov r7, #1\\n svc 0");
}
'''


def body(lines):
    """A function body of about 8 LINES bytes that returns its argument unchanged."""
    return ''.join(f'__asm__ volatile("add %0, #{i % 200 + 1}\\n sub %0, #{i % 200 + 1}" : "+l"(x));'
                   for i in range(lines))


@unittest.skipUnless(CC, 'no arm-none-eabi-gcc')
class Link(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix='slots-'))
        self.addCleanup(shutil.rmtree, self.tmp)
        self.slots = self.tmp / 'slots.txt'
        self.names = ['small', 'big', 'booted', 'fast', 'helper']

    def link(self, small=1, small_flags='-mthumb', small_ret=1001, helper=True, fast=1,
             shift=0, ok=True):
        """Links the image; {name: slot address}."""
        d = Path(tempfile.mkdtemp(dir=self.tmp))
        def compile_(name, text, *flags):
            (d / f'{name}.c').write_text(text)
            subprocess.run([CC, '-c', '-mcpu=arm926ej-s', '-Os', '-ffunction-sections', '-fno-common',
                            *(flags or ['-mthumb']), d / f'{name}.c', '-o', d / f'{name}.o'],
                           check=True)
            return d / f'{name}.o'
        filler = ''.join(f'int filler{i}(int x) {{ {body(9)} return x + {i}; }}\n'
                         for i in range(shift))
        objs = [
            compile_('boot', 'int booted(int x) { return x + 1002; }'),
            compile_('small', f'int small(int x) {{ {body(small)} return x + {small_ret - 1}; }}',
                     small_flags),
            compile_('big', f'int big(int x) {{ {body(150)} return x + 1001; }}\n{filler}'),
            compile_('fast', f'int fast(int x) {{ {body(fast)} return x + 1003; }}', '-marm'),
            compile_('standins', '\n'.join(f'void {n}(void) {{}}' for n in slots.STANDINS)),
        ]
        if helper:
            objs.append(compile_('helper', 'int helper(int x) { return x + 1004; }'))
        lib = d / 'libcore.a'
        subprocess.run(['arm-none-eabi-ar', 'rcs', lib, *objs], check=True)
        refs = [*slots.STANDINS]
        main = compile_('main', MAIN % {
            'small': small_ret, 'helper': 1005 if helper else -38,
            'standins': '\n'.join(f'extern char s_{n} __asm__("fw89_slot_{n}");' for n in refs) +
            '\nconst void *const table[] = {' + ', '.join(f'&s_{n}' for n in refs) + '};'})
        (d / 'image.ld').write_text(SCRIPT)
        (d / 'names.txt').write_text('core 1.0\n' + '\n'.join(
            n for n in self.names if helper or n != 'helper') + '\n')
        elf = d / 'image.elf'
        p = subprocess.run(
            [sys.executable, ROOT / 'tools/sdk/slots.py', '--slots', self.slots, 'link',
             '--out', d / 'out', '--ldscript', d / 'image.ld', '--names', d / 'names.txt', '--',
             CC, '-nostdlib', '-mcpu=arm926ej-s', f'-T{d / "image.ld"}', main, '-o', elf, lib,
             '-lgcc'], capture_output=True, text=True)
        self.assertEqual(p.returncode == 0, ok, p.stderr)
        self.out, self.stderr = d / 'out', p.stderr
        if not ok:
            return None
        if QEMU:
            self.assertEqual(subprocess.run([QEMU, elf]).returncode, 0)
        self.placed = json.loads((d / 'out/slots.json').read_text())
        return slots.image_symbols(elf, {slots.PREFIX + n for n in [*self.names, *refs]})

    def assign(self, *more):
        subprocess.run([sys.executable, ROOT / 'tools/sdk/slots.py', '--slots', self.slots,
                        'assign', *more, self.out / 'slots.json'], check=True, capture_output=True)

    def released(self, **kw):
        first = self.link(**kw)
        self.assertIn('new exports', self.stderr)
        self.assign()
        self.assertEqual(self.link(**kw), first)
        self.assertEqual(self.stderr, '')
        return first

    def how(self, name):
        return self.placed[name]['slot']

    def test_first_layout(self):
        syms = self.released()
        self.assertEqual({n: self.how(n) for n in self.names},
                         {'small': 'body', 'big': 'jump', 'booted': 'jump', 'fast': 'body',
                          'helper': 'body'})
        self.assertEqual(syms['fw89_slot_fast'], 0x200000)
        self.assertEqual(syms['fw89_slot_small'] & 1, 1)

    def test_an_update_moves_no_slot(self):
        first = self.released()
        self.assertEqual(self.link(shift=40, small=4, small_ret=1234), first)
        self.assertEqual(self.how('small'), 'body')

    def test_outgrown(self):
        first = self.released()
        self.assertEqual(self.link(small=40, fast=40), first)
        self.assertEqual((self.how('small'), self.how('fast')), ('jump', 'jump'))
        # Recorded, both get larger slots, and no other moves.
        before = self.slots.read_text()
        self.assign()
        second = self.link(small=40, fast=40)
        # The one SDRAM slot grows where it is.
        self.assertEqual({n for n in first if first[n] != second[n]}, {'fw89_slot_small'})
        self.assertEqual((self.how('small'), self.how('fast')), ('body', 'body'))
        self.slots.write_text(before)
        # Smaller again: back in its slot.
        self.assertEqual(self.link(), first)
        self.assertEqual(self.how('small'), 'body')

    def test_another_instruction_set(self):
        first = self.released()
        self.assertEqual(self.link(small_flags='-marm'), first)
        self.assertEqual(self.how('small'), 'jump')

    def test_a_removed_function_answers_enosys(self):
        first = self.released()
        self.assertEqual(self.link(helper=False), first)

    def test_a_new_function_comes_after_the_others(self):
        first = self.released()
        before = self.slots.read_text().splitlines()
        text = json.loads((self.out / 'slots.json').read_text())
        text['later'] = {'area': 'flash', 'mode': 'thumb', 'size': 20}
        (self.out / 'slots.json').write_text(json.dumps(text))
        self.assign()
        after = self.slots.read_text().splitlines()
        self.assertEqual([x for x in after if not x.startswith('#')][:-1],
                         [x for x in before if not x.startswith('#')])
        self.assertTrue(after[-1].startswith('later flash '))
        self.assertEqual(self.link(), first)

    def test_a_change_by_hand_is_refused(self):
        self.released()
        text = self.slots.read_text()
        self.slots.write_text(text.replace(' thumb', ' arm', 1))
        self.link(ok=False)
        self.assertIn('changed by hand', self.stderr)


class Layout(unittest.TestCase):
    def test_sizes(self):
        def one(size, area='flash', mode='thumb', **kw):
            return {'area': area, 'mode': mode, 'size': size, **kw}
        s = slots.add({}, {'a': [one(46), one(50)], 'b': [one(400)], 'c': [one(513)],
                           'd': [one(20), one(20, mode='arm')], 'e': [one(30, 'sdram', 'arm')],
                           'f': [one(90, 'other', near='sdram')]})
        self.assertEqual(s['a'], {'area': 'flash', 'offset': 0, 'size': 96, 'mode': 'thumb'})
        self.assertEqual(s['b'], {'area': 'flash', 'offset': 96, 'size': 608, 'mode': 'thumb'})
        for name in 'cd':
            self.assertEqual((s[name]['size'], s[name]['mode']), (8, 'arm'))
        self.assertEqual((s['e']['area'], s['e']['offset']), ('sdram', 0))
        self.assertEqual((s['f']['area'], s['f']['size']), ('sdram', 8))
        self.assertEqual(slots.parse(slots.render(s)), s)


if __name__ == '__main__':
    unittest.main()
