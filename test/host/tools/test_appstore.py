# SPDX-License-Identifier: MIT
"""lib/appstore, the apps store (D111): installs, moves, relinks and uninstalls in a NOR area.

The modules of test/arm/elfload/modules and test/arm/appstore/modules are built with fw89pkg.py
against a small SDK whose "core" is test/arm/appstore/storerun.c. storerun.elf, under qemu-arm,
installs them into an area in a file and runs them where they lie: after installs, compaction
(moves) and a core update (relinks). storerun-host (ASan, UBSan) does the same without running,
with a power cut at every write of an operation: the area must mount afterwards with either the
old modules or the new ones, and the operation must then succeed. Skipped without
arm-none-eabi-gcc and qemu-arm.
"""
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
HARNESS = ROOT / 'test/arm/appstore'
MODULES = HARNESS / 'modules'
ELF_MODULES = ROOT / 'test/arm/elfload/modules'
FW89PKG = ROOT / 'tools/sdk/fw89pkg.py'
sys.path.insert(0, str(ROOT / 'tools/sdk'))
import elf32  # noqa: E402
LIBS = [ROOT / 'lib/appstore', ROOT / 'lib/elfload']
CORE = ['core_add', 'core_mul', 'core_take_app', 'core_value', 'memcpy', 'printf', 'puts',
        'snprintf', 'strlen', 'gone_in_v2']
HAVE_TOOLS = shutil.which('arm-none-eabi-gcc') and shutil.which('qemu-arm')


def run(*cmd, check=True, **kw):
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True,
                       errors='replace', **kw)
    if check and p.returncode:
        raise AssertionError(f'{cmd} failed ({p.returncode}):\n{p.stdout}\n{p.stderr}')
    return p


def modules(out):
    """(name, version, state) of every module in a list's output."""
    found = []
    for line in out.splitlines():
        if line.startswith('module '):
            w = line.split()
            state = line.split(' state ')[1].split(' bundle ')[0]
            found.append((w[1], w[2], state))
    return sorted(found)


@unittest.skipUnless(HAVE_TOOLS, 'needs arm-none-eabi-gcc and qemu-arm')
class AppStore(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix='appstore-'))
        cls.sdk = cls.tmp / 'sdk'
        cls.sdk.mkdir()
        (cls.sdk / 'sdk.json').write_text(
            '{"image": "test", "exports": "exports.txt", "include": ["%s"], "cflags": '
            '["-mcpu=arm926ej-s", "-marm", "-Os", "-ffunction-sections", "-fdata-sections", '
            '"-fno-common", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", '
            '"-Wall", "-Werror"]}' % (ROOT / 'sdk/include'))
        (cls.sdk / 'exports.txt').write_text('core 0.44\n' + '\n'.join(sorted(CORE)) + '\n')
        srcs = [HARNESS / 'storerun.c', ROOT / 'lib/appstore/src/emit.c'] + [
            lib / 'src' / f'{lib.name}.c' for lib in LIBS]
        incs = [f'-I{lib / "include"}' for lib in LIBS]
        cls.arm = cls.tmp / 'storerun.elf'
        run('arm-none-eabi-gcc', '-mcpu=arm926ej-s', '-marm', '-O1', '-g', '-std=c17', '-Wall',
            '-Wextra', '-Werror', *incs, '--specs=rdimon.specs', '-Wl,-Ttext-segment=0x100000',
            '-o', cls.arm, *srcs)
        cls.host = cls.tmp / 'storerun-host'
        san = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        run(os.environ.get('CC', 'cc'), '-std=c17', '-D_POSIX_C_SOURCE=200809L',
            '-DSTORERUN_HOST', '-g', '-O1', '-Wall', '-Wextra', '-Werror', *san, *incs,
            '-o', cls.host, *srcs)
        cls.mods = {}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def build(self, out, *sources, defines=(), opts=(), thumb=False):
        if out in self.mods:
            return self.mods[out]
        objs = []
        for src in sources:
            path = MODULES / src if (MODULES / src).exists() else ELF_MODULES / src
            obj = self.tmp / f'{out}-{Path(src).stem}.o'
            run(sys.executable, FW89PKG, 'cc', '--sdk', self.sdk, *defines, '-c', path, '-o', obj)
            objs.append(obj)
        elf = self.tmp / f'{out}.elf'
        run(sys.executable, FW89PKG, 'elf', '--sdk', self.sdk, '-o', elf, *opts,
            *(['--thumb'] if thumb else []), *objs)
        self.mods[out] = elf
        return elf

    def store(self, image, *args, host=False, cut=None, core=1, relink=False, readonly=None,
              head=None):
        opts = ['--core-id', str(core)] + (['--cut', str(cut)] if cut is not None else []) + (
            ['--relink'] if relink else []) + (
            ['--readonly', str(readonly)] if readonly is not None else []) + (
            ['--head', hex(head)] if head is not None else [])
        cmd = ([self.host] if host else ['qemu-arm', '-cpu', 'arm926', self.arm]) + opts + [image]
        script = Path(str(image) + '.cmds')
        script.write_text(' '.join(str(a) for a in args) + '\n')
        return run(*cmd, f'@{script}', check=False)

    def ok(self, image, *args, **kw):
        p = self.store(image, *args, **kw)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('mount 0', p.stdout)
        return p.stdout

    def image(self, name):
        path = self.tmp / f'{name}.img'
        path.unlink(missing_ok=True)
        return path

    # The modules.
    def relocs(self):
        return self.build('relocs', 'relocs.c', 'relocs_asm.S', thumb=True)

    def lib(self):
        return self.build('lib', 'lib.c')

    def user(self):
        return self.build('user', 'user.c', defines=['-DUSER_NEEDS="1.2"'], opts=['--lib', self.lib()])

    def test_install_and_run(self):
        img = self.image('run')
        out = self.ok(img, 'install', self.relocs(), ',', 'install', self.build('hot', 'hot.c'),
                      ',', 'run', 'relocs', 'first', ',', 'run', 'hotprog', 'a', 'b', ',', 'list')
        self.assertIn('install 0: relocs 1.0 installed', out)
        # Progress: every program and erase reports it, the bytes programmed are those expected,
        # and the steps come in order (check, room, link, write, finish).
        calls, erased, erases, done, total, steps = re.search(
            r'progress calls (\d+) erased (\d+) of (\d+) programmed (\d+) of (\d+) steps (\d+)\n',
            out).groups()
        self.assertNotIn('went back', out)
        self.assertGreater(int(calls), 1)
        self.assertEqual(erased, erases)
        self.assertEqual(done, total, out)
        self.assertEqual(steps, '01234')
        self.assertIn('value 42\nbss 1 data 5\nthumb 1101 1102\nt2a 105\nrel32 1041 pc24 42 '
                      'tail 58\nargs 2 first\nexit 3', out)
        self.assertIn('hot 62 calls 2\nexit 0', out)
        self.assertEqual(modules(out), [('hotprog', '1.0', 'ready'), ('relocs', '1.0', 'ready')])
        # Variables are mapped only while running, and start afresh each time.
        out = self.ok(img, 'run', 'relocs', 'again', ',', 'run', 'relocs', 'again')
        self.assertEqual(out.count('bss 1 data 5'), 2)
        self.assertEqual(out.count('unmap'), out.count('map data'))

    def test_waiting_then_linked(self):
        img = self.image('wait')
        out = self.store(img, 'install', self.user(), ',', 'list', ',', 'run', 'user').stdout
        self.assertIn('install 0: user installed, waiting for mylib', out)
        self.assertEqual(modules(out), [('user', '1.0', 'waiting mylib')])
        self.assertIn('open -8: user is waiting', out)
        out = self.ok(img, 'install', self.lib(), ',', 'list', ',', 'run', 'user')
        self.assertEqual(modules(out), [('mylib', '1.5', 'ready'), ('user', '1.0', 'ready')])
        self.assertIn('lib 42 1\nexit 0', out)
        # A library in use stays; its user can go, and then the library can.
        out = self.ok(img, 'uninstall', 'mylib', ',', 'uninstall', 'user', ',', 'uninstall',
                      'mylib', ',', 'list')
        self.assertIn('uninstall -16: mylib is a library other packages use', out)
        self.assertIn('uninstall 0: user uninstalled', out)
        self.assertIn('uninstall 0: mylib uninstalled', out)
        self.assertEqual(modules(out), [])

    def test_library_version(self):
        img = self.image('version')
        old = self.build('chain-old', 'chain.c', defines=['-DLIB="base"', '-DVER="0.9"',
                                                          '-DFN=base_fn'])
        new = self.build('chain-new', 'chain.c', defines=['-DLIB="base"', '-DVER="1.1"',
                                                          '-DFN=base_fn'])
        top = self.build('chain-top', 'chain.c', defines=[
            '-DLIB="top"', '-DVER="1.0"', '-DFN=top_fn', '-DNEEDS="base"', '-DNEEDS_FN=base_fn'],
            opts=['--lib', new])
        out = self.ok(img, 'install', old, ',', 'install', top, ',', 'list')
        self.assertEqual(modules(out), [('base', '0.9', 'ready'), ('top', '1.0', 'waiting base')])
        out = self.ok(img, 'install', new, ',', 'list')
        self.assertEqual(modules(out), [('base', '1.1', 'ready'), ('top', '1.0', 'ready')])

    def test_circular_refused(self):
        img = self.image('loop')
        a1 = self.build('loop-a1', 'chain.c', defines=['-DLIB="loopa"', '-DVER="1.0"',
                                                       '-DFN=loopa_fn'])
        b = self.build('loop-b', 'chain.c', defines=['-DLIB="loopb"', '-DVER="1.0"', '-DFN=loopb_fn',
                                                     '-DNEEDS="loopa"', '-DNEEDS_FN=loopa_fn'],
                       opts=['--lib', a1])
        a2 = self.build('loop-a2', 'chain.c', defines=['-DLIB="loopa"', '-DVER="2.0"',
                                                       '-DFN=loopa_fn', '-DNEEDS="loopb"',
                                                       '-DNEEDS_FN=loopb_fn'], opts=['--lib', b])
        out = self.ok(img, 'install', a1, ',', 'install', b, ',', 'install', a2, ',', 'list')
        self.assertRegex(out, r'install -\d+: loopa and loopb need each other')
        self.assertEqual(modules(out), [('loopa', '1.0', 'ready'), ('loopb', '1.0', 'ready')])

    def test_core_update_relinks(self):
        img = self.image('core')
        self.ok(img, 'install', self.relocs(), ',', 'install', self.lib(), ',', 'install',
                self.user())
        out = self.ok(img, 'list', core=2)
        self.assertEqual(modules(out), [('mylib', '1.5', 'stale'), ('relocs', '1.0', 'stale'),
                                        ('user', '1.0', 'stale')])
        out = self.ok(img, 'list', ',', 'run', 'relocs', ',', 'run', 'user', core=2, relink=True)
        self.assertEqual(modules(out), [('mylib', '1.5', 'ready'), ('relocs', '1.0', 'ready'),
                                        ('user', '1.0', 'ready')])
        self.assertIn('value 43', out)  # core_value moved to the new core's
        self.assertIn('add 5', out)
        self.assertIn('lib 42 1', out)
        # And back, from the relinked copies.
        out = self.ok(img, 'run', 'relocs', core=1, relink=True)
        self.assertIn('value 42', out)

    def test_import_gone_needs_rebuild(self):
        img = self.image('gone')
        self.ok(img, 'install', self.build('gone', 'gone.c'), ',', 'install', self.lib(),
                host=True)
        out = self.ok(img, 'list', host=True, core=2, relink=True)
        self.assertEqual(modules(out), [('gone', '1.0', 'needs rebuild gone_in_v2'),
                                        ('mylib', '1.5', 'ready')])

    def test_compaction_moves(self):
        img = self.image('compact')
        pads = [self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
                for i in range(6)]
        args = []
        for p in pads:
            args += ['install', p, ',']
        out = self.ok(img, *args, 'space')
        self.assertEqual(out.count(' installed'), 6, out)
        # Each takes one 64 KiB block. Every other one goes: the free space is in pieces, none
        # big enough for the big one, which takes three: pad1 has to move.
        big = self.build('big', 'pad.c', defines=['-DNAME="big"', '-DPAD=150000'])
        out = self.ok(img, 'uninstall', 'pad0', ',', 'uninstall', 'pad2', ',', 'uninstall', 'pad4',
                      ',', 'install', big, ',', 'list', ',', 'run', 'pad1', ',', 'run', 'pad3',
                      ',', 'run', 'pad5', ',', 'run', 'big')
        self.assertIn('install 0: big 1.0 installed', out)
        for name in ('pad1', 'pad3', 'pad5', 'big'):
            self.assertIn(f'{name} {name[0]} 3 0', out)
        self.assertEqual(modules(out), [('big', '1.0', 'ready'), ('pad1', '1.0', 'ready'),
                                        ('pad3', '1.0', 'ready'), ('pad5', '1.0', 'ready')])
        # Too big for the area at all.
        huge = self.build('huge', 'pad.c', defines=['-DNAME="huge"', '-DPAD=300000'])
        out = self.ok(img, 'install', huge)
        self.assertIn('install -28: huge doesn\'t fit', out)

    def test_bundle_rules_and_files(self):
        img = self.image('bundle')
        textlib = self.build('textlib', 'textlib.c')
        app1 = self.build('app1', 'bundled.c', defines=['-DNAME="app1"'], opts=['--lib', textlib])
        app2 = self.build('app2', 'bundled.c', defines=['-DNAME="app2"'], opts=['--lib', textlib])
        motd = self.tmp / 'motd.txt'
        motd.write_text('hello from the bundle\n')
        out = self.ok(img, 'install', textlib, 'one', ',', 'install', app1, 'one', ',', 'res',
                      'one', f'motd.txt={motd}', ',', 'install', app2, 'two', ',', 'run', 'app1',
                      ',', 'list')
        self.assertIn('app1 42', out)
        self.assertIn('file motd.txt 22 hello from the bundle', out)
        # app2 (another bundle) still uses textlib: it stays with app1 gone, and so do the files
        # of its bundle, until nothing of the bundle is left.
        out = self.ok(img, 'uninstall', 'app1', ',', 'list')
        self.assertEqual(modules(out), [('app2', '1.0', 'ready'), ('one', '1', 'ready'),
                                        ('textlib', '1.0', 'ready')])
        out = self.ok(img, 'uninstall', 'app2', ',', 'uninstall', 'textlib', ',', 'list')
        self.assertEqual(modules(out), [])

    def test_reemit(self):
        """/app's files (D111): a record gives back its .elf, a bundle its .pkg89. Their regions'
        bytes, manifest, imports and exports are the original's byte for byte; they install
        anywhere and run as the original; and what they install gives back the same files."""
        img = self.image('emit')
        textlib = self.build('textlib', 'textlib.c')
        app1 = self.build('app1', 'bundled.c', defines=['-DNAME="app1"'], opts=['--lib', textlib])
        motd = self.tmp / 'emit-motd.txt'
        motd.write_text('hello from the bundle\n')
        hot = self.build('hot', 'hot.c')
        out = self.ok(img, 'install', self.relocs(), ',', 'install', hot, ',', 'install', textlib,
                      'app1', ',', 'install', app1, 'app1', ',', 'res', 'app1', f'motd.txt={motd}',
                      ',', 'emit', 'relocs', self.tmp / 'e-relocs.elf', ',', 'emit', 'hotprog',
                      self.tmp / 'e-hot.elf', ',', 'emit', 'app1', self.tmp / 'e-app1.pkg89',
                      ',', 'emit', 'textlib', self.tmp / 'e-textlib.elf', host=True)
        self.assertIn('emit 0: relocs elf', out)
        self.assertIn('emit 0: app1 pkg89', out)
        self.assertIn('emit 0: textlib elf', out)
        for orig, again in ((self.relocs(), 'e-relocs.elf'), (hot, 'e-hot.elf'),
                            (textlib, 'e-textlib.elf')):
            self.same_module(orig.read_bytes(), (self.tmp / again).read_bytes())
        with zipfile.ZipFile(self.tmp / 'e-app1.pkg89') as z:
            self.assertEqual(z.testzip(), None)
            self.assertEqual(z.namelist(), ['manifest', 'textlib.elf', 'app1.elf',
                                            'share/motd.txt'])
            self.assertEqual(z.read('manifest').decode(), 'fw89-package=1\nname=app1\nversion=1.0'
                             '\nelf=textlib.elf\nelf=app1.elf\nres=motd.txt\n')
            self.assertEqual(z.read('share/motd.txt'), motd.read_bytes())
            self.same_module(app1.read_bytes(), z.read('app1.elf'))
            self.same_module(textlib.read_bytes(), z.read('textlib.elf'))
            (self.tmp / 'e-app1.elf').write_bytes(z.read('app1.elf'))
            (self.tmp / 'e-textlib-pkg.elf').write_bytes(z.read('textlib.elf'))
        # Into another area, at other places (a pad first): they run as the originals did.
        img2 = self.image('emit2')
        pad = self.build('pad1', 'pad.c', defines=['-DNAME="pad1"', '-DPAD=56000'])
        out = self.ok(img2, 'install', pad, ',', 'install', self.tmp / 'e-relocs.elf', ',',
                      'install', self.tmp / 'e-hot.elf', ',', 'install',
                      self.tmp / 'e-textlib-pkg.elf', 'app1', ',', 'install',
                      self.tmp / 'e-app1.elf', 'app1', ',', 'res', 'app1', f'motd.txt={motd}',
                      ',', 'run', 'relocs', 'first', ',', 'run', 'hotprog', 'a', 'b', ',', 'run',
                      'app1', ',', 'emit', 'relocs', self.tmp / 'f-relocs.elf', ',', 'emit',
                      'app1', self.tmp / 'f-app1.pkg89')
        self.assertIn('value 42\nbss 1 data 5\nthumb 1101 1102\nt2a 105\nrel32 1041 pc24 42 '
                      'tail 58\nargs 2 first\nexit 3', out)
        self.assertIn('hot 62 calls 2\nexit 0', out)
        self.assertIn('app1 42', out)
        self.assertEqual((self.tmp / 'f-relocs.elf').read_bytes(),
                         (self.tmp / 'e-relocs.elf').read_bytes())
        self.assertEqual((self.tmp / 'f-app1.pkg89').read_bytes(),
                         (self.tmp / 'e-app1.pkg89').read_bytes())

    @staticmethod
    def regions(elf):
        """The bytes of the three regions as lib/elfload lays them out, before relocation, and
        each section's (region, offset)."""
        out, at = [bytearray(), bytearray(), bytearray()], {}
        for s in elf.sections:
            if not s.alloc or s.name.startswith('.fw89.') and not s.name.startswith('.fw89.hot'):
                continue
            r = 1 if s.name == '.fw89.hot' or s.name.startswith('.fw89.hot.') else (
                2 if s.flags & 1 or s.type == 8 else 0)
            a = max(s.align, 1)
            out[r] += bytes(-len(out[r]) % a)
            at[s.index] = (r, len(out[r]))
            out[r] += bytes(s.size) if s.type == 8 else s.data
        return [bytes(b) for b in out], at

    def same_module(self, orig, again):
        a, b = elf32.Elf(orig), elf32.Elf(again)
        (ra, at_a), (rb, at_b) = self.regions(a), self.regions(b)
        ra[0] += bytes(-len(ra[0]) % 4)
        for r in range(3):
            # The data region's zeros at its end are .bss in either.
            self.assertEqual(ra[r], rb[r], f'region {r}')
        for name in ('.fw89.manifest', '.fw89.imports', '.fw89.exports'):
            sa, sb = a.section(name), b.section(name)
            self.assertEqual(sa.data if sa else b'', sb.data if sb else b'', name)

        def placed(elf, at):
            return sorted((n, at[s.shndx][0], at[s.shndx][1] + s.value)
                          for n, s in elf.globals().items() if s.shndx in at)
        self.assertEqual([g for g in placed(a, at_a) if g[0] in b.globals()], placed(b, at_b))
        self.assertEqual(a.undefined(), b.undefined())
        count = sum(len(v) for v in a.relocations().values())
        self.assertEqual(count, sum(len(v) for v in b.relocations().values()))

    def test_power_cut_at_every_write(self):
        """Each operation cut at each of its writes: mounts, old or new, and then succeeds."""
        base = self.image('cut-base')
        textlib = self.build('textlib', 'textlib.c')
        lib = self.lib()
        user = self.user()
        pads = [self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
                for i in range(6)]
        big = self.build('big', 'pad.c', defines=['-DNAME="big"', '-DPAD=150000'])
        self.ok(base, 'install', user, ',', 'install', textlib, ',', 'install', pads[0], ',',
                'install', pads[1], ',', 'install', pads[2], ',', 'install', pads[3], host=True)
        ops = [
            ('install', ['install', lib]),  # links the waiting user too
            ('uninstall', ['uninstall', 'pad1']),
            ('compaction', ['uninstall', 'pad0', ',', 'uninstall', 'pad2', ',', 'install', big]),
            ('relink', ['list']),
        ]
        work = self.tmp / 'cut.img'
        for what, args in ops:
            kw = {'core': 2, 'relink': True} if what == 'relink' else {}
            shutil.copyfile(base, work)
            before = modules(self.ok(work, 'list', host=True))
            p = self.store(work, *args, ',', 'list', host=True, **kw)
            self.assertEqual(p.returncode, 0, p.stdout)
            after = modules(p.stdout)
            total = int(p.stdout.split('writes ')[-1])
            self.assertGreater(total, 0, what)
            for cut in range(total):
                shutil.copyfile(base, work)
                p = self.store(work, *args, host=True, cut=cut, **kw)
                self.assertEqual(p.returncode, 77, f'{what} cut {cut}: {p.stdout}{p.stderr}')
                p = self.store(work, 'list', host=True)
                self.assertEqual(p.returncode, 0, f'{what} cut {cut}: {p.stdout}{p.stderr}')
                now = modules(p.stdout)
                # Every module is the old one or the new one (one operation may take several).
                names = {n for n, _, _ in before + after}
                for n, v, _ in now:
                    self.assertIn(n, names, f'{what} cut {cut}: {now}')
                    self.assertIn(v, {v2 for n2, v2, _ in before + after if n2 == n})
                # Done again, the operation ends where it would have.
                p = self.store(work, *args, ',', 'list', host=True, **kw)
                self.assertEqual(p.returncode, 0, f'{what} cut {cut} redo: {p.stdout}{p.stderr}')
                redo = [m for m in modules(p.stdout)]
                self.assertEqual([(n, v) for n, v, _ in redo], [(n, v) for n, v, _ in after],
                                 f'{what} cut {cut}: {redo} != {after}')

    def test_readonly_span(self):
        """A span the flasher filled: run in place, copies elsewhere, tombstones for removals."""
        img = self.image('ro')
        self.ok(img, 'install', self.relocs(), ',', 'install', self.lib(), ',', 'install',
                self.user(), ',', 'list')
        # The flasher's image has everything in span 0 (the first 256 KiB).
        out = self.ok(img, 'list', readonly=0)
        self.assertTrue(all(int(line.split(' at ')[1].split()[0], 16) < 0x40000
                            for line in out.splitlines() if line.startswith('module ')), out)
        out = self.ok(img, 'run', 'user', ',', 'space', readonly=0)
        self.assertIn('lib 42 1', out)
        self.assertIn('space 131072 of 393216', out)
        # Uninstalled: a tombstone in span 1, and it stays gone at the next start.
        out = self.ok(img, 'uninstall', 'relocs', ',', 'list', readonly=0)
        self.assertIn('uninstall 0: relocs uninstalled', out)
        out = self.ok(img, 'list', ',', 'space', readonly=0)
        self.assertEqual(modules(out), [('mylib', '1.5', 'ready'), ('user', '1.0', 'ready')])
        self.assertIn('space 126976 of 393216', out)
        # Installed again: the new copy wins over the tombstone, which goes.
        out = self.ok(img, 'install', self.relocs(), ',', 'run', 'relocs', ',', 'space',
                      readonly=0)
        self.assertIn('value 42', out)
        out = self.ok(img, 'uninstall', 'relocs', ',', 'list', readonly=0)
        self.assertEqual(modules(out), [('mylib', '1.5', 'ready'), ('user', '1.0', 'ready')])
        out = self.ok(img, 'list', readonly=0)
        self.assertEqual(modules(out), [('mylib', '1.5', 'ready'), ('user', '1.0', 'ready')])
        # A core update relinks the read-only modules into span 1.
        out = self.ok(img, 'list', ',', 'run', 'user', core=2, relink=True, readonly=0)
        self.assertEqual(modules(out), [('mylib', '1.5', 'ready'), ('user', '1.0', 'ready')])
        self.assertTrue(all(int(line.split(' at ')[1].split()[0], 16) >= 0x40000
                            for line in out.splitlines() if line.startswith('module ')), out)
        self.assertIn('lib 42 1', out)
        # Every cut of an uninstall that needs a tombstone leaves the module there or gone.
        base = self.image('ro-base')
        self.ok(base, 'install', self.relocs(), ',', 'install', self.lib(), host=True)
        work = self.tmp / 'ro-cut.img'
        shutil.copyfile(base, work)
        total = int(self.ok(work, 'uninstall', 'relocs', host=True, readonly=0).split(
            'writes ')[-1])
        self.assertGreater(total, 0)
        for cut in range(total):
            shutil.copyfile(base, work)
            p = self.store(work, 'uninstall', 'relocs', host=True, readonly=0, cut=cut)
            self.assertEqual(p.returncode, 77, p.stdout)
            out = self.ok(work, 'uninstall', 'relocs', ',', 'list', host=True, readonly=0)
            self.assertEqual(modules(out), [('mylib', '1.5', 'ready')], f'cut {cut}: {out}')
            out = self.ok(work, 'list', host=True, readonly=0)
            self.assertEqual(modules(out), [('mylib', '1.5', 'ready')], f'cut {cut}: {out}')

    def test_image_takes_the_head(self):
        """A larger image takes the area's first block (EL71, image_into_apps): a record it cuts
        is gone, the records past it stay and run, and the cut record's pages past the head are
        reused. The image's bytes over the old head are not the store's."""
        img = self.image('head')
        big = self.tmp / 'big.bin'
        big.write_bytes(bytes(range(256)) * 320)  # 80 KiB: from the area's start past 0x10000
        out = self.ok(img, 'res', 'big', f'data={big}', ',', 'install', self.relocs(), ',',
                      'install', self.lib(), ',', 'install', self.user(), ',', 'list')
        at = {line.split()[1]: int(line.split(' at ')[1].split()[0], 16)
              for line in out.splitlines() if line.startswith('module ')}
        head = 0x10000
        self.assertEqual(at['big'], 0, out)
        self.assertTrue(all(a >= head for n, a in at.items() if n != 'big'), out)
        data = bytearray(img.read_bytes())
        rnd = random.Random(8)
        data[:head] = bytes(rnd.randrange(256) for _ in range(head))
        img.write_bytes(bytes(data))
        out = self.ok(img, 'list', ',', 'run', 'user', ',', 'run', 'relocs', head=head)
        self.assertEqual(modules(out), [('mylib', '1.5', 'ready'), ('relocs', '1.0', 'ready'),
                                        ('user', '1.0', 'ready')], out)
        self.assertIn('lib 42 1', out)
        self.assertIn('value 42', out)
        self.assertNotIn('error', out)
        # The cut record's tail, past the head, is erased and used again.
        out = self.ok(img, 'res', 'big', f'data={big}', ',', 'list', ',', 'space', head=head)
        self.assertIn('res 0', out)
        out = self.ok(img, 'list', head=head)
        self.assertEqual(len(modules(out)), 4, out)
        self.assertTrue(all(int(line.split(' at ')[1].split()[0], 16) >= head
                            for line in out.splitlines() if line.startswith('module ')), out)

    def test_damaged_area(self):
        """Random damage: the store mounts without crashing and keeps what is intact."""
        img = self.image('damage')
        self.ok(img, 'install', self.lib(), ',', 'install', self.user(), ',', 'install',
                self.relocs(), host=True)
        clean = img.read_bytes()
        rnd = random.Random(89)
        for i in range(60):
            data = bytearray(clean)
            for _ in range(rnd.randint(1, 8)):
                at = rnd.randrange(0, 0x30000)
                data[at] = rnd.randrange(256) & data[at]
            img.write_bytes(bytes(data))
            p = self.store(img, 'list', host=True)
            self.assertIn(p.returncode, (0, 1), p.stdout + p.stderr)
            self.assertNotIn('runtime error', p.stderr)
            self.assertNotIn('AddressSanitizer', p.stderr)


if __name__ == '__main__':
    unittest.main()
