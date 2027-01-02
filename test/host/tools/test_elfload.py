# SPDX-License-Identifier: MIT
"""lib/elfload, the phone's module linker, and tools/sdk/fw89pkg.py (D111).

The modules of test/arm/elfload/modules are built with fw89pkg.py against a small SDK directory
whose "core" is test/arm/elfload/elfrun.c, then linked and run by elfrun.elf under qemu-arm:
every relocation type, veneers to ARM and Thumb imports, libraries, missing providers, provider
and structure versions. The host build of elfrun (ASan, UBSan) links damaged copies of a module,
which must fail cleanly. Skipped without arm-none-eabi-gcc and qemu-arm.
"""
import hashlib
import json
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
HARNESS = ROOT / 'test/arm/elfload'
MODULES = HARNESS / 'modules'
FW89PKG = ROOT / 'tools/sdk/fw89pkg.py'
LIB = ROOT / 'lib/elfload'
CORE = ['core_add', 'core_mul', 'core_take_app', 'core_value', 'memcpy', 'printf', 'puts',
        'snprintf', 'strlen', 'core_missing']
HAVE_TOOLS = shutil.which('arm-none-eabi-gcc') and shutil.which('qemu-arm')

sys.path.insert(0, str(ROOT / 'tools/sdk'))
import elf32  # noqa: E402
import fw89pkg  # noqa: E402


def run(*cmd, check=True, **kw):
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True,
                       errors='replace', **kw)
    if check and p.returncode:
        raise AssertionError(f'{cmd} failed ({p.returncode}):\n{p.stdout}\n{p.stderr}')
    return p


class Widgets(unittest.TestCase):
    def test_widget_manifest(self):
        def check(*values, kind='ui'):
            base = dict(name='mail', kind=kind, version='1', sdk='1.4', entry='mail')
            return fw89pkg.check_manifest([*base.items(), *(('widget', v) for v in values)], 'mail')

        good = ['count:small:Unread', 'message:large:Preview', 'shared:both:Both']
        self.assertEqual(check(*good)['widget'], good)
        for bad in ['Count:small:Upper', 'count:both:Duplicate', 'x:small:', 'x:unknown:Label',
                    'x:small:two\nlines', 'x:large:' + 'я' * 24, 'a' * 16 + ':small:Long ID']:
            with self.assertRaises(fw89pkg.Error):
                check(good[0], bad)
        with self.assertRaises(fw89pkg.Error):
            check(*good, kind='console')
        with self.assertRaises(fw89pkg.Error):
            check(*(f'w{i}:small:Widget' for i in range(9)))


@unittest.skipUnless(HAVE_TOOLS, 'needs arm-none-eabi-gcc and qemu-arm')
class ElfLoad(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix='elfload-'))
        cls.sdk = cls.tmp / 'sdk'
        cls.sdk.mkdir()
        # These fixtures emulate the 0.44 core, independently of the development SDK.
        headers = cls.sdk / 'include'
        shutil.copytree(ROOT / 'sdk/include', headers)
        version = headers / 'fw89/version.h'
        version.write_text('#define FW89_SDK_VERSION_MAJOR 0\n#define FW89_SDK_VERSION_MINOR 44\n')
        (cls.sdk / 'sdk.json').write_text(
            '{"image": "test", "exports": "exports.txt", "include": ["%s"], "cflags": '
            '["-mcpu=arm926ej-s", "-marm", "-Os", "-ffunction-sections", "-fdata-sections", '
            '"-fno-common", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", '
            '"-Wall", "-Werror"]}' % headers)
        (cls.sdk / 'exports.txt').write_text('core 0.44\n' + '\n'.join(sorted(CORE)) + '\n')
        cls.arm = cls.tmp / 'elfrun.elf'
        run('arm-none-eabi-gcc', '-mcpu=arm926ej-s', '-marm', '-O1', '-g', '-std=c17', '-Wall',
            '-Wextra', '-Werror', f'-I{LIB / "include"}', '--specs=rdimon.specs',
            '-Wl,-Ttext-segment=0x100000', '-o', cls.arm, HARNESS / 'elfrun.c',
            LIB / 'src/elfload.c')
        cls.host = cls.tmp / 'elfrun-host'
        san = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        run(os.environ.get('CC', 'cc'), '-std=c17', '-D_POSIX_C_SOURCE=200809L',
            '-D_ISOC11_SOURCE', '-DELFRUN_HOST', '-g', '-O1', '-Wall', '-Wextra', '-Werror', *san,
            f'-I{LIB / "include"}', '-o', cls.host, HARNESS / 'elfrun.c', LIB / 'src/elfload.c')

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_firmware_package_manifests(self):
        for path in (ROOT / 'packages').glob('*/fw89.json'):
            with self.subTest(path=path):
                obj = fw89pkg.project.read(path.parent, ROOT)
                if obj['build'].get('firmware'):
                    self.assertEqual(obj['name'], path.parent.name)
                    with self.assertRaises(fw89pkg.project.ProjectError):
                        fw89pkg.project.read(path.parent)

    def test_project(self):
        root = self.tmp / 'project with spaces'
        root.mkdir()
        src = root / 'src'
        src.mkdir()
        (root / 'vendor').mkdir()
        (root / 'vendor/helper.h').write_text('#define RESULT 0\n')
        (src / 'main.c').write_text(
            '#include <fw89/package.h>\n#include <helper.h>\n'
            'FW89_CONSOLE_PROGRAM(FW89_APP_NAME, FW89_APP_VERSION);\n'
            'int main(void) { return RESULT + VALUE; }\n')
        (root / 'data').write_text('welcome')
        manifest = dict(schema=1, name='demo', version='1.2', title={'en': 'Demo', 'ru': 'Пример'},
                        description='Test', sdk={'min': '0.44'}, resources={'motd.txt': 'data'},
                        build=dict(includes=['vendor'], defines={'VALUE': 1}))
        path = root / 'fw89.json'
        path.write_text(json.dumps(manifest))
        cmd = [sys.executable, FW89PKG, 'build', root, '--sdk', self.sdk]
        run(*cmd, '--modules-dir', root / 'out')
        with zipfile.ZipFile(root / 'demo.pkg89') as z:
            self.assertEqual(z.read('share/motd.txt'), b'welcome')
            self.assertEqual(fw89pkg.package_manifest(z.read('manifest'))['title'], 'Demo')
            man = fw89pkg.binary_info(z.read('modules/demo.bin'))[0]
            self.assertEqual((man['name'], man['version']), ('demo', '1.2'))
        command = [sys.executable, '-c', 'import os, pathlib; pathlib.Path("ran").write_text('
                   'os.environ["FW89_APP_VERSION"])']
        manifest['build'] = dict(commands=[command], output='out/demo.elf')
        path.write_text(json.dumps(manifest))
        self.assertIn('disabled', run(*cmd, '--no-commands', check=False).stderr)
        self.assertFalse((root / 'ran').exists())
        run(*cmd)
        self.assertEqual((root / 'ran').read_text(), '1.2')
        for change, error in [
                ({'version': '1.3'}, 'expected demo 1.3'),
                ({'schema': 2}, 'schema 1'),
                ({'dependencies': {}}, 'unknown fields'),
                ({'resources': {'escape': '../outside'}}, 'inside the project'),
                ({'build': {'sources': ['missing.c']}}, 'no sources'),
                ({'build': {'commands': [[sys.executable, '-c', 'exit(3)']],
                            'output': 'out/demo.elf'}}, 'status 3'),
                ({'screenshots': ['data']}, 'PNG'),
                ({'sdk': {'min': '0.45'}}, 'incompatible')]:
            with self.subTest(change=change):
                path.write_text(json.dumps(manifest | change))
                result = run(*cmd, check=False)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(error, result.stderr)
        path.write_text('{"schema": 1, "schema": 1}')
        self.assertIn('duplicate field', run(*cmd, check=False).stderr)

    def test_project_requires_bundled_provider(self):
        root = self.tmp / 'incomplete'
        (root / 'src').mkdir(parents=True)
        (root / 'fw89.json').write_text('{"schema":1,"name":"demo","title":"Demo","version":"1"}')
        (root / 'src/main.c').write_text(
            '#include <fw89/package.h>\nFW89_CONSOLE_PROGRAM("demo", "1");\n'
            'FW89_REQUIRES("absent", "1");\nint main(void) { return 0; }\n')
        result = run(sys.executable, FW89PKG, 'build', root, '--sdk', self.sdk, check=False)
        self.assertIn('missing bundled library absent', result.stderr)
        self.assertFalse((root / 'demo.pkg89').exists())

    def module(self, out, *sources, opts=(), defines=(), thumb=False):
        objs = []
        for src in sources:
            obj = self.tmp / f'{out}-{Path(src).stem}.o'
            p = run(sys.executable, FW89PKG, 'cc', '--sdk', self.sdk, *defines, '-c',
                    MODULES / src, '-o', obj, check=False)
            self.assertEqual(p.returncode, 0, p.stderr)
            objs.append(obj)
        elf = self.tmp / f'{out}.elf'
        p = run(sys.executable, FW89PKG, 'elf', '--sdk', self.sdk, '-o', elf, *opts,
                *(['--thumb'] if thumb else []), *objs, check=False)
        return elf, p

    def built(self, out, *sources, **kw):
        elf, p = self.module(out, *sources, **kw)
        self.assertEqual(p.returncode, 0, p.stderr)
        return elf

    def elfrun(self, *args):
        return run('qemu-arm', '-cpu', 'arm926', self.arm, *args, check=False)

    def test_relocations(self):
        elf = self.built('relocs', 'relocs.c', 'relocs_asm.S', thumb=True)
        module = elf32.Elf(elf.read_bytes())
        kinds = {elf32.R_ARM.get(t) for rs in module.relocations().values() for _, t, _ in rs}
        self.assertLessEqual({'ABS32', 'REL32', 'PC24', 'CALL', 'JUMP24', 'THM_CALL', 'V4BX'},
                             kinds)
        p = self.elfrun(elf, 'first')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(p.stdout.splitlines()[1:], [
            'add 5', 'ops 9 20', 'value 42', 'bss 1 data 5', 'thumb 1101 1102', 't2a 105',
            'rel32 1041 pc24 42 tail 58', 'args 2 first', 'exit 3'])
        man, imports, _ = fw89pkg.describe(module)
        # A patch per import's veneer and per data word holding an import's address.
        words = sum(1 for rs in module.relocations().values() for _, t, sym in rs
                    if not sym.defined and elf32.R_ARM.get(t) in ('ABS32', 'REL32', 'TARGET1'))
        self.assertGreaterEqual(words, 1)
        line = p.stdout.splitlines()[0]
        self.assertIn(f'imports {len(imports)} patches {len(imports) + words}', line)
        self.assertEqual(man['stack'], '8192')

    def test_arm_only_by_default(self):
        _, p = self.module('thumb-refused', 'relocs.c', 'relocs_asm.S')
        self.assertNotEqual(p.returncode, 0)
        self.assertIn('Thumb code', p.stderr)

    def test_library(self):
        lib = self.built('lib', 'lib.c')
        _, _, exports = fw89pkg.describe(elf32.Elf(lib.read_bytes()))
        self.assertEqual(sorted(exports), ['mylib_counter', 'mylib_twice'])
        names = {s.name for s in elf32.Elf(lib.read_bytes()).symbols
                 if s.bind == elf32.STB_GLOBAL and s.defined}
        self.assertEqual(names, {'mylib_counter', 'mylib_twice'})
        user = self.built('user', 'user.c', defines=['-DUSER_NEEDS="1.2"'], opts=['--lib', lib])
        _, imports, _ = fw89pkg.describe(elf32.Elf(user.read_bytes()))
        self.assertIn(('mylib_twice', 'mylib'), imports)
        p = self.elfrun('--lib', lib, user)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('lib 42 1', p.stdout)
        p = self.elfrun(user)
        self.assertEqual(p.returncode, 1)
        self.assertIn('error: needs mylib, which is not installed', p.stdout)

    def test_library_too_old(self):
        lib = self.built('lib2', 'lib.c')
        user = self.built('user2', 'user.c', defines=['-DUSER_NEEDS="2.0"'], opts=['--lib', lib])
        p = self.elfrun('--lib', lib, user)
        self.assertEqual(p.returncode, 1)
        self.assertIn('error: needs mylib 2.0 or newer, 1.5 is installed', p.stdout)

    def test_sdk_generation_before_imports(self):
        elf = self.built('other-sdk', 'missing.c')
        for core in ('1.0', '65536.1', '0.bad'):
            with self.subTest(core=core):
                p = self.elfrun('--core', core, elf)
                self.assertEqual(p.returncode, 1)
                self.assertIn('incompatible SDK', p.stdout)
                self.assertNotIn('does not export', p.stdout)

    def test_core_too_old(self):
        elf = self.built('abi-core', 'abi.c')
        self.assertIn(('core', '0.44'), fw89pkg.describe(elf32.Elf(elf.read_bytes()))[0]
                      ['requires'])
        p = self.elfrun('--core', '0.44.1', elf)
        self.assertEqual(p.returncode, 0, p.stdout)
        p = self.elfrun('--core', '0.9', elf)
        self.assertEqual(p.returncode, 1)
        self.assertIn('error: needs core 0.44 or newer, 0.9 is installed\nneeds a newer core\n', p.stdout)

    def test_missing_provider(self):
        elf = self.built('missing', 'missing.c')
        p = self.elfrun(elf)
        self.assertEqual(p.returncode, 1)
        self.assertIn('error: core does not export core_missing\nneeds a newer core\n', p.stdout)
        (self.sdk / 'exports.txt').write_text('core 0.44\nprintf\n')
        try:
            _, b = self.module('missing2', 'missing.c')
        finally:
            (self.sdk / 'exports.txt').write_text('core 0.44\n' + '\n'.join(sorted(CORE)) + '\n')
        self.assertNotEqual(b.returncode, 0)
        self.assertIn('core_missing: exported neither by the firmware', b.stderr)

    def test_structure_versions(self):
        elf = self.built('abi', 'abi.c')
        self.assertIn('fw89_app_definition:1', fw89pkg.describe(elf32.Elf(elf.read_bytes()))[0]['abi'])
        p = self.elfrun(elf)
        self.assertIn('took 1', p.stdout)
        p = self.elfrun('--abi', '2', '1', elf)
        self.assertIn('took 1', p.stdout, 'the firmware still accepts v1')
        p = self.elfrun('--abi', '2', '2', elf)
        self.assertEqual(p.returncode, 1)
        self.assertIn('error: core_take_app: built with struct fw89_app_definition v1, firmware takes '
                      'v2-2\n', p.stdout)
        self.assertNotIn('newer', p.stdout)

    def test_file_extensions(self):
        src = self.tmp / 'reader.c'
        src.write_text('#include <fw89/package.h>\nFW89_APP("reader", "1", reader);\n'
                       'FW89_OPENS_FILES_WITH_EXTENSION("Md");\nFW89_OPENS_FILES_WITH_EXTENSION("rst");\n'
                       'const int reader = 1;\n')
        elf = self.built('reader', src, opts=['--extension', 'txt'])
        man = fw89pkg.describe(elf32.Elf(elf.read_bytes()))[0]
        self.assertCountEqual(man['extension'], ['md', 'rst', 'txt'])
        for invalid in ('md', '.txt', 'a/b', '*', '', 'x' * 32):
            _, result = self.module('invalid', src, opts=['--extension', invalid])
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('file extension', result.stderr)
        records = [('name', 'reader'), ('version', '1'), ('sdk', '1.0'), ('kind', 'console'),
                   ('entry', 'main'), ('extension', 'txt')]
        with self.assertRaisesRegex(fw89pkg.Error, 'UI apps'):
            fw89pkg.check_manifest(records, 'console')

    def test_launcher_manifest(self):
        src = self.tmp / 'home.c'
        src.write_text('#include <fw89/package.h>\nFW89_APP("home", "1", home);\n'
                       'FW89_LAUNCHER;\nconst int home = 1;\n')
        elf = self.built('home', src)
        man = fw89pkg.describe(elf32.Elf(elf.read_bytes()))[0]
        self.assertEqual(man['launcher'], '1')
        base = [('name', 'home'), ('version', '1'), ('sdk', '0.44')]
        marker = [('launcher', '1')]
        ui = [('kind', 'ui'), ('entry', 'home')]
        for bad in (ui + marker * 2, ui + [('launcher', '0')],
                    [('kind', 'ui'), ('entry', '')] + marker,
                    [('kind', 'console'), ('entry', 'main')] + marker,
                    [('kind', 'library'), ('entry', '')] + marker):
            with self.subTest(bad=bad), self.assertRaises(fw89pkg.Error):
                fw89pkg.check_manifest(base + bad, 'home')

    def test_manifest_from_options(self):
        # Sources without fw89/package.h (an app built outside the firmware): the manifest made
        # from the options carries the structure versions too.
        src = self.tmp / 'plain.c'
        src.write_text('int main(void) { return 0; }\n')
        obj = self.tmp / 'plain.o'
        run(sys.executable, FW89PKG, 'cc', '--sdk', self.sdk, '-c', src, '-o', obj)
        elf = self.tmp / 'plain.elf'
        run(sys.executable, FW89PKG, 'elf', '--sdk', self.sdk, '--name', 'plain', '--version',
            '1.0', '--kind', 'console', '-o', elf, obj)
        man = fw89pkg.describe(elf32.Elf(elf.read_bytes()))[0]
        self.assertEqual((man['name'], man['kind'], man['entry']), ('plain', 'console', 'main'))
        self.assertIn('fw89_app_definition:1', man['abi'])

    def test_unsupported_relocation(self):
        _, p = self.module('badreloc', 'badreloc.S')
        self.assertNotEqual(p.returncode, 0)
        self.assertIn('R_ARM_MOVW_ABS_NC', p.stderr)
        elf = self.built('badreloc2', 'badreloc.S', opts=['--no-reloc-check'])
        p = self.elfrun(elf)
        self.assertEqual(p.returncode, 1)
        self.assertIn('error: relocation type 43 against core_value is not supported', p.stdout)

    def test_damaged_modules_fail_cleanly(self):
        elf = self.built('fuzz', 'relocs.c', 'relocs_asm.S', thumb=True)
        good = elf.read_bytes()
        p = run(self.host, elf, check=False)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        rng = random.Random(89)
        bad = self.tmp / 'bad.elf'
        cases = [good[:n] for n in (0, 4, 51, 52, 200, len(good) // 2, len(good) - 1)]
        for _ in range(400):
            data = bytearray(good)
            for _ in range(rng.randint(1, 4)):
                at = rng.randrange(len(data))
                data[at] = rng.randrange(256)
            cases.append(bytes(data))
        for data in cases:
            bad.write_bytes(data)
            p = run(self.host, bad, check=False)
            self.assertIn(p.returncode, (0, 1), p.stdout + p.stderr)
            if p.returncode:
                self.assertIn('error: ', p.stdout)

    def test_region_size_limit(self):
        """A section size near 4 GiB, which a caller's rounding would wrap to nothing."""
        data = bytearray(self.built('fuzz', 'relocs.c', 'relocs_asm.S', thumb=True).read_bytes())
        shoff, = struct.unpack_from('<I', data, 32)
        shnum, = struct.unpack_from('<H', data, 48)
        bss = [shoff + 40 * i for i in range(shnum)
               if struct.unpack_from('<I', data, shoff + 40 * i + 4)[0] == 8]  # SHT_NOBITS
        self.assertTrue(bss)
        bad = self.tmp / 'huge.elf'
        for size in (0xFFFFFFFE, 0xFFFFFF00, (256 << 20) + 1):
            struct.pack_into('<I', data, bss[0] + 20, size)
            bad.write_bytes(data)
            p = run(self.host, bad, check=False)
            self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
            self.assertIn('overflows its region', p.stdout)

    def test_package(self):
        lib = self.built('pkglib', 'lib.c')
        user = self.built('pkguser', 'user.c', defines=['-DUSER_NEEDS="1.0"'], opts=['--lib', lib])
        res = self.tmp / 'readme.txt'
        res.write_bytes(b'x' * 32768)
        tail = self.tmp / 'tail.txt'
        tail.write_bytes(b'y' * 32769)
        empty = self.tmp / 'empty.txt'
        empty.touch()
        pkg = self.tmp / 'demo.pkg89'
        args = ['--name', 'demo', '--version', '1.0', '--res', f'readme.txt={res}',
                '--res', f'tail.txt={tail}', '--res', f'empty.txt={empty}', user, lib]
        run(sys.executable, FW89PKG, 'pkg', '-o', pkg, *args)
        repeat = self.tmp / 'demo-repeat.pkg89'
        run(sys.executable, FW89PKG, 'pkg', '-o', repeat, *args)
        self.assertEqual(pkg.read_bytes(), repeat.read_bytes())
        with zipfile.ZipFile(pkg) as z:
            self.assertEqual(z.namelist(), ['manifest', 'checksums', 'modules/mylib.bin',
                                            'modules/user.bin', 'share/empty.txt',
                                            'share/readme.txt', 'share/tail.txt'])
            man = fw89pkg.package_manifest(z.read('manifest'))
            files = z.namelist()[2:]
            self.assertEqual(man['length'], [str(z.getinfo(n).file_size) for n in files])
            blocks = [z.read(files[0]), z.read(files[1]), res.read_bytes(), b'y' * 32768, b'y']
            self.assertEqual(z.read('checksums'), b''.join(hashlib.sha256(b).digest() for b in blocks))
            self.assertTrue(all(z.getinfo(n).compress_type == zipfile.ZIP_DEFLATED for n in files))
            self.assertTrue(all(z.getinfo(n).compress_type == zipfile.ZIP_STORED for n in z.namelist()[:2]))
            self.assertEqual(fw89pkg.binary_info(z.read(files[0]))[0]['name'], 'mylib')
        self.assertEqual(man['bin'], ['modules/mylib.bin', 'modules/user.bin'])
        p = run(sys.executable, FW89PKG, 'info', pkg)
        self.assertIn('imports from mylib: mylib_counter mylib_twice', p.stdout)
        p = run(sys.executable, FW89PKG, 'pkg', '-o', pkg, '--name', 'demo', '--version', '1.0',
                '--res', f'../x={res}', lib, check=False)
        self.assertNotEqual(p.returncode, 0)

    def test_package_sdk_bounds(self):
        src = self.tmp / 'bounds.c'
        src.write_text('#include <fw89/package.h>\nFW89_CONSOLE_PROGRAM("bounds", "1.0");\n'
                       'FW89_REQUIRES("core", "0.44.0");\nint main(void) { return 0; }\n')
        elf = self.built('bounds', src)
        catalog = self.tmp / 'null-bounds.json'
        catalog.write_text('{"sdk_min": null, "sdk_max": null}')
        pkg = self.tmp / 'bounds.pkg89'
        args = ['--name', 'bounds', '--version', '1.0', '--catalog', catalog]
        for bounds in ([], ['--sdk-min', '0.44', '--sdk-max', '0.44']):
            run(sys.executable, FW89PKG, 'pkg', '-o', pkg, *args, *bounds, elf)
            run(sys.executable, FW89PKG, 'check', pkg, '--sdk', self.sdk)
            with zipfile.ZipFile(pkg) as z:
                package_fields = fw89pkg.package_manifest(z.read('manifest'))
                binary_fields, _, _ = fw89pkg.binary_info(z.read('modules/bounds.bin'))
            for key in ('sdk-min', 'sdk-max'):
                if bounds:
                    self.assertEqual(package_fields[key], '0.44')
                    self.assertEqual(binary_fields[key], '0.44')
                else:
                    self.assertNotIn(key, package_fields)
                    self.assertNotIn(key, binary_fields)

    def test_package_resource_size_limit(self):
        elf = self.built('sized-lib', 'lib.c')
        resource = self.tmp / 'size-limit.txt'
        pkg = self.tmp / 'sized.pkg89'
        limit = 8 << 20
        with resource.open('wb') as out:
            out.truncate(limit)
        args = ['pkg', '-o', pkg, '--name', 'sized', '--version', '1.0', '--sdk-min', '0.44',
                '--res', f'size-limit.txt={resource}', elf]
        run(sys.executable, FW89PKG, *args)
        run(sys.executable, FW89PKG, 'check', pkg, '--sdk', self.sdk)
        with resource.open('ab') as out:
            out.write(b'\0')
        rejected = run(sys.executable, FW89PKG, *args, check=False)
        self.assertEqual(rejected.returncode, 1, rejected.stderr)
        self.assertIn('uncompressed member', rejected.stderr)

        # A compressible member can exceed the phone's limit in a small ZIP.
        oversized = self.tmp / 'oversized.pkg89'
        with zipfile.ZipFile(pkg) as source, zipfile.ZipFile(oversized, 'w') as target:
            module = source.read('modules/mylib.bin')
            contents = resource.read_bytes()
            manifest = source.read('manifest').replace(f'length={limit}\n'.encode(),
                                                       f'length={limit + 1}\n'.encode())
            checksums = fw89pkg.checksums([('modules/mylib.bin', module),
                                          ('share/size-limit.txt', contents)])
            target.writestr('manifest', manifest)
            target.writestr('checksums', checksums)
            target.writestr('modules/mylib.bin', module, zipfile.ZIP_DEFLATED)
            target.writestr('share/size-limit.txt', contents, zipfile.ZIP_DEFLATED)
        rejected = run(sys.executable, FW89PKG, 'check', oversized, '--sdk', self.sdk, check=False)
        self.assertEqual(rejected.returncode, 1, rejected.stderr)

    def test_package_checksum_table_limit(self):
        elf = self.built('checksum-lib', 'lib.c')
        first = self.tmp / 'first.dat'
        second = self.tmp / 'second.dat'
        for path, size in ((first, 8 << 20), (second, (8 << 20) - 32768)):
            with path.open('wb') as out:
                out.truncate(size)
        pkg = self.tmp / 'checksum-limit.pkg89'
        args = ['pkg', '-o', pkg, '--name', 'checksum-limit', '--version', '1.0',
                '--sdk-min', '0.44', '--res', f'first.dat={first}', '--res', f'second.dat={second}', elf]
        run(sys.executable, FW89PKG, *args)
        run(sys.executable, FW89PKG, 'check', pkg, '--sdk', self.sdk)
        with zipfile.ZipFile(pkg) as z:
            self.assertEqual(z.getinfo('checksums').file_size, 16384)
        with second.open('ab') as out:
            out.write(b'\0')
        rejected = run(sys.executable, FW89PKG, *args, check=False)
        self.assertEqual(rejected.returncode, 1, rejected.stderr)
        self.assertIn('block checksums', rejected.stderr)

    def test_package_binary_bundle_matches_manifest(self):
        elf = self.built('bundle-lib', 'lib.c')
        pkg = self.tmp / 'bundle.pkg89'
        run(sys.executable, FW89PKG, 'pkg', '-o', pkg, '--name', 'bundle', '--version', '1.0',
            '--sdk-min', '0.44', elf)
        run(sys.executable, FW89PKG, 'check', pkg, '--sdk', self.sdk)
        renamed = self.tmp / 'renamed.pkg89'
        with zipfile.ZipFile(pkg) as source, zipfile.ZipFile(renamed, 'w') as target:
            for member in source.infolist():
                data = source.read(member)
                if member.filename == 'manifest':
                    data = data.replace(b'name=bundle\n', b'name=renamed\n')
                target.writestr(member, data)
        rejected = run(sys.executable, FW89PKG, 'check', renamed, '--sdk', self.sdk, check=False)
        self.assertEqual(rejected.returncode, 1, rejected.stderr)
        self.assertIn('bundle', rejected.stderr)

    def test_hot_selection(self):
        elf = self.built('hot', 'relocs.c', 'relocs_asm.S', thumb=True)
        obj = self.tmp / 'hot-relocs.o'
        image = elf32.Elf(obj.read_bytes())
        samples = self.tmp / 'samples.txt'
        samples.write_text('# count name-or-address\n50 arm_local\n30 main\n5 thumb_calls_arm\n'
                           '1 unknown_function\n')
        chosen = fw89pkg.choose_hot(fw89pkg.read_samples(samples), image,
                                    elf32.Elf(obj.read_bytes()), budget=64)
        self.assertEqual([c[0] for c in chosen][:1], ['arm_local'])
        self.assertLessEqual(sum(c[2] for c in chosen), 64)
        listing = self.tmp / 'hot.txt'
        listing.write_text('arm_local\n')
        hot = self.built('hot2', 'relocs.c', 'relocs_asm.S', thumb=True,
                         opts=['--hot', listing])
        sec = elf32.Elf(hot.read_bytes()).section('.fw89.hot')
        self.assertIsNotNone(sec)
        self.assertGreater(sec.size, 0)
        p = self.elfrun(hot, 'x')
        self.assertIn('t2a 105', p.stdout)
        self.assertRegex(p.stdout.splitlines()[0], r'hot [1-9]')
        self.assertTrue(elf)


if __name__ == '__main__':
    unittest.main()
