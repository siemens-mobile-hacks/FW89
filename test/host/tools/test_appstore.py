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
import zlib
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
# storerun.elf under qemu-arm. Its store arena (the area's flash, the windows) is at a fixed place
# below the code.
ARM_FLAGS = ['-mcpu=arm926ej-s', '-marm', '-O1', '-g', '-std=c17', '-D_POSIX_C_SOURCE=200809L',
             '-Wall', '-Wextra', '-Werror', '--specs=rdimon.specs', '-Wl,-Ttext-segment=0x200000',
             '-Wl,--section-start=.store_arena=0x100000']


def run(*cmd, check=True, **kw):
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True,
                       errors='replace', **kw)
    if check and p.returncode:
        raise AssertionError(f'{cmd} failed ({p.returncode}):\n{p.stdout}\n{p.stderr}')
    return p


# --- A module linked as lib/elfload links it (no veneers: everything within reach) -------------

R_NONE, R_PC24, R_ABS32, R_REL32, R_THM_CALL, R_CALL, R_JUMP24, R_TARGET1, R_V4BX = (
    0, 1, 2, 3, 10, 28, 29, 38, 40)
BRANCH = {R_PC24, R_CALL, R_JUMP24}
PCREL = BRANCH | {R_REL32, R_THM_CALL}
STT_SECTION, STT_FUNC, SHN_ABS = 3, 2, 0xFFF1
M32 = 0xFFFFFFFF


def sx(v, bits):
    m = 1 << (bits - 1)
    return ((v & ((1 << bits) - 1)) ^ m) - m


def addend(t, w):
    """The addend in an unrelocated word (elfload's addend_of)."""
    if t in BRANCH:
        a = sx(w & 0xFFFFFF, 24) * 4
        return a | (w >> 23 & 2) if w >> 25 == 0x7D else a
    if t == R_THM_CALL:
        return sx((w & 0x7FF) << 12 | (w >> 16 & 0x7FF) << 1, 23)
    return sx(w, 32)


def apply(t, w, P, S, A, thumb):
    """The word relocation T makes of W at P for S (elfload_apply without a veneer)."""
    if t in (R_ABS32, R_TARGET1):
        return (S + A) & M32
    if t == R_REL32:
        return (S + A - P) & M32
    if t in BRANCH:
        blx, bl = w >> 25 == 0x7D, w & 0xFF000000 == 0xEB000000
        v = (S & ~1) + A - P
        assert -(1 << 25) <= v < 1 << 25, f'a branch at {P:#x} out of reach'
        if thumb:
            assert t != R_JUMP24 and (bl or blx), f'B to Thumb code at {P:#x}'
            return 0xFA000000 | (v & 2) << 23 | (v >> 2 & 0xFFFFFF)
        return ((0xEB000000 if blx else w) & 0xFF000000) | (v >> 2 & 0xFFFFFF)
    if t == R_THM_CALL:
        v = (S & ~1) + A - ((P & ~3) if not thumb else P)
        assert -(1 << 22) <= v < 1 << 22, f'a Thumb call at {P:#x} out of reach'
        lo = (0xF800 if thumb else 0xE800) | (v >> 1 & 0x7FF)
        return (0xF000 | (v >> 12 & 0x7FF)) | lo << 16
    return w


def sites(elf, at):
    """{(region, offset): (type, symbol)} of a module's relocations in its regions."""
    out = {}
    for sec, rels in elf.relocations().items():
        if sec not in at:
            continue
        r, base = at[sec]
        for off, t, sym in rels:
            assert (r, base + off) not in out, f'two relocations at {r}:{base + off:#x}'
            out[r, base + off] = t, sym
    return out


def link(elf, regions, at, bases):
    """The regions linked at BASES (code, hot, data, imports: each import's 8 bytes there)."""
    out = [bytearray(b) for b in regions]
    imports = {n: bases[3] + 8 * i for i, n in enumerate(elf.undefined())}
    for (r, o), (t, sym) in sites(elf, at).items():
        if t in (R_NONE, R_V4BX):
            continue
        if not sym.defined:
            S, thumb = imports[sym.name], False
        else:
            S = (bases[at[sym.shndx][0]] + at[sym.shndx][1] if sym.shndx in at else 0) + sym.value
            thumb = sym.type == STT_FUNC and bool(S & 1)
        w = int.from_bytes(out[r][o:o + 4], 'little')
        w = apply(t, w, bases[r] + o, S & M32, addend(t, w), thumb)
        out[r][o:o + 4] = w.to_bytes(4, 'little')
    return [bytes(b) for b in out]


# Two placements: the second moves the code against the variables (each branch between regions
# and each pointer then changes).
PLACES = ((0x01000000, 0x01300000, 0x01380000, 0x00F00000),
          (0x01040000, 0x01310000, 0x013C0000, 0x00F10000))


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
        # These fixtures emulate the 0.44 core, independently of the development SDK.
        headers = cls.sdk / 'include'
        shutil.copytree(ROOT / 'sdk/include', headers)
        version = headers / 'fw89/version.h'
        version.write_text('#define FW89_SDK_VERSION_MAJOR 0\n#define FW89_SDK_VERSION_MINOR 44\n')
        # The fixture core only passes fw89_app_definition. Pin its ABI string so
        # production SDK growth cannot move filler modules across erase boundaries.
        (headers / 'fw89/abi.h').write_text(
            '#define FW89_STR_(x) #x\n#define FW89_STR(x) FW89_STR_(x)\n'
            '#define FW89_ABI_STRUCTS "fw89_app_definition:1"\n')
        (cls.sdk / 'sdk.json').write_text(
            '{"image": "test", "exports": "exports.txt", "include": ["%s"], "cflags": '
            '["-mcpu=arm926ej-s", "-marm", "-Os", "-ffunction-sections", "-fdata-sections", '
            '"-fno-common", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", '
            '"-Wall", "-Werror"]}' % headers)
        (cls.sdk / 'exports.txt').write_text('core 0.44\n' + '\n'.join(sorted(CORE)) + '\n')
        srcs = [HARNESS / 'storerun.c', ROOT / 'lib/appstore/src/emit.c',
                ROOT / 'lib/appstore/src/release.c',
                ROOT / 'lib/appstore/src/relocs.c'] + [
            lib / 'src' / f'{lib.name}.c' for lib in LIBS]
        incs = [f'-I{lib / "include"}' for lib in LIBS]
        cls.arm = cls.tmp / 'storerun.elf'
        run('arm-none-eabi-gcc', *ARM_FLAGS, *incs, '-o', cls.arm, *srcs)
        cls.host = cls.tmp / 'storerun-host'
        san = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        run(os.environ.get('CC', 'cc'), '-std=c17', '-D_POSIX_C_SOURCE=200809L',
            '-DSTORERUN_HOST', '-g', '-O1', '-Wall', '-Wextra', '-Werror', *san, *incs,
            '-o', cls.host, *srcs)
        cls.mods = {}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def build(self, out, *sources, defines=(), opts=(), thumb=False, sdk=None):
        """SDK: a version other than the fixture core's."""
        if out in self.mods:
            return self.mods[out]
        folder = self.sdk
        if sdk:
            folder = self.tmp / f'sdk-{sdk}'
            if not folder.exists():
                shutil.copytree(self.sdk, folder)
                major, minor = sdk.split('.')
                (folder / 'include/fw89/version.h').write_text(
                    f'#define FW89_SDK_VERSION_MAJOR {major}\n#define FW89_SDK_VERSION_MINOR {minor}\n')
                for name in 'sdk.json', 'exports.txt':
                    path = folder / name
                    path.write_text(path.read_text().replace(str(self.sdk), str(folder))
                                    .replace('core 0.44', f'core {sdk}'))
        objs = []
        for src in sources:
            path = MODULES / src if (MODULES / src).exists() else ELF_MODULES / src
            obj = self.tmp / f'{out}-{Path(src).stem}.o'
            run(sys.executable, FW89PKG, 'cc', '--sdk', folder, *defines, '-c', path, '-o', obj)
            objs.append(obj)
        elf = self.tmp / f'{out}.elf'
        run(sys.executable, FW89PKG, 'elf', '--sdk', folder, '-o', elf, *opts,
            *(['--thumb'] if thumb else []), *objs)
        self.mods[out] = elf
        return elf

    def store(self, image, *args, host=False, cut=None, core=1, relink=False, readonly=None,
              head=None, late=False, blank=True, fixed=False, app_abi=None, known=None,
              area=None, flashed_to=None, sdk=None, files=None, room=None, fail=None):
        opts = (['--files', files.relative_to(self.tmp)] if files else []) + (
            ['--room', str(room)] if room is not None else []) + (
            ['--fail', str(fail)] if fail is not None else []) + (['--known', known] if known else []) + ['--core-id', str(core)] + (['--cut', str(cut)] if cut is not None else []) + (
            ['--relink'] if relink else []) + (
            ['--readonly', str(readonly)] if readonly is not None else []) + (
            ['--head', hex(head)] if head is not None else []) + (
            ['--area', hex(area)] if area is not None else []) + (
            ['--flashed-to', hex(flashed_to)] if flashed_to is not None else []) + (
            ['--late'] if late else []) + (['--fixed'] if fixed else []) + (
            ['--app-abi', str(app_abi)] if app_abi is not None else []) + ([] if blank else ['--no-blank'])
        if sdk:
            opts.extend(['--core', sdk])
        # Relative fixture paths fit in the semihosting command line under a long TMPDIR.
        cmd = [self.host] if host else ['qemu-arm', '-cpu', 'arm926', self.arm.name]
        script = Path(str(image) + '.cmds')
        script.write_text(' '.join(str(a) for a in args) + '\n')
        return run(*cmd, *opts, image.relative_to(self.tmp), f'@{script.relative_to(self.tmp)}',
                   cwd=self.tmp, check=False)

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

    def test_reuse_retired_slots(self):
        img = self.image('reuse')
        resource = self.tmp / 'replace.txt'
        resource.write_text('replace me')
        other = self.tmp / 'replace-other.txt'
        other.write_text('replace it')
        replace = ['res', 'bundle', f'file={resource}', ',', 'res', 'bundle', f'file={other}', ',']
        for _ in range(4):
            out = self.ok(img, *(replace * 25), 'list', host=True)
            self.assertEqual(modules(out), [('bundle', '1', 'ready')])
        self.assertEqual(modules(self.ok(img, 'list', host=True)), [('bundle', '1', 'ready')])

    def test_update_without_resources(self):
        legacy = self.tmp / 'legacy.txt'
        legacy.write_text('old resource')
        for name, readonly in (('res-rw', None), ('res-ro', 0)):
            with self.subTest(readonly=readonly):
                img = self.image(name)
                self.ok(img, 'install', self.relocs())
                out = self.ok(img, 'res', 'relocs')
                self.assertIn('writes 0\n', out)
                out = self.ok(img, 'res', 'relocs', f'legacy.txt={legacy}', ',', 'list')
                self.assertIn('file legacy.txt 12 old resource', out)
                out = self.ok(img, 'res', 'relocs', ',', 'list', readonly=readonly)
                self.assertEqual(modules(out), [('relocs', '1.0', 'ready')])
                out = self.ok(img, 'list', ',', 'res', 'relocs', ',', 'run', 'relocs',
                              readonly=readonly)
                self.assertEqual(modules(out), [('relocs', '1.0', 'ready')])
                self.assertIn('value 42', out)
                self.assertIn('writes 0\n', out)

    def test_replacing_without_resources(self):
        """Making room for the new module retires the files hiding the flasher's copy."""
        img = self.image('res-replacing')
        small = self.build('p-small', 'pad.c', defines=['-DNAME="p"', '-DPAD=16'])
        large = self.build('p-large', 'pad.c', defines=['-DNAME="p"', '-DPAD=80000'])
        legacy = self.tmp / 'legacy'
        legacy.write_text('factory')
        self.ok(img, 'install', small, 'p', ',', 'res', 'p', f'legacy={legacy}')
        # The writable span has 128 KiB, too little for both the files and the new module.
        legacy.write_bytes(b'x' * 80000)
        self.ok(img, 'res', 'p', f'legacy={legacy}', readonly=0)
        out = self.ok(img, 'replacing', 'p', ',', 'install', large, 'p', ',', 'res', 'p',
                      ',', 'list', readonly=0)
        self.assertEqual(modules(out), [('p', '1.0', 'ready')])
        out = self.ok(img, 'list', ',', 'res', 'p', readonly=0)
        self.assertEqual(modules(out), [('p', '1.0', 'ready')])
        self.assertIn('writes 0\n', out)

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

    def test_sdk_generation(self):
        img = self.image('sdk-generation')
        elf = self.relocs()
        p = self.store(img, 'install', elf, sdk='1.0')
        self.assertIn('requires a different FW89 SDK', p.stdout)
        self.ok(img, 'install', elf)
        out = self.ok(img, 'list', sdk='1.0', relink=True)
        self.assertIn('state needs rebuild', out)
        self.assertIn('state ready', self.ok(img, 'list'))

    def test_needs_newer_core(self):
        """A module that uses what the firmware doesn't have yet: a code of its own."""
        exports = self.sdk / 'exports.txt'
        old = exports.read_text()
        exports.write_text(old + 'core_missing\n')
        try:
            elf = self.build('missing', 'missing.c')
        finally:
            exports.write_text(old)
        p = self.store(self.image('newer'), 'install', elf)
        self.assertIn('install -88: ', p.stdout)  # newlib's ENOSYS

    def test_reset(self):
        """An open module's variables as a fresh open leaves them, without mapping them again."""
        mods = ['install', self.relocs(), ',', 'install', self.build('hot', 'hot.c')]
        for host in (True, False):
            img = self.image(f'reset-{host}')
            self.ok(img, *mods, host=host)
            out = self.ok(img, 'open', 'relocs', ',', 'data', 'relocs', ',', 'scribble', 'relocs',
                          ',', 'reset', 'relocs', ',', 'data', 'relocs', ',', 'close', 'relocs',
                          host=host)
            fresh, again = re.findall(r'^data relocs (\w+)$', out, re.M)
            self.assertNotEqual(fresh, '00000000')
            self.assertEqual(fresh, again)
            self.assertNotEqual(fresh, re.search(r'scribble relocs (\w+)', out)[1])
            self.assertEqual((out.count('map data'), out.count('reset data'), out.count('unmap')),
                             (1, 1, 1))
        call = ['call', 'relocs', ',']
        out = self.ok(img, 'open', 'relocs', ',', *call * 2, 'reset', 'relocs', ',', *call,
                      'close', 'relocs')
        self.assertEqual(re.findall(r'^bss (\d) data 5$', out, re.M), ['1', '2', '1'])
        # Hot code stays as it is.
        out = self.ok(img, 'open', 'hotprog', ',', 'call', 'hotprog', ',', 'reset', 'hotprog',
                      ',', 'call', 'hotprog', ',', 'close', 'hotprog')
        self.assertEqual(re.findall(r'^hot \d+ calls (\d)$', out, re.M), ['2', '2'])
        # Not open: nothing to reset.
        self.assertNotIn('reset data', self.ok(img, 'reset', 'relocs', ',', 'held', 'relocs'))

    def test_reset_libraries(self):
        """A library's variables too, unless something else has it open; the counts stay."""
        img = self.image('reset-lib')
        self.ok(img, 'install', self.lib(), ',', 'install', self.user())
        call = ['call', 'user', ',']
        calls = [*call * 2, 'reset', 'user', ',', *call]
        out = self.ok(img, 'open', 'user', ',', 'held', 'user', ',', *calls, 'close', 'user', ',',
                      'held', 'user', ',', 'uninstall', 'user', ',', 'uninstall', 'mylib')
        self.assertIn('held: user mylib\n', out)
        self.assertIn('held:\n', out)
        self.assertEqual(re.findall(r'^lib 42 (\d)$', out, re.M), ['1', '2', '1'])
        self.assertEqual(out.count('unmap'), out.count('map data'))
        self.assertIn('uninstall 0: mylib uninstalled', out)
        self.ok(img, 'install', self.lib(), ',', 'install', self.user())
        out = self.ok(img, 'open', 'mylib', ',', 'open', 'user', ',', 'held', 'user', ',', *calls,
                      'close', 'user', ',', 'data', 'mylib', ',', 'close', 'mylib', ',', 'data',
                      'mylib')
        self.assertIn('held: user\n', out)
        self.assertEqual(re.findall(r'^lib 42 (\d)$', out, re.M), ['1', '2', '3'])
        first, last = re.findall(r'^data mylib (\w+)$', out, re.M)
        self.assertNotEqual(first, '00000000')
        self.assertEqual(last, '00000000')
        # Shared by two that are open: neither's alone, then the other's.
        other = self.build('other', 'chain.c',
                           defines=['-DLIB="other"', '-DVER="1.0"', '-DFN=other_fn',
                                    '-DNEEDS="mylib"', '-DNEEDS_FN=mylib_twice'],
                           opts=['--lib', self.lib()])
        out = self.ok(img, 'install', other, ',', 'open', 'user', ',', 'open', 'other', ',',
                      'held', 'user', ',', 'held', 'other', ',', 'close', 'user', ',', 'held',
                      'other', ',', 'close', 'other', ',', 'uninstall', 'other')
        self.assertEqual(re.findall(r'^held:(.*)$', out, re.M),
                         [' user', ' other', ' other mylib'])
        self.assertEqual(out.count('unmap'), out.count('map data'))
        # From a store in memory, with its library in the apps area.
        self.ok(img, 'uninstall', 'user')
        ram = ['ram', 'call', 'user', ',']
        out = self.ok(img, 'ram', 'install', self.user(), ',', 'ram', 'open', 'user', ',', 'ram',
                      'held', 'user', ',', *ram * 2, 'ram', 'reset', 'user', ',', *ram, 'ram',
                      'close', 'user')
        self.assertIn('held: user mylib\n', out)
        self.assertEqual(re.findall(r'^lib 42 (\d)$', out, re.M), ['1', '2', '1'])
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

    def test_core_update_with_fixed_exports(self):
        """Only what calls a function that moved is linked again."""
        img = self.image('fixed')
        takes = self.build('takes', 'takes.c')
        self.ok(img, 'install', self.relocs(), ',', 'install', takes, ',', 'install', self.lib(),
                ',', 'install', self.user(), fixed=True)
        before = img.read_bytes()
        # The same places in the new core: nothing is written.
        out = self.ok(img, 'list', fixed=True, relink=True)
        self.assertEqual({s for _, _, s in modules(out)}, {'ready'})
        self.assertIn('writes 0\n', out)
        self.assertEqual(img.read_bytes(), before)
        # core_value and core_add moved: relocs alone calls them.
        out = self.ok(img, 'list', core=2, fixed=True)
        self.assertEqual({n for n, _, s in modules(out) if s == 'stale'}, {'relocs'})
        out = self.ok(img, 'list', ',', 'run', 'relocs', ',', 'run', 'takes', ',', 'run', 'user', core=2, fixed=True, relink=True)
        self.assertEqual({s for _, _, s in modules(out)}, {'ready'})
        self.assertIn('value 43', out)
        self.assertIn('exit 7', out)
        self.assertIn('lib 42 1', out)
        out = self.ok(img, 'list', core=2, fixed=True, relink=True)
        self.assertIn('writes 0\n', out)

    def test_update_of_a_record_with_a_core_hash(self):
        """Records of the cores that hashed their exports are linked again once."""
        img = self.image('hash')
        self.ok(img, 'install', self.build('hot', 'hot.c'), core=0x1234567)
        self.assertEqual(modules(self.ok(img, 'list', fixed=True)), [('hotprog', '1.0', 'stale')])
        self.ok(img, 'list', fixed=True, relink=True)
        out = self.ok(img, 'list', fixed=True, relink=True)
        self.assertEqual(modules(out), [('hotprog', '1.0', 'ready')])
        self.assertIn('writes 0\n', out)

    def test_structure_changed_at_a_fixed_address(self):
        """Nothing moved, but a function takes a newer structure: found without a relink."""
        img = self.image('struct')
        self.ok(img, 'install', self.build('takes', 'takes.c'), ',', 'install',
                self.build('hot', 'hot.c'), fixed=True)
        out = self.ok(img, 'list', fixed=True, app_abi=9)
        self.assertEqual(modules(out), [('hotprog', '1.0', 'ready'), ('takes', '1.0', 'stale')])
        out = self.ok(img, 'list', fixed=True, app_abi=9, relink=True)
        self.assertEqual(modules(out), [('hotprog', '1.0', 'ready'),
                                        ('takes', '1.0', 'needs rebuild core_take_app')])
        # A core that takes it again.
        out = self.ok(img, 'list', ',', 'run', 'takes', fixed=True, relink=True)
        self.assertIn('exit 7', out)

    def test_import_gone_with_fixed_exports(self):
        img = self.image('gone-fixed')
        self.ok(img, 'install', self.build('gone', 'gone.c'), host=True, fixed=True)
        out = self.ok(img, 'list', host=True, core=2, fixed=True, relink=True)
        self.assertEqual(modules(out), [('gone', '1.0', 'needs rebuild gone_in_v2')])

    def test_import_gone_needs_rebuild(self):
        img = self.image('gone')
        self.ok(img, 'install', self.build('gone', 'gone.c'), ',', 'install', self.lib(),
                host=True)
        out = self.ok(img, 'list', host=True, core=2, relink=True)
        self.assertEqual(modules(out), [('gone', '1.0', 'needs rebuild gone_in_v2'),
                                        ('mylib', '1.5', 'ready')])

    def test_import_back(self):
        """An update of a library that lacks a function its user needs, then one that has it."""
        def base(ver, fn):
            return self.build(f'back-{ver}', 'chain.c',
                              defines=['-DLIB="base"', f'-DVER="{ver}"', f'-DFN={fn}'])
        first = base('1.0', 'base_fn')
        user = self.build('back-user', 'chain.c',
                          defines=['-DLIB="mid"', '-DVER="1.0"', '-DFN=mid_fn', '-DNEEDS="base"',
                                   '-DNEEDS_FN=base_fn'], opts=['--lib', first])
        img = self.image('back')
        out = self.ok(img, 'install', first, ',', 'install', user, ',', 'install',
                      base('1.1', 'other_fn'), ',', 'relink', ',', 'list', host=True)
        self.assertEqual(modules(out), [('base', '1.1', 'ready'),
                                        ('mid', '1.0', 'needs rebuild base_fn')])
        out = self.ok(img, 'relink', ',', 'install', base('1.2', 'base_fn'), ',', 'list', host=True)
        self.assertEqual(modules(out), [('base', '1.2', 'ready'), ('mid', '1.0', 'ready')])

    def test_add_on(self):
        """A library with functions for one build of another (ffmpeg-extra), in every order."""
        def base(build):
            return self.build(f'addon-base-{build}', 'chain.c',
                              defines=['-DLIB="base"', '-DVER="1.0"', f'-DFN=build_{build}'])

        def extra(build):
            return self.build(f'addon-{build}', 'chain.c',
                              defines=['-DLIB="mid"', '-DVER="1.0"', '-DFN=mid_fn', '-DNEEDS="base"',
                                       f'-DNEEDS_FN=build_{build}'], opts=['--lib', base(build)])
        img = self.image('addon')
        out = self.ok(img, 'install', extra('a'), ',', 'list', host=True)
        self.assertEqual(modules(out), [('mid', '1.0', 'waiting base')])
        out = self.ok(img, 'install', base('a'), ',', 'list', host=True)
        self.assertEqual(modules(out), [('base', '1.0', 'ready'), ('mid', '1.0', 'ready')])
        out = self.ok(img, 'install', extra('b'), ',', 'list', host=True)
        self.assertIn('made for another version of base, which has no build_b', out)
        self.assertEqual(modules(out), [('base', '1.0', 'ready'), ('mid', '1.0', 'ready')])
        pkg = self.tmp / 'addon.pkg89'
        self.fw89pkg('pkg', '-o', pkg, '--name', 'mid', '--version', '1.0', extra('b'))
        with zipfile.ZipFile(pkg) as z:
            binary = z.extract('modules/mid.bin', self.tmp)
        out = self.ok(img, 'install', binary, 'mid', ',', 'list', host=True)
        self.assertIn('made for another version of base, which has no build_b', out)
        self.assertEqual(modules(out), [('base', '1.0', 'ready'), ('mid', '1.0', 'ready')])
        out = self.ok(img, 'install', base('b'), ',', 'relink', ',', 'list', host=True)
        self.assertEqual(modules(out), [('base', '1.0', 'ready'),
                                        ('mid', '1.0', 'needs rebuild build_a')])
        out = self.ok(img, 'install', extra('b'), ',', 'list', host=True)
        self.assertEqual(modules(out), [('base', '1.0', 'ready'), ('mid', '1.0', 'ready')])
        out = self.ok(img, 'uninstall', 'mid', ',', 'list', host=True)
        self.assertEqual(modules(out), [('base', '1.0', 'ready')])

    def test_compaction_moves(self):
        img = self.image('compact')
        pads = [self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
                for i in range(6)]
        args = []
        for p in pads:
            args += ['install', p, ',']
        out = self.ok(img, *args, 'space')
        self.assertEqual(out.count(' installed'), 6, out)
        # What a package could take: the free bytes, and its own when it is there.
        free = int(re.search(r'space (\d+) of', out).group(1))
        out = self.ok(img, 'room', 'pad0', ',', 'room', 'big')
        self.assertIn(f'room {free + 65536}\n', out)
        self.assertIn(f'room {free}\n', out)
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

    def test_data_tail(self):
        """.data that doesn't end on a word is stored whole."""
        img = self.image('tail')
        out = self.ok(img, 'install', self.build('tail', 'tail.c'), ',', 'run', 'tail')
        self.assertIn('tail 1 2 3 4 5 6 7\n', out)
        out = self.ok(img, 'run', 'tail', core=2, relink=True)
        self.assertIn('tail 1 2 3 4 5 6 7\n', out)

    def test_compaction_relinks_users(self):
        """A library that moves to make room for a package's files leaves its users ready."""
        lib = self.build('padded-lib', 'lib.c', defines=['-DPAD=56000'])
        user = self.build('padded-lib-user', 'user.c', defines=['-DUSER_NEEDS="1.2"', '-DPAD=20000'],
                          opts=['--lib', lib])
        pads = {i: self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
                for i in (0, 2, 3, 5)}
        motd = self.tmp / 'big-motd.txt'
        motd.write_bytes(b'm' * 90000)
        base = self.image('relink-users')
        self.ok(base, 'install', pads[0], ',', 'install', lib, ',', 'install', pads[2], ',',
                'install', pads[3], ',', 'install', user, ',', 'install', pads[5], ',',
                'uninstall', 'pad0', ',', 'uninstall', 'pad2')

        def address(out, name):
            return re.search(rf'^module {name} .* at (\S+)', out, re.M).group(1)
        before = address(self.ok(base, 'list'), 'mylib')
        out = self.ok(base, 'res', 'docs', f'motd={motd}', ',', 'list', ',', 'run', 'user')
        self.assertIn("docs's files installed", out)
        self.assertNotEqual(address(out, 'mylib'), before)
        self.assertIn(('user', '1.0', 'ready'), modules(out))
        self.assertIn('lib 42 1\nexit 0', out)

    def test_compact_keeps_readonly_copies(self):
        """An uninstall after a compaction still buries the read-only copy."""
        img = self.image('ro-compact')
        self.ok(img, 'install', self.lib(), host=True)
        out = self.ok(img, 'list', core=2, relink=True, readonly=0, host=True)
        self.assertEqual(modules(out), [('mylib', '1.5', 'ready')])
        out = self.ok(img, 'compact', ',', 'uninstall', 'mylib', core=2, readonly=0, host=True)
        self.assertIn('uninstall 0: mylib uninstalled', out)
        self.assertEqual(modules(self.ok(img, 'list', core=2, readonly=0, host=True)), [])

    def test_compaction_moves_waiting(self):
        img = self.image('waiting-compact')
        # The first two-block window contains only a waiting app: it moves as it is, and is linked
        # when its library comes.
        user = self.build('padded-user', 'user.c', defines=['-DUSER_NEEDS="1.2"', '-DPAD=60000'],
                          opts=['--lib', self.lib()])
        args = ['install', user, ',']
        for i in range(1, 6):
            pad = self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
            args += ['install', pad, ',']
        big = self.build('pair', 'pad.c', defines=['-DNAME="pair"', '-DPAD=109000'])
        out = self.ok(img, *args, 'uninstall', 'pad1', ',', 'uninstall', 'pad3', ',',
                      'uninstall', 'pad5', ',', 'install', big, ',', 'list', ',', 'run', 'pad2')
        self.assertIn('install 0: pair 1.0 installed', out)
        self.assertIn(('user', '1.0', 'waiting mylib'), modules(out))
        self.assertNotRegex(out, r'module user .* at 00000 ')
        self.assertIn('pad2 p 3 0', out)
        out = self.ok(img, 'uninstall', 'pad2', ',', 'install', self.lib(), ',', 'list')
        self.assertIn(('user', '1.0', 'ready'), modules(out))

    def test_compaction_tries_other_windows(self):
        """The window with the least in it may hold a module that fits nowhere else."""
        img = self.image('other-window')

        def pad(name, size):
            return self.build(name, 'pad.c', defines=[f'-DNAME="{name}"', f'-DPAD={size}'])
        waiting = self.build('tight-user', 'user.c', defines=['-DUSER_NEEDS="1.2"', '-DPAD=100'],
                             opts=['--lib', self.lib()])
        args = []
        for i in range(3):
            args += ['install', pad(f'tight{i}', 40000), ',']
        args += ['install', pad('hole', 40000), ',', 'install', waiting, ',',
                 'install', pad('broad', 73000), ',', 'uninstall', 'hole', ',', 'list']
        out = self.ok(img, *args)
        self.assertEqual(len(modules(out)), 5, out)
        out = self.ok(img, 'install', pad('both', 109000), ',', 'list', ',', 'run', 'tight0',
                      ',', 'run', 'broad', ',', 'run', 'both')
        self.assertIn('install 0: both 1.0 installed', out)
        for name in ('tight0', 'broad', 'both'):
            self.assertIn(f'{name} {name[0]} 3 0', out)

    def test_replacing_frees_old_copies(self):
        """Packages installed again may give up their old copies at once, when there's no room."""
        full = self.image('replacing')
        lib = self.lib()
        first = ['install', lib, ',']
        for i in range(5):
            first += ['install', self.build(f'full{i}', 'pad.c',
                                            defines=[f'-DNAME="full{i}"', '-DPAD=56000']), ',']
        self.ok(full, *first, 'list')
        big = [self.build(f'full{i}-new', 'pad.c', defines=[f'-DNAME="full{i}"', '-DPAD=100000'])
               for i in (0, 1)]
        kept = [('full2', '1.0', 'ready'), ('full3', '1.0', 'ready'), ('full4', '1.0', 'ready'),
                ('mylib', '1.5', 'ready')]
        alone = self.image('replacing-alone')
        shutil.copy(full, alone)
        out = self.ok_or_not(alone, 'install', big[0], ',', 'list')
        self.assertIn("install -28: full0 doesn't fit", out)
        self.assertIn(('full0', '1.0', 'ready'), modules(out))
        out = self.ok(full, 'replacing', 'full0', 'full1', ',', 'install', big[0], ',', 'list', ',',
                      'run', 'full0')
        self.assertIn('install 0: full0 1.0 installed', out)
        self.assertEqual(modules(out), [('full0', '1.0', 'ready')] + kept)
        self.assertIn('full0 f 3 0', out)
        # Never for one that can't fit even so.
        huge = self.build('full2-huge', 'pad.c', defines=['-DNAME="full2"', '-DPAD=400000'])
        out = self.ok_or_not(full, 'replacing', 'full2', ',', 'install', huge, ',', 'list')
        self.assertIn('install -28', out)
        self.assertIn(('full2', '1.0', 'ready'), modules(out))

    def test_unchanged_writes_nothing(self):
        """What is installed already, the same to the byte, stays where it is."""
        img = self.image('unchanged')
        motd = self.tmp / 'same.txt'
        motd.write_text('the same')
        mods = [self.relocs(), self.build('hot', 'hot.c'), self.lib(), self.user(),
                self.build('takes', 'takes.c')]
        again = [w for m in mods for w in ('install', m, ',')] + ['res', 'user', f'same.txt={motd}']
        self.ok(img, *again)

        def unchanged(**kw):
            before = img.read_bytes()
            out = self.ok(img, *again, ',', 'list', **kw)
            self.assertIn('writes 0\n', out)
            self.assertIn('install 0: relocs 1.0 installed', out)
            self.assertIn("res 0: user's files installed", out)
            self.assertEqual({s for _, _, s in modules(out)}, {'ready'})
            self.assertEqual(img.read_bytes(), before)
        unchanged()
        # Copies that a relink and a compaction wrote are the same as installed ones.
        self.ok(img, 'list', core=2, relink=True)
        unchanged(core=2)
        self.ok(img, 'install', self.build('pad', 'pad.c', defines=['-DNAME="pad"', '-DPAD=56000']),
                ',', 'uninstall', 'relocs', ',', 'compact', core=2)
        self.ok(img, 'install', mods[0], core=2)
        unchanged(core=2)
        # Another core, library, bundle or content is a change.
        self.assertNotIn('writes 0\n', self.ok(img, 'install', mods[0], core=1))
        self.assertNotIn('writes 0\n', self.ok(img, 'install', mods[4], 'other', core=1))
        motd.write_text('the sane')
        self.assertNotIn('writes 0\n', self.ok(img, 'res', 'user', f'same.txt={motd}', core=1))
        base = [self.build(f'chain-{v}', 'chain.c', defines=['-DLIB="base"', f'-DVER="{v}"',
                                                             '-DFN=base_fn']) for v in ('1.1', '1.2')]
        top = self.build('chain-top', 'chain.c', defines=[
            '-DLIB="top"', '-DVER="1.0"', '-DFN=top_fn', '-DNEEDS="base"', '-DNEEDS_FN=base_fn'],
            opts=['--lib', base[0]])
        out = self.ok(img, 'install', base[0], ',', 'install', top, ',', 'install', base[1], ',',
                      'install', top, ',', 'list')
        self.assertIn(('base', '1.2', 'ready'), modules(out))
        self.assertIn(('top', '1.0', 'ready'), modules(out))
        self.assertIn('writes 0\n', self.ok(img, 'install', base[1], ',', 'install', top))

    def test_damaged_copy_is_written_again(self):
        img = self.image('unchanged-damaged')
        self.ok(img, 'install', self.relocs())
        data = bytearray(img.read_bytes())
        at = data.index(b'thumb ')
        data[at] &= 0x70
        img.write_bytes(data)
        out = self.ok(img, 'install', self.relocs(), ',', 'run', 'relocs')
        self.assertNotIn('writes 0\n', out)
        self.assertIn('thumb 1101 1102', out)

    def test_replacing_spares_unchanged_modules(self):
        """A package's module that stayed isn't given up for the room of its next one."""
        img = self.image('replacing-kept')
        pads = [self.build(f'full{i}', 'pad.c', defines=[f'-DNAME="full{i}"', '-DPAD=56000'])
                for i in range(5)]
        first = ['install', pads[0], 'both', ',', 'install', pads[1], 'both', ',']
        self.ok(img, *first, *[w for p in pads[2:] for w in ('install', p, ',')], 'list')
        big = self.build('full1-new', 'pad.c', defines=['-DNAME="full1"', '-DPAD=100000'])
        out = self.ok(img, 'replacing', 'both', ',', 'install', pads[0], 'both', ',', 'install',
                      big, 'both', ',', 'list', ',', 'run', 'full0', ',', 'run', 'full1')
        self.assertEqual([n for n, _, _ in modules(out)], [f'full{i}' for i in range(5)])
        self.assertIn('full0 f 3 0', out)
        # The same from a package's linked modules.
        img = self.image('replacing-kept-bin')
        linked = []
        for elf, name in ((pads[0], 'full0'), (pads[1], 'full1'), (big, 'full1')):
            pkg = self.tmp / f'{elf.stem}-kept.pkg89'
            run(sys.executable, FW89PKG, 'pkg', '-o', pkg, '--name', 'both', '--version', '1.0', elf)
            linked.append(self.tmp / f'{elf.stem}-kept.bin')
            with zipfile.ZipFile(pkg) as z:
                linked[-1].write_bytes(z.read(f'modules/{name}.bin'))
        full0, full1, grown = linked
        self.ok(img, 'install', full0, 'both', ',', 'install', full1, 'both', ',',
                *[w for p in pads[2:] for w in ('install', p, ',')], 'list')
        out = self.ok(img, 'replacing', 'both', ',', 'install', full0, 'both', ',', 'install',
                      grown, 'both', ',', 'list', ',', 'run', 'full0', ',', 'run', 'full1')
        self.assertEqual([n for n, _, _ in modules(out)], [f'full{i}' for i in range(5)])
        self.assertIn('full0 f 3 0', out)

    def ok_or_not(self, image, *args):
        return self.store(image, *args).stdout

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

    def test_running(self):
        """What a store write closes first (D111): every program and app open,
        and not the libraries open for them or for the core, which close with their users."""
        img = self.image('running')
        textlib = self.build('textlib', 'textlib.c')
        app1 = self.build('app1', 'bundled.c', defines=['-DNAME="app1"'], opts=['--lib', textlib])
        app2 = self.build('app2', 'bundled.c', defines=['-DNAME="app2"'], opts=['--lib', textlib])
        out = self.ok(img, 'install', textlib, 'one', ',', 'install', app1, 'one', ',', 'install',
                      app2, 'two', ',', 'running', ',', 'open', 'app1', ',', 'running', ',',
                      'open', 'app2', ',', 'running', ',', 'close', 'app1', ',', 'close', 'app2',
                      ',', 'running', ',', 'open', 'textlib', ',', 'running')
        self.assertEqual(re.findall(r'running \d+:.*', out),
                         ['running 0:', 'running 1: app1', 'running 2: app1 app2', 'running 0:',
                          'running 0:'])

    def test_uninstall_package(self):
        """A whole package goes at once: its programs, its libraries no other package uses and
        its files; a library another package uses stays, with the files, until that one goes."""
        img = self.image('unpkg')
        textlib = self.build('textlib', 'textlib.c')
        app1 = self.build('app1', 'bundled.c', defines=['-DNAME="app1"'], opts=['--lib', textlib])
        app3 = self.build('app3', 'bundled.c', defines=['-DNAME="app3"'], opts=['--lib', textlib])
        app2 = self.build('app2', 'bundled.c', defines=['-DNAME="app2"'], opts=['--lib', textlib])
        motd = self.tmp / 'unpkg-motd.txt'
        motd.write_text('hello from the bundle\n')
        out = self.ok(img, 'install', textlib, 'one', ',', 'install', app1, 'one', ',', 'install',
                      app3, 'one', ',', 'res', 'one', f'motd.txt={motd}', ',', 'install', app2,
                      'two', ',', 'uninstall-package', 'one', ',', 'list')
        self.assertIn('uninstall-package 0: one uninstalled, but textlib stays: another package '
                      'uses it', out)
        self.assertEqual(modules(out), [('app2', '1.0', 'ready'), ('one', '1', 'ready'),
                                        ('textlib', '1.0', 'ready')])
        out = self.ok(img, 'uninstall-package', 'two', ',', 'list')
        self.assertIn('uninstall-package 0: two uninstalled', out)
        self.assertEqual(modules(out), [('one', '1', 'ready'), ('textlib', '1.0', 'ready')])
        out = self.ok(img, 'uninstall-package', 'one', ',', 'list', ',', 'uninstall-package',
                      'one')
        self.assertIn('uninstall-package 0: one uninstalled\n', out)
        self.assertIn('uninstall-package -2: one is not installed', out)
        self.assertEqual(modules(out), [])

    def test_users(self):
        """A library's users go with it, their packages whole: those that link to it, those that
        only open it by name (uses), and their libraries' users in turn."""
        img = self.image('users')
        base = self.build('u-base', 'chain.c', defines=['-DLIB="base"', '-DVER="1.0"',
                                                        '-DFN=base_fn'])
        mid = self.build('u-mid', 'chain.c', defines=['-DLIB="mid"', '-DVER="1.0"', '-DFN=mid_fn',
                                                      '-DNEEDS="base"', '-DNEEDS_FN=base_fn'],
                         opts=['--lib', base])
        top = self.build('u-top', 'chain.c', defines=['-DLIB="top"', '-DVER="1.0"', '-DFN=top_fn',
                                                      '-DNEEDS="mid"', '-DNEEDS_FN=mid_fn'],
                         opts=['--lib', mid])
        user = self.build('u-pad1', 'pad.c', defines=['-DNAME="pad1"', '-DPAD=100'],
                          opts=['--uses', 'base'])
        other = self.build('u-pad2', 'pad.c', defines=['-DNAME="pad2"', '-DPAD=100'],
                           opts=['--uses', 'mid'])
        alone = self.build('u-pad3', 'pad.c', defines=['-DNAME="pad3"', '-DPAD=100'])
        motd = self.tmp / 'users-motd.txt'
        motd.write_text('x')
        args = ['install', base, ',', 'install', mid, 'app', ',', 'install', other, 'app', ',',
                'res', 'app', f'motd={motd}', ',', 'install', top, 'more', ',', 'install', user,
                ',', 'install', alone, ',']
        out = self.ok(img, *args, 'users', 'base', ',', 'users', 'base.pkg89', ',', 'users', 'top',
                      ',', 'users', 'app.pkg89', ',', 'uninstall', 'base', ',',
                      'uninstall-package', 'base', ',', 'list')
        self.assertEqual(re.findall(r'^users .*', out, re.M),
                         ['users 4: mid pad2 top pad1', 'users 4: mid pad2 top pad1', 'users 0:',
                          'users 0:'])  # app has a program: it goes alone, its library may stay
        self.assertIn('uninstall -16: base is a library other packages use', out)
        self.assertIn('uninstall-package -16: base is a library other packages use', out)
        self.assertEqual(len(modules(out)), 7)
        for what in ('base', 'base.pkg89'):
            copy = self.image('users-copy')
            shutil.copy(img, copy)
            out = self.ok(copy, 'open', 'pad2', ',', 'uninstall-users', what, ',', 'close', 'pad2',
                          ',', 'users', what, ',', 'uninstall-users', what, ',', 'list')
            self.assertIn('uninstall-users -16: pad2 is running: close it first', out)
            self.assertIn('users 4:', out)
            self.assertIn('uninstall-users 0: base uninstalled', out)
            self.assertEqual(modules(out), [('pad3', '1.0', 'ready')])
        # A module of a package whose own app uses it takes that package.
        out = self.ok(img, 'uninstall-users', 'mid', ',', 'list')
        self.assertIn('uninstall-users 0: mid uninstalled', out)
        self.assertEqual(modules(out), [('base', '1.0', 'ready'), ('pad1', '1.0', 'ready'),
                                        ('pad3', '1.0', 'ready')])

    def test_bundles_gone(self):
        """The packages that an uninstall has removed, for the updates to leave out."""
        img = self.image('gone')
        base = self.build('u-base', 'chain.c', defines=['-DLIB="base"', '-DVER="1.0"',
                                                        '-DFN=base_fn'])
        mid = self.build('u-mid', 'chain.c', defines=['-DLIB="mid"', '-DVER="1.0"', '-DFN=mid_fn',
                                                      '-DNEEDS="base"', '-DNEEDS_FN=base_fn'],
                         opts=['--lib', base])
        pads = [self.build(f'u-pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=100'],
                           opts=opts)
                for i, opts in ((1, ['--uses', 'base']), (2, ['--uses', 'mid']), (3, []))]
        motd = self.tmp / 'gone-motd.txt'
        motd.write_text('x')
        # "app" is mid, pad2 and a file; pad1 was installed by hand.
        self.ok(img, 'install', pads[0], ',', 'managed', ',', 'install', base, ',', 'install', mid,
                'app', ',', 'install', pads[1], 'app', ',', 'res', 'app', f'motd={motd}', ',',
                'install', pads[2], host=True)

        def gone(*args):
            copy = self.image('gone-copy')
            shutil.copy(img, copy)
            out = self.ok(copy, 'bundles', ',', *args, ',', 'gone', ',', 'list', host=True)
            self.assertIn('bundles: pad1 base app pad3\n', out)
            return re.search(r'^gone:(.*)$', out, re.M)[1].split(), out
        found, out = gone('uninstall-users', 'base.pkg89')
        self.assertIn('uninstall-users 0', out)
        self.assertEqual(found, ['pad1', 'base', 'app'])
        self.assertEqual(modules(out), [('pad3', '1.0', 'ready')])
        self.assertEqual(gone('uninstall-package', 'base')[0], [])  # refused: others use it
        self.assertEqual(gone('uninstall', 'pad3')[0], ['pad3'])
        # Stopped half way: only what is gone whole. An update completes the rest.
        seen = []
        for n in range(20):
            found, out = gone('fail', n, ',', 'uninstall-users', 'base.pkg89')
            left = {line.split(' bundle ')[1].split()[0] for line in out.splitlines()
                    if line.startswith('module ')}
            self.assertEqual(set(found), {'pad1', 'base', 'app', 'pad3'} - left)
            seen.append(tuple(found))
            if 'uninstall-users 0' in out:
                break
        self.assertEqual(sorted(set(seen), key=len),
                         [(), ('pad1',), ('pad1', 'app'), ('pad1', 'base', 'app')])

    # Updates, where the phone has apps installed by hand.
    def pad(self, name, sdk=None, size=100, opts=()):
        return self.build(f'{name}-{sdk}-{size}', 'pad.c', sdk=sdk, opts=opts,
                          defines=[f'-DNAME="{name}"', f'-DPAD={size}'])

    def released(self, name, sdk, size=100):
        """NAME as a release's package has it."""
        out = self.tmp / f'released-{name}-{sdk}-{size}.bin'
        if not out.exists():
            package = self.tmp / f'released-{name}.pkg89'
            self.fw89pkg('pkg', '-o', package, '--name', name, '--version', '2',
                         self.pad(name, sdk, size))
            with zipfile.ZipFile(package) as z:
                out.write_bytes(z.read(f'modules/{name}.bin'))
        return out

    def plan(self, image, *args, sdk='1.0', **kw):
        out = self.ok(image, 'plan', *args, sdk=sdk, host=True, **kw)
        return re.search(r'^plan (.*)$', out, re.M)[1]

    def test_update_replaces_dead_copies(self):
        """An app by hand that the firmware can't run any more is as good as missing."""
        img = self.image('dead')
        files = self.tmp / 'dead-files.txt'
        files.write_text('old files')
        self.ok(img, 'install', self.pad('notes'), ',', 'res', 'notes', f'file={files}', ',',
                'install', self.pad('game'), host=True)
        notes, new = self.released('notes', '1.0'), self.tmp / 'dead-new.txt'
        new.write_text('new file')
        # While it runs it stays, and it stays what it is.
        self.assertEqual(self.plan(img, '0.44', notes, f'notes:{new}', sdk='0.44'), '0:')
        out = self.ok(img, 'list', sdk='1.0')
        self.assertEqual([m[2] for m in modules(out) if m[2] != 'ready'], ['needs rebuild'] * 2)
        self.assertEqual(self.plan(img, '1.0', notes, f'notes:{new}'), '0: +notes +notes/ -notes -notes/')
        out = self.ok(img, 'plan', '1.0', notes, f'notes:{new}', ',', 'apply', ',', 'list', ',',
                      'run', 'notes', sdk='1.0')
        self.assertIn('apply 0\n', out)
        self.assertIn('notes n 3 0\nexit 0', out)
        self.assertIn('file file 8 new file', out)
        self.assertEqual(modules(out), [('game', '1.0', 'needs rebuild'), ('notes', '1', 'ready'),
                                        ('notes', '1.0', 'ready')])
        self.assertEqual(self.plan(img, '1.0', notes, f'notes:{new}'), '0:')
        # One by hand that runs is the user's own.
        self.ok(img, 'install', self.pad('notes', '1.0', 200), sdk='1.0', host=True)
        self.assertEqual(self.plan(img, '1.0', notes), '0:')

    def test_update_of_a_dead_copy_cut(self):
        """Cut anywhere, the next try finishes it. In the small area the old copy goes first."""
        files = self.tmp / 'cut-files.txt'
        files.write_text('file')
        new = ['plan', '1.0', self.released('notes', '1.0', 70000), f'notes:{files}', ',']
        for area, first in ((0x40000, False), (0x20000, True)):
            img = self.image(f'dead-cut-{area}')
            self.ok(img, 'install', self.pad('notes', size=80000), ',', 'res', 'notes',
                    f'file={files}', host=True, area=area)
            self.assertEqual(self.plan(img, *new[1:-1], area=area),
                             '0: +notes +notes/ -notes -notes/' + ' first' * first)
            for cut in range(200):
                copy = self.image('dead-cut-copy')
                shutil.copy(img, copy)
                p = self.store(copy, *new, 'apply', host=True, sdk='1.0', cut=cut, area=area)
                out = self.ok(copy, *new, 'apply', ',', *new, 'list', host=True, sdk='1.0', area=area)
                self.assertIn('apply 0\n', out, cut)
                self.assertEqual(re.findall(r'^plan (.*)$', out, re.M)[1], '0:', cut)
                self.assertEqual(modules(out), [('notes', '1', 'ready'), ('notes', '1.0', 'ready')])
                if p.returncode == 0:
                    break
                self.assertEqual(p.returncode, 77, p.stdout + p.stderr)
            self.assertGreater(cut, 3)

    def test_package_over_its_old_version(self):
        """A package written while it arrives goes over its old version, which a break costs."""
        def places(out):
            return dict(re.findall(r'^module (\S+) .*? at ([0-9a-f]{5})', out, re.M))

        files = self.tmp / 'over-files.txt'
        files.write_text('file')  # the command has no padding
        old, new = self.released('notes', '1.0', 80000), self.released('notes', '1.0', 70000)
        big = self.released('notes', '1.0', 150000)
        kw = {'host': True, 'sdk': '1.0'}
        for area, neighbour in ((0x40000, 300), (0x40000, 60000), (0x30000, 300)):
            img = self.image(f'over-{area}-{neighbour}')
            out = self.ok(img, 'install', self.pad('game', '1.0', neighbour), ',', 'install', old, 'notes',
                          ',', 'install', self.pad('other', '1.0', 300), ',', 'res', 'notes',
                          f'file={files}', ',', 'list', area=area, **kw)
            have = [('game', '1.0', 'ready'), ('notes', '1', 'ready'), ('notes', '1.0', 'ready'),
                    ('other', '1.0', 'ready')]
            self.assertEqual(modules(out), have)
            size = new.stat().st_size
            # The old version is lost with the first block that changes.
            for at in (50, size // 2, size - 1):
                copy = self.image('over-copy')
                shutil.copy(img, copy)
                out = self.ok(copy, 'over', f'{new}@{at}', ',', 'list', area=area, **kw)
                self.assertNotIn('over 0', out)
                left = [m for m in have if m[:2] != ('notes', '1.0')]
                shared = neighbour > 50000
                allowed = [have] if at == 50 or shared else [left] if at == size - 1 else [left, have]
                self.assertIn(modules(out), allowed, (area, at))
                before = modules(out)
                out = self.ok(copy, 'over', new, ',', 'over', f'notes:{files}', ',', 'list',
                              area=area, **kw)
                if before == have and 'over -28' in out:  # no room beside it: it still works
                    self.assertEqual(modules(out), have)
                    continue
                self.assertNotIn('over -', out)
                self.assertEqual(modules(out[out.rindex('over 0'):]), have)
            for cut in range(300):
                copy = self.image('over-copy')
                shutil.copy(img, copy)
                p = self.store(copy, 'over', new, cut=cut, area=area, **kw)
                out = self.ok(copy, 'list', area=area, **kw)
                self.assertEqual([m for m in modules(out) if m[0] != 'notes'],
                                 [m for m in have if m[0] != 'notes'], cut)
                out = self.ok(copy, 'over', new, ',', 'list', area=area, **kw)
                self.assertRegex(out, 'over (0|-28)' if neighbour > 50000 else 'over 0', cut)
                self.assertEqual(modules(out), have, cut)
                if p.returncode == 0:
                    break
                self.assertEqual(p.returncode, 77, p.stdout + p.stderr)
            self.assertGreater(cut, 3)
        # In place, and its neighbours don't stop a larger one.
        img = self.image('over-place')
        out = self.ok(img, 'install', old, 'notes', ',', 'list', ',', 'over', new, ',', 'list', **kw)
        before, after = out[:out.index('over 0')], out[out.index('over 0'):]
        self.assertTrue(places(before), out)
        self.assertEqual(places(before)['notes'], places(after)['notes'])
        out = self.ok(img, 'install', self.pad('other', '1.0', 300), ',', 'over', big, ',', 'list', **kw)
        self.assertIn('over 0', out)
        self.assertEqual(len(modules(out)), 2)
        # Too large: the old one stays.
        out = self.ok(img, 'over', self.released('notes', '1.0', 400000), ',', 'list', **kw)
        self.assertIn('over -28', out)
        self.assertEqual(len(modules(out)), 2)

    def test_update_and_apps_that_do_not_run(self):
        """What is unusable today doesn't stop an update, what would become so does, by name."""
        img = self.image('blocked')
        text = ['-DLIB="lib"', '-DFN=lib_fn']
        old_lib = self.build('b-lib', 'chain.c', defines=[*text, '-DVER="1.0"'])
        new_lib = self.build('b-lib-new', 'chain.c', defines=[*text, '-DVER="2.0"'], sdk='1.0')
        package = self.tmp / 'b-lib.pkg89'
        self.fw89pkg('pkg', '-o', package, '--name', 'lib', '--version', '2', new_lib)
        lib = self.tmp / 'b-lib.bin'
        with zipfile.ZipFile(package) as z:
            lib.write_bytes(z.read('modules/lib.bin'))
        user = self.build('b-user', 'chain.c', defines=['-DLIB="user"', '-DVER="1.0"', '-DFN=user_fn',
                                                        '-DNEEDS="lib"', '-DNEEDS_FN=lib_fn'],
                          opts=['--lib', old_lib])
        self.ok(img, 'install', self.pad('game'), ',', 'managed', ',', 'install', old_lib, ',',
                'install', user, host=True)
        # None of the three runs with 1.0. The library's new version has nothing to do with "user".
        self.assertEqual(self.plan(img, '1.0', lib), '0: +lib -lib')
        self.assertEqual(self.plan(img, '1.1', lib), '0: +lib -lib')
        self.assertEqual(self.plan(img, '1.1'), '0:')
        out = self.ok(img, 'plan', '1.0', lib, ',', 'apply', ',', 'list', sdk='1.0', host=True)
        self.assertIn('apply 0\n', out)
        self.assertEqual(modules(out), [('game', '1.0', 'needs rebuild'), ('lib', '2.0', 'ready'),
                                        ('user', '1.0', 'needs rebuild')])
        # No room is kept for linking "user" again.
        img = self.image('blocked-full')
        self.ok(img, 'install', self.pad('game', size=90000), ',', 'managed', ',', 'install',
                old_lib, ',', 'install', user, host=True, area=0x20000)
        self.assertEqual(self.plan(img, '1.0', lib, area=0x20000), '0: +lib -lib')
        # One that runs with 1.0 and wouldn't with the new firmware, for its SDK or a missing function.
        img = self.image('blocks')
        self.ok(img, 'install', self.pad('game'), host=True)
        self.ok(img, 'install', self.build('b-gone', 'gone.c', sdk='1.0'), sdk='1.0', host=True)
        self.assertEqual(self.plan(img, '1.1'), '0:')
        self.assertEqual(self.plan(img, '2.0'), '-71: blocked by gone')
        self.assertEqual(self.plan(img, '1.1', '-gone_in_v2'), '-71: blocked by gone')

    def test_in_memory(self):
        """Packages run without installing them: a store in memory, its modules linked to its own
        libraries first, then to the area's, which it never writes."""
        img = self.image('memory')
        old = self.build('mem-old', 'lib.c', defines=['-DPAD=8000'])
        self.ok(img, 'install', old)
        before = img.read_bytes()
        motd = self.tmp / 'mem-motd.txt'
        motd.write_text('in memory')
        hot = self.build('hot', 'hot.c')
        out = self.ok(img, 'ram', 'install', self.relocs(), ',', 'ram', 'install', hot, ',', 'ram',
                      'res', 'relocs', f'motd.txt={motd}', ',', 'ram', 'run', 'relocs', 'first',
                      ',', 'ram', 'run', 'hotprog', 'a', 'b', ',', 'ram', 'install', self.user(),
                      ',', 'ram', 'run', 'user', ',', 'ram', 'list', ',', 'list')
        self.assertIn('value 42\nbss 1 data 5\nthumb 1101 1102\nt2a 105\nrel32 1041 pc24 42 '
                      'tail 58\nargs 2 first\nexit 3', out)
        self.assertIn('hot 62 calls 2\nexit 0', out)
        self.assertIn('lib 42 1\nexit 0', out)
        self.assertIn('file motd.txt 9 in memory', out)
        self.assertEqual(modules(out), [('hotprog', '1.0', 'ready'), ('mylib', '1.5', 'ready'),
                                        ('relocs', '1', 'ready'), ('relocs', '1.0', 'ready'),
                                        ('user', '1.0', 'ready')])
        self.assertIn('writes 0', out)
        self.assertEqual(img.read_bytes(), before)
        # A library of its own takes the installed one's place once its user is closed; closed
        # in between, the installed one is let go.
        out = self.ok(img, 'ram', 'install', self.user(), ',', 'ram', 'open', 'user', ',', 'ram',
                      'install', self.lib(), ',', 'ram', 'list', ',', 'ram', 'close', 'user', ',',
                      'uninstall', 'mylib', ',', 'ram', 'relink', ',', 'ram', 'run', 'user', ',',
                      'ram', 'uninstall', 'user', ',', 'ram', 'uninstall', 'mylib', ',', 'ram',
                      'list')
        self.assertIn('user 1.0 kind 1 state stale', out)
        self.assertIn('uninstall 0: mylib uninstalled', out)
        self.assertIn('relink 0', out)
        self.assertIn('lib 42 1\nexit 0', out)
        # Without memory, or a file that isn't a module, nothing is left behind.
        out = self.store(img, 'limit', '0x4000', ',', 'ram', 'install', self.relocs(), ',', 'ram',
                         'install', self.build('pad-big', 'pad.c', defines=['-DNAME="padbig"',
                                                                            '-DPAD=56000']), ',',
                         'ram', 'res', 'big', f'f={self.relocs()}', ',', 'ram', 'install', motd,
                         ',', 'ram', 'list').stdout
        self.assertIn("install -12: padbig doesn't fit", out)
        self.assertNotIn('error:', out)

    def test_in_memory_checked(self):
        """The same under the sanitizers, with waiting modules, updates and files again."""
        img = self.image('memory-host')
        motd = self.tmp / 'mem2-motd.txt'
        motd.write_text('x' * 5000)
        res = ['ram', 'res', 'user', f'motd={motd}', ',']
        out = self.ok(img, 'ram', 'install', self.user(), ',', 'ram', 'list', ',', 'ram',
                      'install', self.lib(), ',', 'ram', 'install', self.lib(), ',', *res * 3,
                      'ram', 'users', 'mylib', ',', 'ram', 'uninstall-users', 'mylib', ',', 'ram',
                      'list', host=True)
        self.assertIn('state waiting mylib', out)
        self.assertIn('users 1: user', out)
        self.assertIn('uninstall-users 0: mylib uninstalled', out)
        self.assertEqual(out.count('module '), 1)

    def test_reemit(self):
        """/app's files (D111): a module gives back its .elf (a bundle's head too), every package
        its .pkg89 (a lone module's too). Their regions' bytes, manifest, imports and exports are
        the original's byte for byte; they install anywhere and run as the original; and what
        they install gives back the same files."""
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
                      ',', 'emit', 'textlib', self.tmp / 'e-textlib.elf', ',', 'emit', 'app1',
                      self.tmp / 'e-app1-head.elf', ',', 'emit', 'hotprog',
                      self.tmp / 'e-hot.pkg89', ',', 'emit', 'textlib',
                      self.tmp / 'e-nosuch.pkg89', host=True)
        self.assertIn('emit 0: relocs elf', out)
        self.assertIn('emit 0: app1 pkg89', out)
        self.assertIn('emit 0: textlib elf', out)
        self.assertIn('emit 0: app1 elf', out)
        self.assertIn('emit 0: hotprog pkg89', out)
        self.assertIn('emit -2: textlib pkg89', out)  # of app1's package, not one of its own
        with zipfile.ZipFile(self.tmp / 'e-hot.pkg89') as z:
            self.assertEqual(z.testzip(), None)
            self.assertEqual(z.namelist(), ['manifest', 'modules/hotprog.bin'])
            self.assertEqual(z.read('manifest').decode(), 'fw89-package=2\nname=hotprog\n'
                             'version=1.0\nsize=12288\nbin=modules/hotprog.bin\n')
            self.assertEqual(z.read('modules/hotprog.bin')[4:12], b'FW89APP3')
        for orig, again in ((self.relocs(), 'e-relocs.elf'), (hot, 'e-hot.elf'),
                            (textlib, 'e-textlib.elf')):
            self.same_module(orig.read_bytes(), (self.tmp / again).read_bytes())
        with zipfile.ZipFile(self.tmp / 'e-app1.pkg89') as z:
            self.assertEqual(z.testzip(), None)
            self.assertEqual(z.namelist(), ['manifest', 'modules/textlib.bin', 'modules/app1.bin',
                                            'share/motd.txt'])
            self.assertEqual(z.read('manifest').decode(), 'fw89-package=2\nname=app1\nversion=1.0'
                             '\nsize=24576\nbin=modules/textlib.bin\nbin=modules/app1.bin\nres=motd.txt\n')
            self.assertEqual(z.read('share/motd.txt'), motd.read_bytes())
            self.same_module(app1.read_bytes(), (self.tmp / 'e-app1-head.elf').read_bytes())
            (self.tmp / 'e-app1.bin').write_bytes(z.read('modules/app1.bin'))
            (self.tmp / 'e-textlib-pkg.bin').write_bytes(z.read('modules/textlib.bin'))
        # Into another area, at other places (a pad first): they run as the originals did.
        img2 = self.image('emit2')
        pad = self.build('pad1', 'pad.c', defines=['-DNAME="pad1"', '-DPAD=56000'])
        out = self.ok(img2, 'install', pad, ',', 'install', self.tmp / 'e-relocs.elf', ',',
                      'install', self.tmp / 'e-hot.elf', ',', 'install',
                      self.tmp / 'e-textlib-pkg.bin', 'app1', ',', 'install',
                      self.tmp / 'e-app1.bin', 'app1', ',', 'res', 'app1', f'motd.txt={motd}',
                      ',', 'run', 'relocs', 'first', ',', 'run', 'hotprog', 'a', 'b', ',', 'run',
                      'app1', ',', 'emit', 'relocs', self.tmp / 'f-relocs.elf', ',', 'emit',
                      'app1', self.tmp / 'f-app1.pkg89')
        self.assertIn('value 42\nbss 1 data 5\nthumb 1101 1102\nt2a 105\nrel32 1041 pc24 42 '
                      'tail 58\nargs 2 first\nexit 3', out)
        self.assertIn('hot 62 calls 2\nexit 0', out)
        self.assertIn('app1 42', out)
        self.assertEqual((self.tmp / 'f-relocs.elf').read_bytes(),
                         (self.tmp / 'e-relocs.elf').read_bytes())
        with zipfile.ZipFile(self.tmp / 'f-app1.pkg89') as new, zipfile.ZipFile(self.tmp / 'e-app1.pkg89') as old:
            self.assertIsNone(new.testzip())
            self.assertEqual(new.read('manifest'), old.read('manifest'))
            self.assertNotEqual(new.read('modules/app1.bin')[:4], old.read('modules/app1.bin')[:4])

    def fw89pkg(self, *args, check=True):
        return run(sys.executable, FW89PKG, *args, check=check)

    def test_package_catalog(self):
        catalog = self.tmp / 'listing.json'
        catalog.write_text('{"description":"Bücher","icon":12,"sdk_min":"0.90"}', encoding='utf-8')
        pkg = self.tmp / 'app.pkg89'
        both = self.tmp / 'all.pkg89'
        elf = self.relocs()
        for cmd, out, src in [('pkg', pkg, elf), ('collect', both, pkg)]:
            self.fw89pkg(cmd, '-o', out, '--name', 'demo', '--version', '1',
                         '--catalog', catalog, src)
            with zipfile.ZipFile(out) as z:
                self.assertEqual(z.namelist()[0], 'manifest')
                self.assertNotIn('catalog.json', z.namelist())
                manifest = z.read('manifest').decode().splitlines()
                self.assertIn('description=Bücher', manifest)
                self.assertIn('icon=12', manifest)
                self.assertIn('sdk-min=0.90', manifest)
            self.assertIn('Bücher', self.fw89pkg('info', out).stdout)
        for bad in ['{', '[]', '{"screens":["1x2"]}', '{"icon":true}', '{"platforms":["unknown"]}', '{"sdk_min":1}',
                    '{"name":"other"}', '{"sdk_min":"0.100","sdk_max":"0.90"}']:
            catalog.write_text(bad)
            r = self.fw89pkg('pkg', '-o', pkg, '--name', 'app', '--version', '1',
                             '--catalog', catalog, elf, check=False)
            self.assertNotEqual(r.returncode, 0)
            self.assertNotIn('Traceback', r.stderr)

    def test_sgold_screen_sizes(self):
        pkg = self.tmp / 'small.pkg89'
        self.fw89pkg('pkg', '-o', pkg, '--name', 'small', '--version', '1', self.relocs(),
                     '--platforms', 'sgold', '--screens', '130x130,128x160')
        with zipfile.ZipFile(pkg) as z:
            self.assertIn(b'platforms=sgold\nscreens=130x130,128x160\n', z.read('manifest'))
        self.assertIn('screens: 130x130,128x160', self.fw89pkg('info', pkg).stdout)

    def test_multiline_listing(self):
        out = self.tmp / 'demo.pkg89'
        args = ['pkg', '-o', out, '--name', 'demo', '--version', '1', self.relocs()]
        text = 'One\r\n\r\nname=Two\n'
        self.fw89pkg(*args, '--description', text, '--icon', '0', '--platforms', 'sgold2-240x320')
        with zipfile.ZipFile(out) as z:
            manifest = z.read('manifest').decode()
            self.assertIn('description=One\ndescription=\ndescription=name=Two\ndescription=\n', manifest)
            self.assertLess(manifest.index('bin='), manifest.index('description='))
            self.assertIn('icon=0\nplatforms=sgold2-240x320\n', manifest)
        self.assertIn('description: One\n\nname=Two\n\n', self.fw89pkg('info', out).stdout)
        r = self.fw89pkg(*args, '--description', 'ü' * 4096, check=False)
        self.assertIn('8192', r.stderr)

    def test_package_names(self):
        """The packer refuses a resource name that the phone's installer would."""
        textlib = self.build('textlib', 'textlib.c')
        motd = self.tmp / 'motd.txt'
        motd.write_text('x')
        for name, good in (('n' * 89, True), ('n' * 90, False), ('Ж' * 45, False)):
            r = self.fw89pkg('pkg', '-o', self.tmp / 'p.pkg89', '--name', 'p', '--version', '1',
                             '--res', f'{name}={motd}', textlib, check=good)
            self.assertEqual(r.returncode == 0, good, r.stderr)
        r = self.fw89pkg('pkg', '-o', self.tmp / 'p.pkg89', '--name', 'p', '--version', '1',
                         '--res', f'doc/motd.txt={motd}', textlib, check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('no subfolders', r.stderr)

    def test_resource_looks_like_module(self):
        """A resource can have a module's or a package's name."""
        textlib = self.build('textlib', 'textlib.c')
        data = self.tmp / 'data'
        data.write_text('x')
        out = self.tmp / 'r.pkg89'
        self.fw89pkg('pkg', '-o', out, '--name', 'r', '--version', '1', '--res', f'a.so={data}',
                     '--res', f'b.pkg89={data}', textlib)
        sys.path.insert(0, str(ROOT / 'tools/appstore'))
        import appstore
        items = appstore.items_of(out)
        self.assertEqual([i[0] for i in items], ['bin', 'res'])
        self.assertEqual([f[0] for f in items[1][2]], ['a.so', 'b.pkg89'])

    def test_package_crc(self):
        """The packer's CRCs are right, in a collection too, and the PC's installer refuses a
        package with one flipped bit in a stored or deflated member."""
        sys.path.insert(0, str(ROOT / 'tools/appstore'))
        import appstore
        pkg, both = self.tmp / 'crc.pkg89', self.tmp / 'crc-all.pkg89'
        self.fw89pkg('pkg', '-o', pkg, '--name', 'crc', '--version', '1', self.relocs())
        self.fw89pkg('collect', '-o', both, '--name', 'all', '--version', '1', pkg)
        bad = self.tmp / 'crc-bad.pkg89'
        for f, method in ((pkg, zipfile.ZIP_DEFLATED), (both, zipfile.ZIP_STORED)):
            with zipfile.ZipFile(f) as z:
                self.assertIsNone(z.testzip())
                m = next(i for i in z.infolist() if i.filename not in ('manifest', 'checksums'))
            self.assertEqual(m.compress_type, method)
            appstore.items_of(f)
            data = bytearray(f.read_bytes())
            data[m.header_offset + 30 + len(m.filename) + m.compress_size // 2] ^= 0x10
            bad.write_bytes(data)
            with self.assertRaises((zipfile.BadZipFile, zlib.error)):
                appstore.items_of(bad)

    def test_pc_install(self):
        """The PC's installer (storetool) puts a package into an erased image."""
        sys.path.insert(0, str(ROOT / 'tools/appstore'))
        import appstore
        note = self.tmp / 'note.txt'
        note.write_text('a resource')
        image = bytearray(b'\xff' * 0x80000)
        appstore.install(image, 0xA1000000, [(0xA1000000, len(image), 0x20000, False)], '', [],
                         extra=[('res', 'notes', f'note.txt={note}')])
        self.assertIn(b'a resource', image)

    def far_store(self, name, *cmds, fill=None):
        """storetool on 1 MiB of apps area on each side of 0xA1800000, where a branch from the hot
        window's start ends, with the core's functions in RAM as the phone's memcpy."""
        sys.path.insert(0, str(ROOT / 'tools/appstore'))
        import appstore
        img, core = self.tmp / f'{name}.img', self.tmp / 'far-core.txt'
        if not img.exists():
            img.write_bytes(b'\0' * (fill or 0) + b'\xff' * (0x200000 - (fill or 0)))
        core.write_text('core-version 0.44\ncore-id 1\ndata-window 0x9F000000 0x800000\n'
                        'hot-window 0x9F800000 0x400000\n'
                        + ''.join(f'export {n} {0xA8000000 + 16 * i:#x} 0\n'
                                  for i, n in enumerate(sorted(CORE))))
        p = run(appstore.storetool(), '--core', core, '--image', img, '--base', '0xA1700000',
                '--span', '0xA1700000:0x200000:0x20000', *cmds, check=False)
        return p.returncode, p.stdout + p.stderr

    def test_hot_code_stays_in_reach(self):
        """Hot code and the rest of its module branch to each other, 32 MiB at most: in a larger apps
        area the module goes where they reach, not where there is less to erase."""
        hot = self.build('hot', 'hot.c')

        def at(out, name):
            return int(re.search(rf'^module {name} .* at (\w+)', out, re.M).group(1), 16)
        ret, out = self.far_store('far', 'install', hot, ',', 'list', fill=0x100000)
        self.assertEqual(ret, 0, out)
        self.assertLess(at(out, 'hotprog'), 0xA1800000)

        # What fills the near part and has no hot code makes way, into the far one.
        pads = [self.build(f'far{i}', 'pad.c', defines=[f'-DNAME="far{i}"', '-DPAD=250000'])
                for i in range(5)]
        fill = [a for p in pads for a in ('install', p, ',')]
        ret, out = self.far_store('far-full', *fill, 'list')
        self.assertEqual(ret, 0, out)
        self.assertEqual(sum(at(out, f'far{i}') < 0xA1800000 for i in range(5)), 4, out)
        ret, out = self.far_store('far-full', 'install', hot, ',', 'list')
        self.assertEqual(ret, 0, out)
        self.assertLess(at(out, 'hotprog'), 0xA1800000)
        self.assertEqual({m[2] for m in modules(out.replace(' at ', ' bundle '))}, {'ready'})
        self.assertEqual(sum(at(out, f'far{i}') >= 0xA1800000 for i in range(5)), 2, out)

    def test_collection(self):
        """fw89pkg.py collect: many packages in one .pkg89, libraries first, a lone module as a
        package of its own; the PC's flasher takes it as those packages."""
        textlib, hot = self.build('textlib', 'textlib.c'), self.build('hot', 'hot.c')
        app = self.tmp / 'collected-app.pkg89'
        self.fw89pkg('pkg', '-o', app, '--name', 'relocs', '--version', '2', self.relocs())
        out = self.tmp / 'all.pkg89'
        args = ['collect', '-o', out, '--name', 'all', '--version', '1', '--title', 'All of it']
        self.fw89pkg(*args, hot, app, textlib)
        names = ['textlib', 'hotprog', 'relocs']
        with zipfile.ZipFile(out) as z:
            self.assertEqual(z.namelist(), ['manifest', *(f'{n}.pkg89' for n in names)])
            self.assertTrue(all(i.compress_type == zipfile.ZIP_STORED for i in z.infolist()))
            self.assertEqual(z.read('manifest').decode(), 'fw89-package=2\nname=all\nversion=1\n'
                             'title=All of it\nsize=32768\n' + ''.join(f'pkg={n}.pkg89\n' for n in names))
            self.assertEqual(z.read('relocs.pkg89'), app.read_bytes())
        self.assertIn('package textlib 1.0', self.fw89pkg('info', out).stdout)
        sys.path.insert(0, str(ROOT / 'tools/appstore'))
        import appstore
        self.assertEqual([i[2] for i in appstore.items_of(out)], names)
        for files, why in (((hot, hot), 'two packages named'), ((out,), 'is a collection')):
            p = self.fw89pkg(*args, *files, check=False)
            self.assertNotEqual(p.returncode, 0)
            self.assertIn(why, p.stderr)

    def test_sdk_limits(self):
        """--sdk-min and --sdk-max write the App store's limits."""
        out = self.tmp / 'limits.pkg89'
        both = self.tmp / 'limits-all.pkg89'
        head = 'fw89-package=2\nname=relocs\nversion=1\n'
        self.fw89pkg('pkg', '-o', out, '--name', 'relocs', '--version', '1', '--sdk-min', '0.71',
                     '--sdk-max', '0.100', self.relocs())
        with zipfile.ZipFile(out) as z:
            self.assertEqual(z.read('manifest').decode().split('length=')[0],
                             head + 'sdk-min=0.71\nsdk-max=0.100\napp=relocs\nsize=12288\nbin=modules/relocs.bin\n')
        self.assertIn('sdk-max: 0.100', self.fw89pkg('info', out).stdout)
        self.fw89pkg('collect', '-o', both, '--name', 'all', '--version', '1', '--sdk-max', '0.89',
                     out)
        with zipfile.ZipFile(both) as z:
            self.assertIn('\nsdk-max=0.89\n', z.read('manifest').decode())
        for limits, why in ((('--sdk-min', '1'), 'is not N.N'),
                            (('--sdk-min', '0.100', '--sdk-max', '0.90'), 'newer than')):
            p = self.fw89pkg('pkg', '-o', out, '--name', 'relocs', '--version', '1', *limits,
                             self.relocs(), check=False)
            self.assertNotEqual(p.returncode, 0)
            self.assertIn(why, p.stderr)

    def test_library_package_title(self):
        """Dependency order puts a different library before the one named for the package."""
        def library(name, title):
            return self.build(name, 'chain.c', defines=[f'-DLIB="{name}"', '-DVER="1.0"', f'-DFN={name}_fn'],
                              opts=['--title', title])

        first = library('a_helper', 'Helper')
        main = library('suite', 'Library suite')
        built, exported = (self.tmp / f'{name}.pkg89' for name in ('built', 'exported'))
        self.fw89pkg('pkg', '-o', built, '--name', 'suite', '--version', '1.0', first, main)
        self.ok(self.image('library-title'), 'install', first, 'suite', ',', 'install', main, 'suite',
                ',', 'emit', 'suite', exported, host=True)
        for path in (built, exported):
            with zipfile.ZipFile(path) as z:
                self.assertIn(b'\ntitle=Library suite\n', z.read('manifest'))

    def test_titles(self):
        """Friendly names (FW89_TITLE, --title), English only: checked by fw89pkg.py, the main
        module's in a package's manifest, kept by the store, and in the .pkg89 the store gives
        back. A "title.LANG" record is an unknown key: nothing shows or copies it."""
        textlib = self.build('textlib', 'textlib.c')
        app = self.build('titled', 'bundled.c', defines=['-DNAME="titled"'],
                         opts=['--lib', textlib, '--title', 'Bundled app'])
        self.assertIn('title: Bundled app\n', self.fw89pkg('info', app).stdout)
        # Sources with FW89_TITLE; options may add none twice.
        src = self.tmp / 'macro.c'
        src.write_text('#include <fw89/package.h>\nFW89_CONSOLE_PROGRAM("macro", "1.0");\n'
                       'FW89_TITLE("Macro tool");\nFW89_MANIFEST_RECORD("title.ru=Макро\\0");\n'
                       'int main(void) { return 0; }\n')
        obj = self.tmp / 'macro.o'
        self.fw89pkg('cc', '--sdk', self.sdk, '-c', src, '-o', obj)
        macro = self.tmp / 'macro.elf'
        self.fw89pkg('elf', '--sdk', self.sdk, '-o', macro, obj)
        info = self.fw89pkg('info', macro).stdout
        self.assertIn('title: Macro tool\n', info)
        self.assertNotIn('Макро', info)
        for opts, why in ((['--title', 'Again'], '"title" twice'),
                          (['--title', 'x', '--title-lang', 'ru=y'], 'unrecognized arguments'),
                          (['--title', 'x' * 96], '1-95 bytes'),
                          (['--title', 'two\nlines'], 'on one line')):
            p = self.fw89pkg('elf', '--sdk', self.sdk, '-o', self.tmp / 'bad.elf', *opts, obj,
                             check=False)
            self.assertNotEqual(p.returncode, 0, opts)
            self.assertIn(why, p.stderr)
        # A package takes its main module's (the program, not the library), or sets it there.
        pkg = self.tmp / 'titled.pkg89'
        self.fw89pkg('pkg', '-o', pkg, '--name', 'titled', '--version', '1.0', textlib, app)
        with zipfile.ZipFile(pkg) as z:
            self.assertEqual(z.read('manifest').decode().split('length=')[0], 'fw89-package=2\nname=titled\n'
                             'version=1.0\ntitle=Bundled app\napp=titled\nsize=16384\nbin=modules/textlib.bin\nbin=modules/titled.bin\n')
        mpkg = self.tmp / 'macro.pkg89'
        self.fw89pkg('pkg', '-o', mpkg, '--name', 'macro', '--version', '1.0', macro)
        with zipfile.ZipFile(mpkg) as z:
            self.assertEqual(z.read('manifest').decode().split('length=')[0], 'fw89-package=2\nname=macro\n'
                             'version=1.0\ntitle=Macro tool\napp=macro\nsize=8192\nbin=modules/macro.bin\n')
        renamed = self.tmp / 'renamed.pkg89'
        self.fw89pkg('pkg', '-o', renamed, '--name', 'titled', '--version', '1.0',
                     '--title', 'Renamed', textlib, app)
        with zipfile.ZipFile(renamed) as z:
            self.assertIn('\ntitle=Renamed\napp=titled\nsize=', z.read('manifest').decode())
            self.assertIn(b'title=Renamed\0', z.read('modules/titled.bin'))
        info = self.fw89pkg('info', renamed).stdout
        self.assertIn('title: Renamed\n', info)
        self.assertNotIn('Bundled app', info)
        # Untitled: no lines (backward compatible).
        plain = self.tmp / 'plain.pkg89'
        self.fw89pkg('pkg', '-o', plain, '--name', 'textlib', '--version', '1.0', textlib)
        with zipfile.ZipFile(plain) as z:
            self.assertNotIn('title', z.read('manifest').decode())
        # The store keeps them and gives the English one only.
        img = self.image('titles')
        out = self.ok(img, 'install', textlib, 'titled', ',', 'install', app, 'titled', ',',
                      'install', macro, ',', 'title', 'titled', ',', 'title', 'macro', ',',
                      'title', 'textlib', ',', 'emit', 'titled', self.tmp / 'e-titled.pkg89', ',',
                      'emit', 'macro', self.tmp / 'e-macro.pkg89', host=True)
        self.assertIn('title titled: Bundled app\ntitle macro: Macro tool\n'
                      'title textlib: (none)\n', out)
        with zipfile.ZipFile(self.tmp / 'e-titled.pkg89') as z:
            self.assertEqual(z.testzip(), None)
            self.assertEqual(z.read('manifest').decode(), 'fw89-package=2\nname=titled\n'
                             'version=1.0\ntitle=Bundled app\nsize=16384\nbin=modules/textlib.bin\nbin=modules/titled.bin\n')
        with zipfile.ZipFile(self.tmp / 'e-macro.pkg89') as z:
            self.assertRegex(z.read('manifest').decode(), r'\ntitle=Macro tool\nsize=\d+\nbin=modules/macro.bin\n')

    def test_reemit_after_move_and_relink(self):
        """A module's .elf is the same after compaction moved its record and after a new core
        relinked it: the words are rebased, the addends stay."""
        img = self.image('emit-move')
        pads = {i: self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
                for i in (0, 2, 3, 4, 5)}
        args = ['install', pads[0], ',', 'install', self.relocs(), ',', 'install',
                self.build('hot', 'hot.c'), ',']
        for i in (2, 3, 4, 5):
            args += ['install', pads[i], ',']
        out = self.ok(img, *args, 'list', ',', 'emit', 'relocs', self.tmp / 'm0.elf', ',', 'emit',
                      'hotprog', self.tmp / 'm0-hot.elf')

        def at(out, name):
            return next(int(line.split(' at ')[1].split()[0], 16) for line in out.splitlines()
                        if line.startswith(f'module {name} '))
        was = at(out, 'relocs')
        big = self.build('big', 'pad.c', defines=['-DNAME="big"', '-DPAD=150000'])
        out = self.ok(img, 'uninstall', 'pad0', ',', 'uninstall', 'pad2', ',', 'uninstall', 'pad4',
                      ',', 'install', big, ',', 'list', ',', 'run', 'relocs', 'first', ',', 'emit',
                      'relocs', self.tmp / 'm1.elf', ',', 'emit', 'hotprog',
                      self.tmp / 'm1-hot.elf')
        self.assertIn('install 0: big 1.0 installed', out)
        self.assertNotEqual(at(out, 'relocs'), was, 'relocs moved')
        self.assertIn('value 42\nbss 1 data 5\nthumb 1101 1102\nt2a 105\nrel32 1041 pc24 42 '
                      'tail 58\nargs 2 first\nexit 3', out)
        out = self.ok(img, 'run', 'relocs', 'first', ',', 'emit', 'relocs', self.tmp / 'm2.elf',
                      ',', 'emit', 'hotprog', self.tmp / 'm2-hot.elf', core=2, relink=True)
        self.assertIn('value 43', out)
        for f in ('m1.elf', 'm2.elf'):
            self.assertEqual((self.tmp / f).read_bytes(), (self.tmp / 'm0.elf').read_bytes(), f)
        for f in ('m1-hot.elf', 'm2-hot.elf'):
            self.assertEqual((self.tmp / f).read_bytes(), (self.tmp / 'm0-hot.elf').read_bytes(), f)
        self.same_module(self.relocs().read_bytes(), (self.tmp / 'm2.elf').read_bytes())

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
        """AGAIN, a module /app gave back, is ORIG as built (D131 "Reading /app"): every byte
        that no relocation touches is the same; an import's word holds the addend ORIG has; a
        word aimed at the module's own region holds its offset there, relocated against the
        region's section; a branch inside a region (which no relocation in the store keeps) is
        linked, and so is a word aimed at an absolute address; and the two link the same at any
        place."""
        a, b = elf32.Elf(orig), elf32.Elf(again)
        (ra, at_a), (rb, at_b) = self.regions(a), self.regions(b)
        # The store keeps whole words of a region.
        ra = [bytes(x) + bytes(-len(x) % 4) for x in ra]
        # The data region's zeros at its end are .bss in either.
        self.assertEqual([len(x) for x in ra], [len(x) for x in rb], 'region sizes')
        sa, sb = sites(a, at_a), sites(b, at_b)
        for k, (t, sym) in sb.items():
            self.assertIn(k, sa, f'a relocation at {k} that the original lacks')
            self.assertEqual(t, sa[k][0], f'the type at {k}')
        word = (lambda regs, k: int.from_bytes(regs[k[0]][k[1]:k[1] + 4], 'little'))
        touched = set()
        for k, (t, sym) in sa.items():
            touched.add(k)
            if t in (R_NONE, R_V4BX):
                self.assertNotIn(k, sb, f'{k}: kept a relocation that changes nothing')
                continue
            tgt = None if not sym.defined else at_a.get(sym.shndx, (None,))[0]
            if not sym.defined:
                self.assertIn(k, sb, f'{k}: the call or pointer to {sym.name}')
                self.assertEqual(sb[k][1].name, sym.name, f'{k}: the import')
                self.assertEqual(word(rb, k), word(ra, k), f'{k}: the word for {sym.name}')
            elif t in PCREL and tgt == k[0]:
                self.assertNotIn(k, sb, f'{k}: a branch inside its region')
            elif t not in PCREL and tgt is None:
                self.assertNotIn(k, sb, f'{k}: a pointer to an absolute address')
                self.assertEqual(word(rb, k), (sym.value + addend(t, word(ra, k))) & M32, str(k))
            else:
                self.assertIn(k, sb, f'{k}: a relocation the store keeps')
                if t not in PCREL:
                    s = sb[k][1]
                    self.assertEqual((s.type, at_b.get(s.shndx, (None,))[0]), (STT_SECTION, tgt),
                                     f'{k}: against the section of region {tgt}')
                    self.assertEqual(word(rb, k), (at_a[sym.shndx][1] + sym.value +
                                                   addend(t, word(ra, k))) & M32, str(k))
        for r in range(3):
            x, y = bytearray(ra[r]), bytearray(rb[r])
            for rr, o in touched:
                if rr == r:
                    x[o:o + 4] = y[o:o + 4] = bytes(4)
            self.assertEqual(x, y, f'region {r} past its relocated words')
        for bases in PLACES:
            self.assertEqual(link(a, ra, at_a, bases), link(b, rb, at_b, bases),
                             f'the two linked at {bases[0]:#x}')
        for name in ('.fw89.manifest', '.fw89.imports', '.fw89.exports'):
            sa, sb = a.section(name), b.section(name)
            self.assertEqual(sa.data if sa else b'', sb.data if sb else b'', name)

        def placed(elf, at):
            return sorted((n, at[s.shndx][0], at[s.shndx][1] + s.value)
                          for n, s in elf.globals().items() if s.shndx in at)
        self.assertEqual([g for g in placed(a, at_a) if g[0] in b.globals()], placed(b, at_b))
        self.assertEqual(a.undefined(), b.undefined())

    def test_power_cut_at_every_write(self):
        """Each operation cut at each of its writes: mounts, old or new, and then succeeds, also
        when a start sums only the records the last one didn't find whole."""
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
        work, listed, known = (self.tmp / n for n in ('cut.img', 'cut-base.known', 'cut.known'))
        self.ok(base, 'list', host=True, known=listed)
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
                shutil.copyfile(listed, known)
                p = self.store(work, *args, host=True, cut=cut, known=known, **kw)
                self.assertEqual(p.returncode, 77, f'{what} cut {cut}: {p.stdout}{p.stderr}')
                p = self.store(work, 'list', host=True, known=known)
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

    def places(self, out):
        return {line.split()[1]: int(line.split(' at ')[1].split()[0], 16)
                for line in out.splitlines() if line.startswith('module ')}

    def evacuation(self, name, host=False):
        """A store whose second span holds what must move, its first one with room in pieces only."""
        img = self.image(name)
        pads = [self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
                for i in range(4)]
        pair = self.build('pair', 'pad.c', defines=['-DNAME="pair"', '-DPAD=109000'])
        self.ok(img, 'install', pads[0], ',', 'install', pads[1], ',', 'install', pads[2], ',',
                'install', pads[3], ',', 'install', pair, ',', 'uninstall', 'pad0', ',',
                'uninstall', 'pad2', host=host)
        return img

    def test_evacuate(self):
        """Everything goes below the end of a shorter area, whatever has to make way for it."""
        img = self.evacuation('evacuate')
        out = self.ok(img, 'list', ',', 'evacuate', 0x40000, ',', 'list', ',', 'run', 'pad1', ',',
                      'run', 'pad3', ',', 'run', 'pair')
        self.assertIn('evacuate 0', out)
        names = ['pad1', 'pad3', 'pair']
        for n in names:
            self.assertIn(f'{n} p 3 0', out)
        out = self.ok(img, 'list', ',', 'run', 'pair', area=0x40000)
        self.assertEqual([m[0] for m in modules(out)], names)
        self.assertIn('pair p 3 0', out)
        # Again: nothing to do.
        out = self.ok(img, 'evacuate', 0x40000, host=True)
        self.assertIn('evacuate 0 fits', out)
        self.assertTrue(out.endswith('writes 0\n'), out)

    def test_evacuate_relinks_users(self):
        """A library that moves takes its users along, below the limit too; what waits for a
        library moves as it is."""
        img = self.image('evacuate-users')
        lib = self.build('padded-lib', 'lib.c', defines=['-DPAD=56000'])
        user = self.build('padded-lib-user', 'user.c', defines=['-DUSER_NEEDS="1.2"', '-DPAD=20000'],
                          opts=['--lib', lib])
        other = self.build('textlib', 'textlib.c')
        out = self.ok(img, 'install', lib, ',', 'install', user, ',', 'install', other, ',', 'list',
                      readonly=0)
        self.assertTrue(all(a >= 0x40000 for a in self.places(out).values()), out)
        out = self.ok(img, 'evacuate', 0x40000, ',', 'list', ',', 'run', 'user')
        self.assertIn('evacuate 0 fits 1', out)
        self.assertIn('lib 42 1', out)
        out = self.ok(img, 'list', ',', 'run', 'user', area=0x40000)
        self.assertEqual({m[2] for m in modules(out)}, {'ready'}, out)
        self.assertEqual(len(modules(out)), 3)
        self.assertIn('lib 42 1', out)
        waiting = self.image('evacuate-waiting')
        self.ok(waiting, 'install', user, readonly=0)
        out = self.ok(waiting, 'evacuate', 0x40000, ',', 'install', lib, ',', 'run', 'user')
        self.assertIn('lib 42 1', out)

    def test_evacuate_without_room(self):
        """Too much for the shorter area: an error, and everything still there and running."""
        img = self.image('evacuate-full')
        args = []
        for i in range(5):
            args += ['install', self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"',
                                                                        '-DPAD=56000']), ',']
        before = modules(self.ok(img, *args, 'list'))
        out = self.ok(img, 'evacuate', 0x40000, ',', 'list', ',', 'run', 'pad4')
        self.assertIn('evacuate -28 fits 0: no room for pad', out)
        self.assertEqual(modules(out), before)
        self.assertIn('pad4 p 3 0', out)
        self.assertEqual(modules(self.ok(img, 'list')), before)
        out = self.ok(img, 'open', 'pad0', ',', 'evacuate', 0x50000)
        self.assertIn('evacuate -16', out)

    def test_evacuate_cut(self):
        """Cut at each write: every package is there at the next start, and doing it again works."""
        base = self.evacuation('evacuate-cut', host=True)
        work = self.tmp / 'evacuate-work.img'
        want = [m[:2] for m in modules(self.ok(base, 'list', host=True))]
        shutil.copyfile(base, work)
        total = int(self.ok(work, 'evacuate', 0x40000, host=True).split('writes ')[-1])
        self.assertGreater(total, 0)
        for late in (False, True):
            for cut in range(total):
                shutil.copyfile(base, work)
                p = self.store(work, 'evacuate', 0x40000, host=True, cut=cut, late=late)
                self.assertEqual(p.returncode, 77, p.stdout + p.stderr)
                out = self.ok(work, 'list', ',', 'evacuate', 0x40000, host=True)
                self.assertEqual([m[:2] for m in modules(out)], want, f'cut {cut}: {out}')
                self.assertIn('evacuate 0', out, f'cut {cut}')
                out = self.ok(work, 'list', host=True, area=0x40000)
                self.assertEqual([m[:2] for m in modules(out)], want, f'cut {cut}: {out}')

    def flashed(self, name, new, old, size=0x40000):
        """OLD's phone after a PC wrote NEW's first SIZE bytes."""
        img = self.image(name)
        a, b = new.read_bytes(), old.read_bytes()
        img.write_bytes(a[:size] + b[size:])
        return img

    def test_stamp(self):
        """Packages a PC flashed win over the copies an older one left above the file, whatever
        their numbers; so does what the phone installs after that."""
        pad = [self.build(f'stamp{v}', 'pad.c', defines=['-DNAME="stamped"', f'-DPAD={v}'])
               for v in (5000, 9000)]
        extra = self.build('pad1', 'pad.c', defines=['-DNAME="pad1"', '-DPAD=56000'])
        old = self.image('stamp-old')
        self.ok(old, 'stamp', 1, ',', *(['install', extra, ',', 'uninstall', 'pad1', ','] * 5),
                'install', pad[0], ',', 'install', extra, readonly=0)
        new = self.image('stamp-new')
        self.ok(new, 'stamp', 2, ',', 'install', pad[1])
        out = self.ok(self.flashed('stamp-plain', new, old), 'list', host=True)
        self.assertGreaterEqual(self.places(out)['stamped'], 0x40000, 'without a stamp the old one wins')
        img = self.flashed('stamp', new, old)
        out = self.ok(img, 'list', ',', 'run', 'stamped', ',', 'run', 'pad1', flashed_to=0x40000)
        self.assertLess(self.places(out)['stamped'], 0x40000, out)
        self.assertEqual([m[0] for m in modules(out)], ['pad1', 'stamped'])
        self.assertIn('pad1 p 3 0', out)
        # The phone's own update of it, with the present stamp, is the newest again.
        out = self.ok(img, 'install', pad[0], ',', 'list', flashed_to=0x40000)
        first = self.places(out)['stamped']
        self.assertEqual(self.places(self.ok(img, 'list', flashed_to=0x40000))['stamped'], first)
        self.assertEqual(modules(self.ok(img, 'list', flashed_to=0x40000)), modules(out))

    def test_long_file(self):
        """A file that goes on above the place where the phone looks for its stamp and ends after its
        last block, over what older ones and another firmware left: every package of the file counts,
        and of what lies above it only whole packages that the file doesn't have."""
        def pads(version, names):
            return [w for n in names for w in ('install', self.build(
                f'{n}-{version}', 'pad.c', defines=[f'-DNAME="{n}"', f'-DPAD={24000 + version}']), ',')]
        names = [f'pad{i}' for i in range(7)]
        old, new = self.image('long-old'), self.image('long-new')
        self.ok(old, 'stamp', 1, ',', *pads(0, [*names, 'gone']), *pads(1, ['own', *names[:3]]), 'list')
        self.ok(new, 'stamp', 2, ',', *pads(2, names), 'list')
        size, stamp = 0x40000, 0x20000
        self.assertEqual(new.read_bytes()[size:].strip(b'\xff'), b'', 'the file ends there')
        self.assertTrue(new.read_bytes()[0x30000:size].strip(b'\xff'), 'but not before')
        self.assertEqual({n for n, at in self.places(self.ok(old, 'list', host=True)).items() if at >= size},
                         {'own', *names[:3]}, 'the old copies')
        for name, after in (('records', old.read_bytes()), ('code', bytes(range(251)) * 0x2000)):
            left = self.image(f'long-{name}-old')
            left.write_bytes(after[:old.stat().st_size].ljust(old.stat().st_size, b'\x5a'))
            img = self.flashed(f'long-{name}', new, left, size)
            out = self.ok(img, 'list', flashed_to=stamp)
            here = self.places(out)
            self.assertEqual('own' in here, name == 'records', out)
            self.assertEqual(set(here) - {'own'}, set(names), out)
            self.assertTrue(all(here[n] < size for n in names), out)
            self.assertFalse([m for m in modules(out) if m[2] != 'ready'], out)
            # What it can't read is free, erased before use.
            out = self.ok(img, *pads(3, ['more']), 'list', flashed_to=stamp)
            self.assertEqual(set(self.places(out)) - {'own'}, {*names, 'more'}, out)
            self.assertEqual(modules(self.ok(img, 'list', flashed_to=stamp)), modules(out))

    def test_stamp_provider(self):
        """An app left above the file whose library's number another file used for another copy of
        it: linked again, not run against the wrong addresses."""
        pad = self.build('pad1', 'pad.c', defines=['-DNAME="pad1"', '-DPAD=56000'])
        old = self.image('provider-old')
        self.ok(old, 'stamp', 1, ',', 'install', self.lib())
        self.ok(old, 'install', self.user(), readonly=0, flashed_to=0x40000)
        new = self.image('provider-new')
        shifted = self.build('shifted-lib', 'lib.c', defines=['-DPAD=30000'])
        self.ok(new, 'stamp', 2, ',', 'install', shifted, ',', 'install', pad)
        img = self.flashed('provider', new, old)
        out = self.ok(img, 'list', flashed_to=0x40000)
        self.assertIn(('user', '1.0', 'stale'), modules(out))
        out = self.ok(img, 'list', ',', 'run', 'user', flashed_to=0x40000, relink=True)
        self.assertIn('lib 42 1', out)

    def test_known_records(self):
        """A start sums only the records the last one didn't list; an erase removes the list first,
        so that a removed record that a cut erase brings back, damaged, is found out."""
        img, known = self.image('known'), self.tmp / 'known.list'
        pads = [self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
                for i in range(6)]
        new = self.build('new', 'pad.c', defines=['-DNAME="new"', '-DPAD=56000'])

        def summed(out):
            return int(re.search(r'summed (\d+)', out)[1])

        def install(elves):
            return [w for p in elves for w in ('install', p, ',')]
        self.ok(img, *install(pads[:4]), 'list', host=True)
        self.assertEqual(summed(self.ok(img, 'list', host=True, known=known)), 4)
        self.assertEqual(summed(self.ok(img, *install(pads[4:]), 'list', host=True, known=known)), 0)
        self.assertEqual(summed(self.ok(img, 'list', host=True, known=known)), 0)
        # The list of a store with other records in those places.
        words = bytearray(known.read_bytes())
        words[8] ^= 1
        known.write_bytes(words)
        self.assertEqual(summed(self.ok(img, 'list', host=True, known=known)), 1)
        self.ok(img, 'uninstall', 'pad2', host=True, known=known)
        self.assertTrue(known.exists())
        p = self.store(img, 'install', new, host=True, cut=0, known=known)
        self.assertEqual(p.returncode, 77, p.stdout + p.stderr)
        self.assertFalse(known.exists())
        self.assertEqual(summed(self.ok(img, 'list', host=True, known=known)), 5)

    def big(self, version, mark, pad=190000):
        return self.build(f'big-{version}', 'big.c',
                          defines=[f'-DVER="{version}"', f'-DMARK={mark}', f'-DPAD={pad}'])

    def in_place_base(self, name, host=False):
        """A big library, its user and small packages in the blocks at its ends."""
        img = self.image(name)
        small = [self.build(f'small{i}', 'pad.c', defines=[f'-DNAME="small{i}"', '-DPAD=9000'])
                 for i in range(3)]
        caller = self.build('caller', 'big.c', defines=['-DCALLER'],
                            opts=['--lib', self.big('1.0', 1)])
        self.ok(img, 'install', small[0], ',', 'install', self.big('1.0', 1), ',', 'install',
                small[1], ',', 'install', caller, ',', 'install', small[2], host=host)
        return img, caller

    def test_big_module_is_updated_in_place(self):
        img, caller = self.in_place_base('in-place')

        def at(name):
            return re.search(rf'^module {name} .* seq (\d+) at (\w+) size (\d+)',
                             self.ok(img, 'list'), re.M).groups()
        place, user = at('big')[1:], at('caller')
        out = self.ok(img, 'install', self.big('1.1', 2), ',', 'list', ',', 'run', 'caller')
        self.assertIn(('big', '1.1', 'ready'), modules(out))
        self.assertIn('mark 200 201', out)
        self.assertIn('erased 2 of 2', out)
        self.assertEqual(at('big')[1:], place)
        self.assertEqual(at('caller'), user)
        self.assertIn('writes 0\n', self.ok(img, 'install', self.big('1.1', 2), ',', 'install',
                                            caller))
        for i in range(3):
            self.assertIn(f'small{i}', self.ok(img, 'run', f'small{i}'))
        # A smaller one leaves the record its pages; it still counts as installed.
        self.ok(img, 'install', self.big('1.2', 3, 186000), ',', 'run', 'caller')
        self.assertIn('writes 0\n', self.ok(img, 'install', self.big('1.2', 3, 186000)))
        # Nothing is written over a module in use.
        out = self.store(img, 'open', 'caller', ',', 'install', self.big('1.1', 2)).stdout
        self.assertIn('close it first', out)
        self.assertIn('writes 0\n', out)

    def test_power_cut_in_an_update_in_place(self):
        """The other modules stay whatever happens, and the library installs again."""
        base, _ = self.in_place_base('in-place-cut', host=True)
        work, known = self.tmp / 'in-place-work.img', self.tmp / 'in-place.known'
        new, others = self.big('1.1', 2), {'small0', 'small1', 'small2', 'caller'}
        shutil.copyfile(base, work)
        total = int(self.ok(work, 'install', new, host=True).split('writes ')[-1])
        self.assertGreater(total, 0)
        lost = 0
        for late in (False, True):
            for cut in range(total):
                shutil.copyfile(base, work)
                known.unlink(missing_ok=True)
                self.ok(work, 'list', host=True, known=known)
                p = self.store(work, 'install', new, host=True, cut=cut, late=late,
                               known=known)
                self.assertEqual(p.returncode, 77, f'cut {cut}: {p.stdout}{p.stderr}')
                now = modules(self.ok(work, 'list', host=True, known=known))
                self.assertLessEqual(others, {n for n, _, _ in now}, f'cut {cut}: {now}')
                big = [m for m in now if m[0] == 'big']
                self.assertIn(big, ([], [('big', '1.0', 'ready')], [('big', '1.1', 'ready')]))
                lost += not big
                now = modules(self.ok(work, 'install', new, ',', 'list', host=True))
                self.assertEqual({(n, s) for n, _, s in now},
                                 {(n, 'ready') for n in others | {'big'}}, f'cut {cut}')
                self.assertIn(('big', '1.1', 'ready'), now)
        self.assertGreater(lost, 0)

    def relink_base(self, name, host=False):
        """A package with a library too big for a second copy, its words that change in several erase
        blocks, and the program that uses it; small packages in the blocks at its ends."""
        img, files = self.image(name), self.tmp / f'{name}.files'
        shutil.rmtree(files, ignore_errors=True)
        files.mkdir()
        small = [self.build(f'small{i}', 'pad.c', defines=[f'-DNAME="small{i}"', '-DPAD=9000'])
                 for i in range(3)]
        spread = self.build('spread', 'spread.c')
        reader = self.build('reader', 'spread.c', defines=['-DCALLER'], opts=['--lib', spread])
        self.ok(img, 'install', small[0], ',', 'install', spread, 'duo', ',', 'install', small[1],
                ',', 'install', reader, 'duo', ',', 'install', small[2], host=host, fixed=True)
        return img, files

    def test_relink_without_room_for_a_copy(self):
        img, files = self.relink_base('no-room')
        new = dict(core=2, fixed=True)
        before = self.ok(img, 'list', ',', 'run', 'reader', fixed=True)
        self.assertIn('sum 123', before)
        out = self.ok(img, 'relink', ',', 'list', **new)
        self.assertIn('relink -28', out)
        self.assertIn(('spread', '1.0', 'stale'), modules(out))
        # Something in a block to be written runs: nothing is.
        old = img.read_bytes()
        out = self.ok(img, 'open', 'small0', ',', 'relink', files=files, **new)
        self.assertIn('relink -16 small0 is in use', out)
        self.assertEqual(img.read_bytes(), old)
        self.assertEqual(list(files.iterdir()), [])
        out = self.ok(img, 'relink', ',', 'list', ',', 'run', 'reader', files=files, **new)
        self.assertIn('relink 0', out)
        self.assertIn('sum 126', out)
        self.assertEqual({s for _, _, s in modules(out)}, {'ready'})
        self.assertEqual(self.places(out), self.places(before))
        self.assertEqual(list(files.iterdir()), [])
        out = self.ok(img, 'list', relink=True, files=files, **new)
        self.assertEqual({s for _, _, s in modules(out)}, {'ready'})
        self.assertIn('writes 0\n', out)
        for i in range(3):
            self.assertIn(f'small{i}', self.ok(img, 'run', f'small{i}', **new))
        out = self.ok(img, 'run', 'reader', fixed=True, relink=True, files=files)
        self.assertIn('sum 123', out)

    def test_relink_in_place_without_room_for_its_files(self):
        """Nothing is written then, and "needs" is enough."""
        img, files = self.relink_base('no-file-room', host=True)
        new = dict(host=True, core=2, fixed=True, files=files)
        self.ok(img, 'relink', **(new | {'files': None}))  # the small ones
        old = img.read_bytes()
        needs = int(re.search(r'needs (\d+)', self.ok(img, 'needs', 'spread', **new))[1])
        self.assertLess(needs, 0x10000 + 2048)
        for room in 0, 1000, 0x10000:
            out = self.ok(img, 'relink', ',', 'list', room=room, **new)
            self.assertIn('relink -28 no room for the files', out)
            self.assertIn(('spread', '1.0', 'stale'), modules(out))
            self.assertEqual(img.read_bytes(), old)
            self.assertEqual([f.name for f in files.iterdir() if f.suffix != '.tmp'], [])
        out = self.ok(img, 'relink', ',', 'list', room=needs, **new)
        self.assertEqual({s for _, _, s in modules(out)}, {'ready'})
        # A module in flash that isn't written needs room for a copy.
        img, files = self.relink_base('no-room-ro', host=True)
        out = self.ok(img, 'relink', ',', 'list', ',', 'needs', 'spread', readonly=0,
                      **(new | {'files': files}))
        self.assertIn(('spread', '1.0', 'stale'), modules(out))
        size = re.search(r'^module spread .* size (\d+)', out, re.M)[1]
        self.assertIn(f'needs {size}', out)

    def test_relink_in_place_cut_or_failed(self):
        """After a power cut or an error at any write everything is still installed, nothing opens
        half linked, and the next start finishes."""
        base, files = self.relink_base('in-place-relink', host=True)
        work, known = self.tmp / 'relink-work.img', self.tmp / 'relink.known'
        new = dict(host=True, core=2, fixed=True, files=files)
        shutil.copyfile(base, work)
        out = self.ok(work, 'relink', ',', 'list', **new)
        places, total = self.places(out), int(out.split('writes ')[-1])
        at, size = places['spread'], int(re.search(r'^module spread .* size (\d+)', out, re.M)[1])
        code = slice(at + 4096, at + size)
        linked = work.read_bytes()[code]
        names = {n for n, _, _ in modules(out)}
        self.assertEqual({s for _, _, s in modules(out)}, {'ready'})
        pending = 0
        for how in 'early', 'late', 'fail':
            for cut in range(total):
                shutil.rmtree(files)
                files.mkdir()
                shutil.copyfile(base, work)
                known.unlink(missing_ok=True)
                self.ok(work, 'list', known=known, **new)
                if how == 'fail':
                    p = self.store(work, 'fail', cut, ',', 'relink', ',', 'list', known=known, **new)
                    self.assertEqual(p.returncode, 0, f'fail {cut}: {p.stdout}{p.stderr}')
                    self.assertLessEqual({n for n, _, _ in modules(p.stdout)}, names, f'fail {cut}')
                else:
                    p = self.store(work, 'relink', known=known, cut=cut, late=how == 'late', **new)
                    self.assertEqual(p.returncode, 77, f'{how} {cut}: {p.stdout}{p.stderr}')
                out = self.ok(work, 'list', ',', 'emit', 'duo', self.tmp / 'duo.pkg89', known=known,
                              **new)
                now = {n: s for n, _, s in modules(out)}
                self.assertEqual(set(now), names, f'{how} {cut}: {out}')
                if now['spread'] == 'ready':
                    self.assertEqual(work.read_bytes()[code], linked, f'{how} {cut}')
                half = (files / 'words').exists()
                pending += half
                self.assertEqual('emit -5' in out, half, f'{how} {cut}: {out}')
                out = self.ok(work, 'list', relink=True, known=known, **new)
                self.assertEqual({(n, s) for n, _, s in modules(out)}, {(n, 'ready') for n in names},
                                 f'{how} {cut}: {out}')
                self.assertEqual(self.places(out)['spread'], at)
                self.assertEqual(work.read_bytes()[code], linked, f'{how} {cut}')
                self.assertFalse((files / 'words').exists() or (files / 'block').exists())
                self.assertIn('writes 0\n', self.ok(work, 'list', relink=True, **new))
        self.assertGreater(pending, 20)

    def test_block_of_a_cut_relink_refused(self):
        """When the start can't write the block again, or remove its file, the other modules are still
        listed and nothing is written until the next start, which does it."""
        base, files = self.relink_base('relink-refused', host=True)
        work, known = self.tmp / 'refused.img', {n for n in self.places(self.ok(base, 'list', host=True))}
        new = dict(host=True, core=2, fixed=True, files=files)
        cut = 0
        while not (files / 'block').exists():
            shutil.copyfile(base, work)
            self.assertEqual(self.store(work, 'relink', cut=cut, **new).returncode, 77)
            cut += 1
        flash, left = work.read_bytes(), {f.name: f.read_bytes() for f in files.iterdir()}
        refused = 0
        for n in range(20):
            work.write_bytes(flash)
            for name, data in left.items():
                (files / name).write_bytes(data)
            out = self.ok(work, 'list', ',', 'relink', fail=n, **new)
            # Later ones refuse a write of the relink that follows, in its next block.
            if (files / 'block').exists() and (files / 'block').read_bytes() == left['block']:
                refused += 1
                self.assertIn('relink -5', out)
                states = {m: s for m, _, s in modules(out)}
                self.assertIn('small2', states, f'fail {n}')
                self.assertIn(states.get('spread'), (None, 'stale'), f'fail {n}')
            out = self.ok(work, 'list', relink=True, **new)
            self.assertEqual({(m, s) for m, _, s in modules(out)}, {(m, 'ready') for m in known},
                             f'fail {n}: {out}')
            self.assertEqual([f for f in files.iterdir() if f.suffix != '.tmp'], [])
        self.assertGreater(refused, 10)  # the erase, each page and the file's end

    def test_area_changed_after_a_cut_relink(self):
        """What a relink had left to do is dropped when a PC wrote the area since, and when the
        module is uninstalled or installed again."""
        base, files = self.relink_base('relink-changed', host=True)
        work, other = self.tmp / 'changed.img', self.image('changed-other')
        new = dict(host=True, core=2, fixed=True, files=files)
        small = [self.build(f'other{i}', 'pad.c', defines=[f'-DNAME="other{i}"', '-DPAD=9000'])
                 for i in range(3)]
        self.ok(other, 'install', small[0], ',', 'install', self.mods['spread'], ',', 'install',
                small[1], ',', 'install', self.mods['reader'], ',', 'install', small[2], host=True)
        shutil.copyfile(base, work)
        total = int(self.ok(work, 'relink', **new).split('writes ')[-1])
        for cut in range(total):
            shutil.rmtree(files)
            files.mkdir()
            shutil.copyfile(base, work)
            self.assertEqual(self.store(work, 'relink', cut=cut, **new).returncode, 77)
            left, flash = self.tmp / 'left.files', self.tmp / 'left.img'
            shutil.rmtree(left, ignore_errors=True)
            shutil.copytree(files, left)
            shutil.copyfile(work, flash)
            shutil.copyfile(other, work)
            out = self.ok(work, 'list', ',', 'relink', ',', 'list', **new)
            self.assertEqual({n for n, _, _ in modules(out)},
                             {'other0', 'spread', 'other1', 'reader', 'other2'}, f'cut {cut}')
            self.assertEqual({s for _, _, s in modules(out.split('relink 0')[1])}, {'ready'},
                             f'cut {cut}: {out}')
            for args, there in ((['uninstall-users', 'spread'], False),
                                (['install', self.mods['spread'], 'duo'], True)):
                shutil.rmtree(files)
                shutil.copytree(left, files)
                shutil.copyfile(flash, work)
                self.ok(work, *args, **new)
                out = self.ok(work, 'list', relink=True, **new)
                self.assertEqual({s for _, _, s in modules(out)}, {'ready'}, f'cut {cut}: {out}')
                self.assertEqual('spread' in self.places(out), there, f'cut {cut}: {out}')
                self.assertEqual(self.places(out).keys() - {'spread', 'reader'},
                                 {'small0', 'small1', 'small2'}, f'cut {cut}: {out}')

    def test_files_are_updated_in_place(self):
        img, a, b = self.image('files-in-place'), self.tmp / 'a.bin', self.tmp / 'b.bin'
        a.write_bytes(bytes(i * 7 & 255 for i in range(150000)))
        b.write_bytes(b'b' * 40000)
        files = ['res', 'files', f'a.bin={a}', f'b.bin={b}']
        self.ok(img, *files)
        b.write_bytes(b'b' * 39999 + b'c')
        out = self.ok(img, *files, ',', 'list')
        self.assertIn(' at 00000 ', out)
        self.assertLess(int(out.split('writes ')[-1]), 40)
        self.assertIn('writes 0\n', self.ok(img, *files))

    def test_erase_cut(self):
        """After a power cut in an erase, late or not, with and without the chip's blank check: no
        program goes to the block before it is erased again (storerun refuses it), and the other
        blocks' free pages are used as they are."""
        base = self.image('erase-base')
        pads = [self.build(f'pad{i}', 'pad.c', defines=[f'-DNAME="pad{i}"', '-DPAD=56000'])
                for i in range(6)]
        new = self.build('new', 'pad.c', defines=['-DNAME="new"', '-DPAD=56000'])
        small = [self.build(f'small{i}', 'pad.c', defines=[f'-DNAME="small{i}"', '-DPAD=9000'])
                 for i in range(3)]
        args = []
        for p in pads:
            args += ['install', p, ',']
        self.ok(base, *args, 'uninstall', 'pad2', host=True)
        img = self.tmp / 'erase.img'

        def erases(out):
            return [int(n) for n in re.findall(r'erased (\d+) of', out)]
        for blank in (True, False):
            for late in (True, False):
                shutil.copyfile(base, img)
                p = self.store(img, 'install', new, host=True, cut=0, late=late, blank=blank)
                self.assertEqual(p.returncode, 77, p.stdout + p.stderr)
                out = self.ok(img, 'install', small[0], ',', 'install', small[1], ',', 'list',
                              host=True, blank=blank)
                self.assertEqual(erases(out), [1, 0], out)
                # A later start: the block has live modules, so its free pages are good.
                out = self.ok(img, 'install', small[2], ',', 'list', host=True, blank=blank)
                self.assertEqual(erases(out), [0], out)
                self.assertEqual({n for n, _, _ in modules(out)},
                                 {'pad0', 'pad1', 'pad3', 'pad4', 'pad5', 'small0', 'small1',
                                  'small2'})
        # An empty area whose state isn't known: the chip's check spares the erase, else one.
        for blank in (True, False):
            img = self.image(f'erase-empty-{blank}')
            out = self.ok(img, 'install', small[0], ',', 'uninstall', 'small0', ',', 'install',
                          small[1], host=True, blank=blank)
            self.assertEqual(erases(out), [0, 0] if blank else [1, 0], out)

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
