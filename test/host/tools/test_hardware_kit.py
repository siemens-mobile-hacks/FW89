# SPDX-License-Identifier: MIT
"""Check the kit build plan without a compiler or stock images."""
from pathlib import Path
import sys
import tempfile
import threading
import unittest
import zipfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import kit  # noqa: E402


class HardwareKit(unittest.TestCase):
    def test_card_rollback_survives_partial_copy(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            dest = 'sdcard/fw89.img'
            current = root / dest
            current.parent.mkdir()
            previous = current.with_name('fw89-previous.img')
            source = root / 'next.img'
            previous.write_bytes(b'first')
            current.write_bytes(b'current')
            source.write_bytes(b'next')
            copy = kit.shutil.copyfile

            def partial(src, dst):
                if src == current:
                    dst.write_bytes(b'cu')
                    raise OSError('disk full')
                return copy(src, dst)

            with patch.object(kit.shutil, 'copyfile', partial), self.assertRaises(OSError):
                kit.install(root, {dest: source})
            self.assertEqual((previous.read_bytes(), current.read_bytes()), (b'first', b'current'))
            kit.install(root, {dest: source})
            kit.install(root, {dest: source})
            self.assertEqual((previous.read_bytes(), current.read_bytes()), (b'current', b'next'))

    def test_live_build_log(self):
        data = b'fw89: NuttX make export\n[0/2] setup\n[1/100] a\n[2/100] b\n[100/100] c\nwarning\n'
        with tempfile.TemporaryDirectory() as temp, patch.object(kit, 'say') as say:
            log = Path(temp) / 'build-example.log'
            cmd = [sys.executable, '-c', f'import sys; sys.stdout.buffer.write({data!r}); sys.exit(3)']
            for folder, env in [('build', {}), ('build/docker', {'FW89_DOCKER_KIT': '1'})]:
                say.reset_mock()
                self.assertEqual(kit.run(cmd, log, env, progress='example'), 3)
                self.assertEqual(log.read_bytes(), data)
                self.assertEqual([c.args[0] for c in say.call_args_list], [
                    f'example: tail -f {folder}/kit/logs/build-example.log',
                    'example: NuttX make export', 'example: 1/100 build steps',
                    'example: 100/100 build steps'])

    def test_ram_timeout_stops_payload_before_retry(self):
        with patch.object(kit, 'run', side_effect=[124, 0]) as run, patch.object(kit, 'stop') as stop:
            result = kit.run_tests([('s68-ram', ['test'])], Path('.'), {})
        self.assertEqual(result, {'s68-ram': True})
        self.assertEqual([c.args[0] for c in stop.call_args_list], ['kit-s68-ram-fw89'] * 2)
        self.assertTrue(all(c.args[-1] == kit.RAM_TEST_TIMEOUT for c in run.call_args_list))

    def test_loader_skips_flash_only_e71_and_s66(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            loader = root / 'ram89.mjs'
            loader.touch()
            loader.with_suffix('.bin').touch()
            (root / 'e71.sh').write_text('flash|read) flash89 "$@" ;;\n')
            (root / 's66.sh').write_text('fw89) payload=fw89-s66.bin ;;\n')
            (root / 'el71.sh').write_text('boot="$here/bsp/boot.sh"\n'
                                          'fw89) check && exec "$boot" -d "$dev" ;;\n')
            kit.install_loader(root, loader, kit.BOARDS)
            self.assertIn('exec "$ramboot" -d "$dev"', (root / 'el71.sh').read_text())
            self.assertEqual((root / 'e71.sh').read_text(), 'flash|read) flash89 "$@" ;;\n')
            self.assertEqual((root / 's66.sh').read_text(), 'fw89) payload=fw89-s66.bin ;;\n')

    def test_early_flash(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / 'vkp').mkdir()
            (root / 'vkp/build.py').touch()
            image = 'sgold2-240x320'
            folder = root / 'flasher' / image
            folder.mkdir(parents=True)
            old = folder / 'FW89_E71_EL71_From_0008.bin'
            old.touch()
            old_update = folder / 'FW89-7654321_E71_EL71.upd89'
            old_apps = folder / 'FW89-7654321_E71_EL71_Apps.pkg89'
            old_update.touch()
            old_apps.touch()
            new = folder / 'FW89-1234567-dirty_E71_EL71_From_0008.bin'
            gen = root / 'build' / (image) / 'gen'
            gen.mkdir(parents=True)
            core = b'debug'.ljust(0x3c, b'\0') + b'CJKTFW89'.ljust(0x18, b'\0') + b'240x320\0'
            (gen.parent / f'fw89-{image}.img').write_bytes(core)
            (gen.parent / 'packages/obj').mkdir(parents=True)
            for n in ('clock.elf', 'codecs.so', 'video.pkg89'):
                (gen.parent / 'packages' / n).touch()
            (gen.parent / 'packages/packages.txt').write_text('clock.elf\ncodecs.so\nvideo.pkg89\n')
            (gen.parent / 'packages/dropped.elf').touch()  # an earlier build's
            (gen / 'fw89_embedded.h').write_text('resources_e71[] resources_el71[]')
            board = root / 'build/e71/gen'
            board.mkdir(parents=True)
            (board / 'flashmap.json').write_text(
                '{"flash":{"base":0,"block":262144,"apps_min":16777216,'
                '"region":[{"kind":"fw","start":524288,"size":7864320},'
                '{"kind":"apps","start":8388608,"size":8388608},{"kind":"apps","start":16777216,"size":8388608}]}}')
            ready = threading.Event()

            def ram(*args):
                self.assertTrue(ready.wait(5), 'publication blocked on RAM')
                self.assertEqual(new.read_bytes(), core)
                self.assertFalse(old.exists() or old_update.exists() or old_apps.exists())
                self.assertIn(new.name, (folder / 'SHA256SUMS').read_text())
                return {}

            def run(cmd, *args, **kwargs):
                if '--apps-out' in cmd:
                    self.assertEqual(cmd[2:5], ['apps', '--board', 'e71'])
                    self.assertNotIn('--base', cmd)
                    pattern = cmd[cmd.index('--apps-out') + 1]
                    Path(pattern.format(n=1, **{'from': '0080'})).write_bytes(b'apps1')
                if 'collect' in cmd:
                    self.assertEqual([Path(p).name for p in cmd[-3:]], ['clock.elf', 'codecs.so', 'video.pkg89'])
                    Path(cmd[cmd.index('-o') + 1]).write_bytes(b'all apps')
                return 0

            argv = ['kit.py', '--kit', temp, '--board', 'el71', '--quick', '-j', '1']
            with patch.object(sys, 'argv', argv), patch.multiple(
                    kit, ROOT=root, commit=lambda: '1234567-dirty', base=lambda *a, **kw: root,
                    load_env=lambda _: {'FW89_FULLFLASH_EL71': 'only.bin'},
                    build_loader=lambda *a: None, build_ram=ram, build_emu=lambda *a: {},
                    run=run, say=lambda msg: ready.set() if str(new) in msg else None):
                self.assertEqual(kit.main(), 0)
            self.assertIn(new.name, (root / 'BUILD.txt').read_text())
            # The apps area (D111), one file per run: flash map 5's EL71/E71 apps regions touch, so
            # one file from 0x800000 (where fw ends) to the end of the apps area.
            self.assertEqual((folder / 'FW89-1234567-dirty_E71_EL71_Apps1_From_0080.bin').read_bytes(), b'apps1')
            self.assertFalse(list(folder.glob('*_Apps2_*')))
            # The single file to share: the core at 0x80000, erased up to 0x800000, the apps area.
            full = (folder / 'FW89-1234567-dirty_E71_EL71_Full_From_0008.bin').read_bytes()
            self.assertEqual(full, core + b'\xff' * (0x780000 - len(core)) + b'apps1')
            self.assertIn('_Full_From_0008.bin', (folder / 'SHA256SUMS').read_text())
            # What a phone installs by itself: the core as an update, the packages in one file.
            stem = 'FW89-1234567-dirty_E71_EL71'
            with zipfile.ZipFile(folder / f'{stem}.upd89') as z:
                self.assertEqual(z.read('00080000.bin'), core)
                self.assertIn('Image: 240x320\n', z.read('manifest').decode())
            self.assertEqual((folder / f'{stem}_Apps.pkg89').read_bytes(), b'all apps')
            self.assertIn(f'{stem}_Apps.pkg89', (folder / 'SHA256SUMS').read_text())

    def test_full_install_refusals(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            img, apps = root / 'core.img', root / 'apps.bin'
            img.write_bytes(b'x' * 0x100)
            apps.write_bytes(b'\xff' * 0x40)
            out = root / 'full.bin'
            kit.full_install(out, img, 0x80000, [(0x80100, apps)])
            self.assertEqual(out.read_bytes(), b'x' * 0x100 + b'\xff' * 0x40)
            with self.assertRaisesRegex(kit.KitError, '2 runs'):
                kit.full_install(out, img, 0x80000, [(0x80100, apps), (0x90000, apps)])
            with self.assertRaisesRegex(kit.KitError, 'overlaps the core'):
                kit.full_install(out, img, 0x80000, [(0x800ff, apps)])

    def test_generic_s66_install(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            def run(cmd, *args, **kwargs):
                if '--apps-out' in cmd:
                    self.assertEqual(cmd[2:5], ['apps', '--board', 's66'])
                    self.assertNotIn('--base', cmd)
                    Path(cmd[cmd.index('--apps-out') + 1]).write_bytes(b'apps')
                    Path(cmd[cmd.index('--apps-b-out') + 1]).write_bytes(b'apps b')
                if 'collect' in cmd:
                    collected.append([Path(p).name for p in cmd[cmd.index('--title') + 2:]])
                    Path(cmd[cmd.index('-o') + 1]).write_bytes(b'all apps')
                return 0

            packages = root / 'build/sgold/packages'
            packages.mkdir(parents=True)
            names = ['clock.elf', 'ffmpeg.pkg89', 'j2me.pkg89']
            (packages / 'packages.txt').write_text('\n'.join(names) + '\n')
            for name in [*names, 'cjkfont.so', 'ffmpeg-extra.pkg89', 'ssh.pkg89']:
                (packages / name).touch()
            image = root / 'build/sgold/fw89-sgold.img'
            image.write_bytes(b'image')

            def install(data, stem, apps, apps_b):
                self.assertEqual((data, apps, apps_b), (b'image', b'apps', b'apps b'))
                return {f'{stem}_Firmware_From_0084.bin': (0x840000, b'body'),
                        'FW89_SGOLD_Start-1_From_0008.bin': (0x80000, b'start')}

            def pack(out, data, version):
                self.assertEqual((data, version), (b'image', '1234567'))
                out.write_bytes(b'update')

            collected = []
            with patch.multiple(kit, ROOT=root, run=run, say=lambda msg: None, base=lambda *a, **kw: root), \
                    patch.object(kit.sgold_update, 'pack', pack), \
                    patch.object(kit.sgold_universal, 'files', install):
                files = kit.build_flash('sgold', ['s66'], root, root, {'FW89_KIT_REV': '1234567'})
            self.assertEqual(list(files), [f'flasher/sgold/FW89{n}'
                                           for n in ('-1234567_SGOLD.upd89', '-1234567_SGOLD_Apps.pkg89',
                                                     '-1234567_SGOLD_CJK_font.so',
                                                     '-1234567_SGOLD_Extra_video_codecs.pkg89',
                                                     '-1234567_SGOLD_Firmware_From_0084.bin',
                                                     '-1234567_SGOLD_Java.pkg89',
                                                     '-1234567_SGOLD_SSH_server.pkg89',
                                                     '_SGOLD_Start-1_From_0008.bin')])
            self.assertEqual(collected, [['clock.elf'], ['j2me.pkg89']])

    def test_unsaved_layout(self):
        """No install files from an image whose places aren't saved, except when asked for."""
        with patch.object(kit, 'run', return_value=1) as run:
            with self.assertRaisesRegex(kit.KitError, 'save-layout'):
                kit.check_layout('sgold2-132x176', Path('/logs'), {})
            self.assertEqual(run.call_args[0][0][-2:], ['check', 'build/sgold2-132x176'])
            run.reset_mock()
            kit.check_layout('sgold2-132x176', Path('/logs'), {'FW89_UNSAVED_LAYOUT': '1'})
            run.assert_not_called()

    def test_report(self):
        """BUILD.txt after --flasher-only names the new files and keeps what it said on the rest."""
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            report = root / 'BUILD.txt'
            report.write_text('FW89 old, built 2026-01-01 00:00 by tools/kit.py.\n\n'
                              's75: FW89 old, emulator tests PASS\n  s75/fw89-s75.bin\n'
                              'sgold2-132x176: flash install, FW89 old\n  flasher/old.bin\n'
                              'sgold2-240x320: flash install, FW89 old\n  flasher/other.bin\n')

            def main(flash, status):
                argv = ['kit.py', '--kit', temp, '--board', 's75', '--flasher-only']
                with patch.object(sys, 'argv', argv), patch.multiple(
                        kit, ROOT=root, commit=lambda: 'new', say=lambda msg: None,
                        base=lambda *a, **kw: root, install_flash=lambda *a: None, build_firmware=lambda *a: None, build_flash=flash):
                    if status:
                        with self.assertRaises(kit.KitError):
                            kit.main()
                    else:
                        self.assertEqual(kit.main(), 0)

            def fail(*args):
                raise kit.KitError('no build')

            before = report.read_text()
            main(fail, 2)
            self.assertEqual(report.read_text(), before)
            main(lambda *a: {'flasher/new.bin': root}, 0)
            head, rest = report.read_text().split('\n\n', 1)
            self.assertRegex(head, '^FW89 new, built ')
            self.assertEqual(rest, 'sgold2-132x176: flash install, FW89 new\n  flasher/new.bin\n'
                             's75: FW89 old, emulator tests PASS\n  s75/fw89-s75.bin\n'
                             'sgold2-240x320: flash install, FW89 old\n  flasher/other.bin\n')

    def plan(self, *args):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        (root / 'vkp').mkdir()
        (root / 'vkp/build.py').touch()
        self.readme = root / 'emu/README.txt'
        self.readme.parent.mkdir()
        self.readme.write_text('old\nrest\n')
        self.messages = []
        with patch.object(sys, 'argv', ['kit.py', '--kit', str(root), '--quick', *args]), \
                patch.multiple(kit, ROOT=root, commit=lambda: 'test', say=self.messages.append,
                               base=lambda *args, **kwargs: root,
                               install_flash=lambda *args: None), \
                patch.object(kit, 'build_loader', return_value=None) as loader, \
                patch.object(kit, 'run', return_value=0) as run, \
                patch.object(kit, 'build_flash', return_value={}) as flash, \
                patch.object(kit, 'install') as install:
            self.assertEqual(kit.main(), 0)
        self.loader_built = loader.called
        self.scripts = [call.args[0][1] for call in run.call_args_list]
        self.commands = [call.args[0][2:] for call in run.call_args_list]
        self.shared_flash = {c.args[0] for c in flash.call_args_list}
        self.files = {p for call in install.call_args_list for p in call.args[1]}

    def test_docker_fetches_missing_sources_before_build(self):
        with patch.dict('os.environ', {'FW89_DOCKER_KIT': '1'}):
            self.plan('--flasher-only', '--board', 'el71')
        self.assertEqual(self.scripts, ['tools/telephony/fetch_osmocom.py', 'tools/fw89.py'])

    def test_new_kit_without_backups(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / 'kit.env').write_text('FW89_FULLFLASH_EL71=missing\n')
            argv = ['kit.py', '--kit', temp, '--board', 'el71']
            with patch.dict('os.environ', {'PATH': '/bin'}, clear=True), patch.object(sys, 'argv', argv), \
                    patch.multiple(kit, ROOT=root, commit=lambda: 'test', say=lambda text: None), \
                    patch.object(kit, 'build_firmware') as build, patch.object(kit, 'build_flash', return_value={}), \
                    patch.object(kit, 'install_flash'), patch.object(kit, 'base', side_effect=AssertionError):
                self.assertEqual(kit.main(), 0)
                self.assertNotIn('FW89_FULLFLASH_EL71', build.call_args.args[-1])
                backup = root / 'phone.bin'
                with backup.open('wb') as stream:
                    stream.seek(0x8fc70)
                    stream.write(b'S75')
                    stream.truncate(64 << 20)
                argv[-2:] = ['--fullflash', str(backup)]
                self.assertEqual(kit.main(), 0)
                self.assertEqual(build.call_args.args[0], 'sgold2-132x176')
                self.assertEqual(build.call_args.args[-1]['FW89_FULLFLASH_S75'], str(backup))
                argv.extend(['--image', 'sgold2-132x176'])
                self.assertEqual(kit.main(), 0)
                self.assertEqual(build.call_args.args[-1]['FW89_FULLFLASH_S75'], str(backup))
                argv[-1] = 'sgold'
                with patch('sys.stderr'), self.assertRaises(SystemExit) as error:
                    kit.main()
                self.assertEqual(error.exception.code, 2)

    def test_emulator_needs_backup(self):
        with self.assertRaisesRegex(kit.KitError, 'FW89_FULLFLASH_EL71'):
            kit.base({}, 'el71', emu=True)

    def test_default(self):
        self.plan()
        self.assertTrue(self.loader_built)
        self.assertEqual(self.shared_flash, {'sgold2-240x320', 'sgold2-132x176',
                                            'sgold'})
        self.assertEqual(len(self.commands), 12)  # three shared builds, four RAM (no E71 or C81), five emulator
        self.assertIn(['build', '--board', 'sgold', '--ram'], self.commands)
        self.assertFalse(any(p.startswith('sdcard/') for p in self.files))

    def test_e71_skips_loader(self):
        self.plan('--board', 'e71')
        self.assertFalse(self.loader_built)
        self.assertEqual(self.files, {'emu/fw89-e71-emu.bin'})
        self.assertEqual(self.shared_flash, {'sgold2-240x320'})

    def test_ram_card(self):
        self.plan('--board', 's68', '--ram-only', '--sdcard')
        self.assertEqual(self.commands, [['build', '--board', 's68', '--ram']])
        self.assertFalse(self.shared_flash)
        self.assertIn('sdcard/s68/fw89.img', self.files)
        self.assertEqual(self.readme.read_text(), 'old\nrest\n')

    def test_emu(self):
        self.plan('--board', 'e71', '--emu-only')
        self.assertEqual([cmd[0] for cmd in self.commands], ['build', 'flash'])
        self.assertRegex(self.readme.read_text(),
                         r'^FW89 in the emulator \(pmb887x-emu\), built \d{4}-\d\d-\d\d from FW89 test\.\nrest\n$')
        self.assertFalse(self.shared_flash)
        self.assertEqual(self.files, {'emu/fw89-e71-emu.bin'})

    def test_host_output_before_build(self):
        with patch.dict('os.environ', {'DOCKER_KIT_OUTPUT': '/host/my kit'}):
            self.plan('--image', 'sgold', '--flasher-only')
        self.assertEqual(self.messages[:2], ['Output directory: /host/my kit',
                                       'sgold install files: /host/my kit/flasher/sgold'])

    def test_image_selection(self):
        self.plan('--image', 'sgold', '--image=sgold2-240x320', '--image', 'sgold', '--flasher-only')
        self.assertEqual(self.shared_flash, {'sgold', 'sgold2-240x320'})
        self.assertCountEqual(self.commands, [['build', '--board', name] for name in self.shared_flash])

    def test_image_hardware_targets(self):
        self.plan('--image', 'sgold2-132x176', '--emu-only')
        self.assertEqual(self.files, {f'emu/fw89-{b}-emu.bin' for b in ('s75', 's68', 'c81')})

    def test_flasher_only(self):
        self.plan('--board', 's75', '--flasher-only')
        self.assertEqual(self.shared_flash, {'sgold2-132x176'})
        self.assertEqual(self.commands, [['build', '--board', 'sgold2-132x176']])
