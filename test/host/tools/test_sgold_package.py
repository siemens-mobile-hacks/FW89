# SPDX-License-Identifier: MIT
"""Host-only checks for the shared bare diagnostic's disposable flash overlay."""

import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
import boardgen  # noqa: E402
from tools.sgold import audio, contract, flasher, full, kit, layout_plan, package, start, universal


def seal(image):
    image[0x64:0x84] = bytes(32)
    image[0x64:0x84] = hashlib.sha256(image).digest()
    return bytes(image)


def diagnostic(size=0x114):
    image = bytearray(size)
    struct.pack_into('<II', image, 0, 0xE51FF004, 0xA0080110)
    struct.pack_into('<III', image, 0x100, 0x534C0200, 0xA0080110, 0xFFFFFFFF)
    struct.pack_into('<I4s4sB', image, 0x38, 0xA0080000, b'CJKT', b'FW89', 2)
    struct.pack_into('<8sII', image, 0x54, b'132x176', size, 0xFFFFFFFF)
    return seal(image)


def synthetic_s66():
    data = bytearray(32 << 20)
    struct.pack_into('<H2s', data, 0x200, 0x0200, b'LS')
    data[0x210:0x213] = b'S66'
    data[0x870:0x874] = b'BC65'
    struct.pack_into('<I', data, 0x80038, 0xA0080000)
    for at in (0xFE0000, 0x220000, 0x240000):
        label = b'EELITE' if at == 0xFE0000 else b'EEFULL'
        struct.pack_into('<8sII', data, at, label, 0, 0xFFFFFFF0)
    return data


class Diagnostic(unittest.TestCase):
    def test_header(self):
        package.check_image(diagnostic(0x20000), 's66', b'')
        for invalid in (b'', diagnostic(0x20001), diagnostic()[:-1], diagnostic()[:-1] + b'x'):
            with self.assertRaises(ValueError):
                package.check_image(invalid, 's66', b'')
        # A correctly recomputed digest cannot rescue a wrong entry form, model or length.
        # The bootcore's service header too (magic, hook, reserved word): keyless loaders need it.
        for at in (0, 4, 0x38, 0x3C, 0x40, 0x44, 0x52, 0x54, 0x5C, 0x100, 0x103, 0x107, 0x108):
            with self.subTest(at=at), self.assertRaises(ValueError):
                image = bytearray(diagnostic())
                image[at] ^= 1
                package.check_image(seal(image), 's66', b'')

    def test_stock(self):
        base = synthetic_s66()
        package.check_base('s66', base)
        for board in ('s65', 's68', 'el71'):
            with self.assertRaises(ValueError):
                package.check_base(board, base)
        for at in (0x200, 0x210, 0x870, 0x80038, 0xFE0000, 0x220000, 0x24000C):
            base[at] ^= 1
            with self.subTest(at=at), self.assertRaises(ValueError):
                package.check_base('s66', base)
            base[at] ^= 1

    def test_m65_control(self):
        base = synthetic_s66()
        base[0x210:0x213] = b'M65'
        for at, addr in ((0x83A6C4, 0xA0000000), (0x83A6BC, 0xA0FE0000),
                         (0x83A344, 0xA0220000), (0x83A34C, 0xA0240000)):
            struct.pack_into('<II', base, at, addr, 0x20000)
        image = bytearray(diagnostic())
        image[0x54:0x5C] = b'r65diag\0'
        image = seal(image)
        base[0x8003C:0x80040] = b'CJKT'
        package.check_base('m65', base)
        package.check_image(image, 'm65', base)
        base[0x8003C:0x80040] = b'\xff' * 4
        with self.assertRaisesRegex(ValueError, 'CJKT'):
            package.check_image(image, 'm65', base)

    def test_optional_stock_dumps(self):
        checked = 0
        for board in package.BOARDS:
            path = os.environ.get('FW89_FULLFLASH_' + board.upper().removesuffix('RU'))
            if path:
                with self.subTest(board=board):
                    package.check_base(board, Path(path).read_bytes())
                    checked += 1
        if not checked:
            self.skipTest('no FW89_FULLFLASH_* references configured')

    def test_copy(self):
        root = ROOT / 'build/host-tests'
        root.mkdir(parents=True, exist_ok=True)
        base = synthetic_s66()
        image = diagnostic()
        with tempfile.TemporaryDirectory(dir=root) as folder:
            out = Path(folder) / 'out.bin'
            package.package('s66', base, image, out)
            self.assertEqual(out.stat().st_mode & 0o077, 0)
            with self.assertRaises(FileExistsError):
                package.package('s66', base, image, out)
            alias = out.with_suffix('.link')
            alias.symlink_to(out)
            with self.assertRaises(FileExistsError):
                package.package('s66', base, image, alias)
            package.package('s66', base, image, out, verify=True)
            with out.open('r+b') as f:
                for at in (0x7FFFF, 0x80000, 0x80000 + len(image), 0x220000):
                    f.seek(at)
                    old = f.read(1)
                    f.seek(at)
                    f.write(bytes([old[0] ^ 1]))
                    f.flush()
                    with self.subTest(at=at), self.assertRaises(ValueError):
                        package.package('s66', base, image, out, verify=True)
                    f.seek(at)
                    f.write(old)
            package.package('s66', base, image, out, verify=True)


def full_image(end=0x842010):
    """The Start piece and a body that ends at END."""
    body = bytearray(b'\xff' * 0x100 + b'x' * (end - 0x840000 - 0x100 - contract.TAIL))
    struct.pack_into('<II', body, 0, 0xE51FF004, 0xA0840100)
    struct.pack_into('<4sB', body, 0x40, b'FW89', 2)
    struct.pack_into('<H8s', body, 0x52, 333, b's66full')
    return contract.image(start.make(), contract.seal(body))


def seal_body(image):
    return image[:0x7C0000] + contract.seal(image[0x7C0000:])


class Full(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.base = synthetic_s66()
        cls.base[0x8003C:0x80040] = b'CJKT'
        for at, addr in ((0x83A7D8, 0xA0000000), (0x83A7D0, 0xA0FE0000),
                         (0x83A458, 0xA0220000), (0x83A460, 0xA0240000)):
            struct.pack_into('<II', cls.base, at, addr, 0x20000)
        for name, entry, table, label, runs in layout_plan.PARTS:
            offsets = list(layout_plan.blocks(*runs))
            cls.base[label:label + len(name)] = name.encode()
            struct.pack_into('<I16xII', cls.base, entry, 0xA0000000 + label, len(offsets),
                             0xA0000000 + table)
            for i, offset in enumerate(offsets):
                struct.pack_into('<II', cls.base, table + 8 * i, 0xA0000000 + offset, 0x20000)
        cls.image = full_image()

    def test_layout(self):
        full.validate('s66', self.base, full_image(0xE00000))
        for data in (diagnostic(), self.image[:0x7C0000], full_image(0xE00004), self.image[:-1],
                     self.image[:-1] + b'y'):
            with self.assertRaises(ValueError):
                full.validate('s66', self.base, data)
        # Every byte of the Start is fixed, and the gap erased.
        for offset in (0, 4, 0x38, 0x5C, 0x104, 0x200, 0x1FFFF, 0x20000, 0x7BFFFF):
            image = bytearray(self.image)
            image[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                full.validate('s66', self.base, bytes(image))
        # A new hash can't rescue a body with another entry, model or header.
        for offset in (4, 0x40, 0x44, 0x52, 0x54, 0x60):
            image = bytearray(self.image)
            image[0x7C0000 + offset] ^= 1
            with self.subTest(body=offset), self.assertRaises(ValueError):
                full.validate('s66', self.base, seal_body(bytes(image)))
        for offset in (0x8003C, 0x83A7D8, 0x83A7D4, 0x83A458, 0x83A464, 0x83A730, 0x83A8BC):
            base = bytearray(self.base)
            base[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                full.validate('s66', base, self.image)

    def test_universal(self):
        """The same files on any stock: the firmware, the apps area with a blank crash log, and the
        Start, whose name and bytes don't change with the build."""
        apps = b'a' * (layout_plan.APPS[1] - layout_plan.APPS[0])
        made = universal.files(self.image, 'FW89-1a2b_SGOLD', apps)
        self.assertEqual(list(made), ['FW89-1a2b_SGOLD_Firmware_From_0084.bin',
                                      f'FW89-1a2b_SGOLD_Apps-only_{universal.APPS_PHONES}_From_0100.bin',
                                      'FW89_SGOLD_Start-1_From_0008.bin'])
        self.assertEqual(made['FW89_SGOLD_Start-1_From_0008.bin'], (0x80000, start.make()))
        flash = bytearray(self.base)
        for name, (at, data) in made.items():
            self.assertEqual(int(name[-8:-4], 16) << 16, at)
            self.assertEqual((at % 0x20000, len(data) % 0x20000), (0, 0), name)
            flash[at:at + len(data)] = data
        layouts = [n for n, spans in boardgen.SGOLD_APPS.items() if spans == [layout_plan.APPS]]
        phones = {b for b, maps in boardgen.R65_MAPS.items() if set(maps) & set(layouts)}
        self.assertEqual({p.lower() for p in universal.APPS_PHONES.split('-')}, phones)
        end = 0x80000 + len(self.image)
        self.assertEqual(flash[0x80000:0xA0000], self.image[:0x20000])
        self.assertEqual(flash[0x840000:end], self.image[0x7C0000:])
        self.assertEqual(flash[0x1000000:0x1800000], apps + b'\xff' * 0x20000)
        for at, stop in ((0, 0x80000), (0xA0000, 0x840000), (0x860000, 0x1000000), (0x1800000, 0x2000000)):
            self.assertEqual(flash[at:stop], self.base[at:stop], hex(at))
        self.assertEqual(list(universal.files(self.image, 'FW89')),
                         ['FW89_Firmware_From_0084.bin', 'FW89_SGOLD_Start-1_From_0008.bin'])
        with self.assertRaises(ValueError):
            universal.files(self.image, 'FW89', apps[1:])

    def test_universal_check(self):
        with mock.patch.object(universal, 'bootcore_hook') as hook, \
                mock.patch.object(universal, 'stock_map', return_value={}) as smap, \
                mock.patch.object(universal.stock_volumes, 'map_name', return_value='a'):
            self.assertEqual(universal.check(self.base), ('S66', 'a'))
            hook.side_effect = ValueError('no hook')
            with self.assertRaisesRegex(ValueError, 'no hook'):
                universal.check(self.base)
            smap.side_effect = ValueError('extended')
            with self.assertRaisesRegex(ValueError, 'extended'):
                universal.check(self.base)

    def test_restore(self):
        root = ROOT / 'build/host-tests'
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root) as folder:
            out = Path(folder) / 'out.bin'
            restored = Path(folder) / 'stock.bin'
            args = ('s66', self.base, self.image, out)
            full.package(*args)
            full.package(*args, verify=True)
            data = out.read_bytes()
            self.assertEqual(data[:0x80000], self.base[:0x80000])
            self.assertEqual(data[0x80000:0xA0000], self.image[:0x20000])
            self.assertEqual(data[0xA0000:0x840000], self.base[0xA0000:0x840000])
            self.assertEqual(data[0x840000:0x842010], self.image[0x7C0000:])
            self.assertEqual(data[0x842010:], self.base[0x842010:])
            with self.assertRaises(FileExistsError):
                full.package(*args)
            with self.assertRaises(FileExistsError):
                full.package(*args, restore=out)
            full.package(*args, restore=restored)
            self.assertEqual(restored.read_bytes(), self.base)
            restored.unlink()
            # After a run: files stay, packages and the crash log give way to the stock OS.
            used = bytearray(data)
            for at in (0x260000, 0x1000000, 0x17C0000, 0x17E0000, 0x1800000):
                used[at] ^= 1
            out.write_bytes(used)
            with (mock.patch.object(full, 'stock_map'),
                  mock.patch.object(full.stock_volumes, 'map_name', return_value='a')):
                full.package(*args, restore=restored, after_run=True)
            for at in (0x1000000, 0x17C0000, 0x17E0000):
                used[at] ^= 1
            used[0x80000:0xA0000] = self.base[0x80000:0xA0000]
            used[0x840000:0x842010] = self.base[0x840000:0x842010]
            self.assertEqual(restored.read_bytes(), used)
            out.write_bytes(data)
            restored.unlink()
            for at in (0x80000, 0x220000, 0x83A7D8, 0x840000, 0x842010, 0xFE0000):
                with out.open('r+b') as f:
                    f.seek(at)
                    f.write(bytes([data[at] ^ 1]))
                with self.subTest(at=at), self.assertRaises(ValueError):
                    full.package(*args, restore=restored)
                self.assertFalse(restored.exists())
                with out.open('r+b') as f:
                    f.seek(at)
                    f.write(data[at:at + 1])

    def test_undo_after_packages(self):
        """The undo is the stock again when FW89 wrote packages over the OS in its apps area."""
        start, stop = layout_plan.APPS
        base = bytearray(self.base)
        base[start:stop] = b'OS' * ((stop - start) // 2)
        for crashlog in (False, True):
            if crashlog:
                base[flasher.CRASHLOG[0]] = 0
            with (self.subTest(crashlog=crashlog), tempfile.TemporaryDirectory() as directory,
                  mock.patch.object(flasher, 'bootcore_hook'),
                  mock.patch.object(flasher, 'resources')):
                out = Path(directory) / 'kit'
                flasher.prepare(bytes(base), self.image, out)
                flash = bytearray(base)
                for action in ('install', 'undo-os-only'):
                    parts = sorted((out / action).iterdir())
                    for part in parts:
                        at = int(part.stem.split('_From_')[1], 16) << 16
                        data = part.read_bytes()
                        flash[at:at + len(data)] = data
                    if action == 'install':
                        self.assertEqual(flash[start:stop], base[start:stop])
                        flash[start:stop] = b'\xff' * (stop - start)
                self.assertEqual(flash, base)
                self.assertIn(f'undo-os-only/{parts[-1].name}', flasher.APPS_PARTS)

    def test_install_with_apps(self):
        """The apps file is the install's last part, the undo and --verify know it."""
        start, stop = layout_plan.APPS
        apps = b'AP' * ((stop - start) // 2)
        with (tempfile.TemporaryDirectory() as directory,
              mock.patch.object(flasher, 'bootcore_hook'), mock.patch.object(flasher, 'resources')):
            out = Path(directory) / 'kit'
            base = bytes(self.base)
            flasher.prepare(base, self.image, out, apps=apps)
            flash = bytearray(base)
            parts = sorted((out / 'install').iterdir())
            self.assertIn(f'install/{parts[-1].name}', flasher.APPS_PARTS)
            for part in parts:
                at = int(part.stem.split('_From_')[1], 16) << 16
                data = part.read_bytes()
                flash[at:at + len(data)] = data
            self.assertEqual(flash[start:stop], apps)
            flasher.prepare(base, self.image, None, bytes(flash), apps=apps)
            with self.assertRaises(ValueError):
                flasher.prepare(base, self.image, None, bytes(flash))
            for part in sorted((out / 'undo-os-only').iterdir()):
                at = int(part.stem.split('_From_')[1], 16) << 16
                data = part.read_bytes()
                flash[at:at + len(data)] = data
            self.assertEqual(flash, base)
            with self.assertRaises(ValueError):
                flasher.prepare(base, self.image, out / 'short', apps=apps[:-1])

    def test_kit_tools_start(self):
        """The extracted archive's tools run with nothing of the source tree beside them."""
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            archive = kit.publish(out, self.image, apps=b'apps')
            with zipfile.ZipFile(archive) as files:
                files.extractall(out / 'x')
            self.assertEqual((out / 'x' / kit.APPS_NAME).read_bytes(), b'apps')
            for tool in ('flasher', 'full'):
                ran = subprocess.run([sys.executable, '-B', f'tools/sgold/{tool}.py', '--help'],
                                     cwd=out / 'x', capture_output=True, text=True)
                self.assertEqual(ran.returncode, 0, ran.stderr)
            code = ('import sys; sys.path[:0] = ["tools/sgold", "tools/re"]; '
                    'import stock_bootsvc, stock_volumes; '
                    'print(stock_volumes._boardgen().SGOLD_APPS["a"])')
            ran = subprocess.run([sys.executable, '-B', '-c', code], cwd=out / 'x',
                                 capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stderr)

    def test_apps_area(self):
        for board in flasher.BOARDS:
            for sector_map in boardgen.R65_MAPS[board]:
                self.assertEqual(boardgen.SGOLD_APPS[sector_map], [layout_plan.APPS])

    def test_kit(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            kit.clear(out)
            archive = kit.publish(out, self.image)
            root = out / 'flasher/s66'
            self.assertEqual(archive, root / 'FW89-s66-Flasher.zip')
            self.assertFalse((root / 'private').exists())
            with zipfile.ZipFile(archive) as files:
                self.assertEqual(files.read('fw89-s66.img'), self.image)
                for name in (*kit.TOOLS, 'README.md', 'LICENSE'):
                    self.assertIn(name, files.namelist())
                sums = files.read('SHA256SUMS').decode().splitlines()
                self.assertEqual(len(sums), len(files.namelist()) - 1)
                for row in sums:
                    digest, name = row.split('  ')
                    self.assertEqual(hashlib.sha256(files.read(name)).hexdigest(), digest)
            kit.clear(out)
            with self.assertRaises(ValueError):
                kit.publish(out, self.image[:-1])
            self.assertFalse(root.exists())
            invalid = out / 'invalid.bin'
            invalid.write_bytes(b'bad')
            with self.assertRaises(ValueError):
                kit.publish(out, self.image, invalid)
            self.assertFalse(root.exists())
            self.assertEqual(invalid.read_bytes(), b'bad')

    def test_kit_cleanup(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            archive = kit.publish(out, self.image)
            private = archive.parent / 'private'
            for name in kit.PRIVATE + flasher.APPS_PARTS:
                path = private / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'old')
            backup = private / 'original.bin'
            backup.write_bytes(b'keep')
            with self.assertRaises(OSError):
                kit.clear(out)
            self.assertFalse(archive.exists())
            self.assertEqual(backup.read_bytes(), b'keep')
            self.assertFalse(any((private / name).exists() for name in kit.PRIVATE))
            backup.unlink()
            kit.clear(out)
            self.assertFalse(archive.parent.exists())
            (out / 'flasher/s66').symlink_to(out)
            with self.assertRaises(ValueError):
                kit.clear(out)

    def test_audio_needs_backup(self):
        with tempfile.TemporaryDirectory() as directory:
            gen = Path(directory) / 'gen'
            with self.assertRaisesRegex(ValueError, 'FW89_FULLFLASH_S66'):
                audio.generate(None, gen)
            self.assertFalse((gen / 'fw89_audio.h').exists())
            self.assertFalse(audio.embedded(self.image))
            with self.assertRaises(ValueError):
                audio.embedded(self.image + audio.MARKER + bytes(200))
            with self.assertRaises(ValueError):
                audio.embedded(audio.MARKER * 2)

    def test_dsp_streams(self):
        """Each phone's own stream: collected by hash from any backup named, checked in the image, and
        the phones without one named to the builder."""
        def made_up(fill):
            return struct.pack('<3H', 0, 0, 0x100) + bytes([fill]) * 0x200 + struct.pack('<2H', 2, 0x20)

        one, two = made_up(1), made_up(2)
        sha = [hashlib.sha256(s).hexdigest() for s in (one, two)]
        table = {'s66': audio.S66_STREAM, 'c65': sha[0], 's65': sha[0], 'cx75': sha[1]}
        quiet = {k: '' for k in os.environ if k.startswith(('FW89_FULLFLASH_', 'FW89_AUDIO_'))}
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(audio, 'R65_DSP_STREAM', table), mock.patch.dict(os.environ, quiet):
            self.assertEqual(audio.collect(), {})
            self.assertRegex(audio.warning([]), 'C65, S65; CX75. ')
            backup = Path(directory) / 'backup'
            backup.write_bytes(b'\xff' * 10 + made_up(3) + one + b'\xff' * 3)
            with mock.patch.dict(os.environ, FW89_FULLFLASH_S65=str(backup)):
                self.assertEqual(audio.collect(), {sha[0]: one})
            self.assertRegex(audio.warning([sha[0]]), ': CX75. ')
            backup.write_bytes(one + b'\xff' * 2 + two)
            with mock.patch.dict(os.environ, FW89_FULLFLASH_CX75=str(backup)):
                self.assertEqual(audio.collect(), {sha[0]: one, sha[1]: two})
            self.assertIsNone(audio.warning(sha))
            block = audio.STREAMS_MARKER + struct.pack('<H', 2)
            self.assertEqual(audio.streams(b'image'), [])
            self.assertEqual(audio.streams(b'image' + block + two + one), sha[::-1])
            for bad in (block + one + made_up(3), block + one, block + one + two[:-2], 2 * (block + one + two)):
                with self.assertRaises(ValueError):
                    audio.streams(bad)

    @unittest.skipUnless(os.environ.get('FW89_FULLFLASH_S66'), 'no private S66 stock backup')
    def test_embedded_audio(self):
        original = Path(os.environ['FW89_FULLFLASH_S66'])
        control = bytearray(original.read_bytes())
        payload = audio.resources(control)
        for _, start, end, _ in audio.PARTS:
            control[start:end] = b'\xff' * (end - start)
        end = len(self.image) + len(audio.MARKER) + len(payload)
        image = seal_body(self.image + audio.MARKER + payload)
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            audio.generate(original, out)
            header = out / 'fw89_audio.h'
            self.assertIn('#define FW89_AUDIO_MIDI_TABLE ', header.read_text())
            self.assertTrue(audio.embedded(image))
            flasher.prepare(control, image, out / 'kit')
            with self.assertRaises(ValueError):
                flasher.prepare(control, self.image, out / 'legacy')
            for at in (end - 1, end - len(payload)):
                damaged = bytearray(image)
                damaged[at] ^= 1
                with self.assertRaises(ValueError):
                    flasher.prepare(control, seal_body(bytes(damaged)), out / 'bad')
            with self.assertRaises(ValueError):
                audio.generate(None, out)
            self.assertIn('fw89_s66_audio', header.read_text())

    @unittest.skipUnless(os.environ.get('FW89_FULLFLASH_S66'), 'no private S66 stock backup')
    def test_private_buffers_stay_out_of_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            archive = kit.publish(out, self.image, os.environ['FW89_FULLFLASH_S66'])
            public = archive.read_bytes()
            private = archive.parent / 'private'
            for name in kit.PRIVATE:
                self.assertEqual((private / name).stat().st_mode & 0o777, 0o600)
            kit.clear(out)
            self.assertFalse(private.exists())
            self.assertEqual(kit.publish(out, self.image).read_bytes(), public)


def synthetic_sl65():
    """An SL65 v49-v53 control: its model and its table's kept descriptors (package.R65)."""
    data = synthetic_s66()
    data[0x210:0x218] = b'SL65'.ljust(8, b'\0')
    core, lite, eefull = package.R65['sl65']
    for at, addr in ((core, 0xA0000000), (lite, 0xA0FE0000), (eefull, 0xA0220000),
                     (eefull + 8, 0xA0240000)):
        struct.pack_into('<II', data, at, addr, 0x20000)
    return data


class Boards(unittest.TestCase):
    """The Flasher buffers of the other layout-A phones (flasher.BOARDS)."""

    def test_boards(self):
        self.assertEqual(flasher.BOARDS, ('s66', 's65', 'cx65', 'cx70', 'm65', 'sl65'))
        for board in ('c75', 'sk65', 's75', 'sp65', 'c72'):
            with self.subTest(board=board), self.assertRaises(ValueError):
                flasher.prepare(synthetic_sl65(), full_image(), Path('/nonexistent'), board=board)
        with self.assertRaises(ValueError):
            flasher.prepare(synthetic_sl65(), full_image(), Path('/nonexistent'),
                            recover=Path('/nonexistent'), board='sl65')

    def test_sl65_descriptors(self):
        base = synthetic_sl65()
        package.check_base('sl65', base)
        package.check_descriptors('sl65', base)
        with self.assertRaises(ValueError):
            package.check_base('s66', base)
        for at in (0x83A6C4, 0x83A6C8, 0x83A6BC, 0x83A344, 0x83A34C, 0x83A350):
            changed = bytearray(base)
            changed[at] ^= 1
            with self.subTest(at=at), self.assertRaises(ValueError):
                package.check_descriptors('sl65', changed)

    def test_bootcore_hook_required(self):
        # No bootcore code that checks 0xA0080100: refused before anything is written.
        with tempfile.TemporaryDirectory() as directory, self.assertRaises(ValueError) as caught:
            flasher.prepare(synthetic_sl65(), full_image(), Path(directory) / 'kit', board='sl65')
        self.assertIn('bootcore', str(caught.exception))
        self.assertFalse((Path(directory) / 'kit').exists())

    @unittest.skipUnless(os.environ.get('FW89_FULLFLASH_SL65'), 'no private SL65 stock backup')
    def test_sl65_backup(self):
        base = Path(os.environ['FW89_FULLFLASH_SL65']).read_bytes()
        flasher.bootcore_hook(base)
        for at, value in ((0x80100, b'\xff'), (0x80103, b'\x00'), (0x80104, b'\xff' * 4)):
            changed = bytearray(base)
            changed[at:at + len(value)] = value
            with self.subTest(at=at), self.assertRaises(ValueError):
                flasher.bootcore_hook(changed)
        image = full_image()
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / 'kit'
            flasher.prepare(base, image, out, board='sl65')
            readme = (out / 'README.txt').read_text()
            self.assertTrue(readme.startswith('SL65 BC65 0200 only'))
            self.assertIn(f'Original  {hashlib.sha256(base).hexdigest()}', readme)
            installed = bytearray(base)
            for action, source in (('install', None), ('undo-os-only', base)):
                for part in sorted((out / action).iterdir()):
                    start = int(part.name.split('_From_')[1][:4], 16) << 16
                    data = part.read_bytes()
                    if source is None:
                        installed[start:start + len(data)] = data
                    else:
                        self.assertEqual(data, base[start:start + len(data)])
            self.assertIn(f'Installed  {hashlib.sha256(installed).hexdigest()}', readme)
            self.assertEqual(installed[:0x80000], base[:0x80000])
            self.assertEqual(installed[0xA0000:0x840000], base[0xA0000:0x840000])
            self.assertEqual(installed[0x80000:0xA0000], image[:0x20000])
            flasher.prepare(base, image, None, bytes(installed), board='sl65')
            with self.assertRaises(ValueError):
                flasher.prepare(base, image, None, bytes(installed[:-1]) + b'x', board='sl65')

    @unittest.skipUnless(os.environ.get('FW89_FULLFLASH_SL65'), 'no private SL65 stock backup')
    def test_crashlog_sector(self):
        # Stock bytes in the crash log sector (a patched stock): the install erases it, the undo
        # puts them back; a blank sector adds no part.
        base = bytearray(Path(os.environ['FW89_FULLFLASH_SL65']).read_bytes())
        start, stop = flasher.CRASHLOG
        self.assertEqual(base[start:stop], b'\xff' * (stop - start))
        base[start + 0x100:start + 0x104] = b'\x12\x34\x56\x78'
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / 'kit'
            flasher.prepare(bytes(base), full_image(), out, board='sl65')
            install, undo = (out / name for name in flasher.CRASHLOG_PARTS)
            self.assertEqual(install.read_bytes(), b'\xff' * (stop - start))
            self.assertEqual(undo.read_bytes(), bytes(base[start:stop]))
            self.assertIn(flasher.CRASHLOG_PARTS[0], (out / 'SHA256SUMS').read_text())
