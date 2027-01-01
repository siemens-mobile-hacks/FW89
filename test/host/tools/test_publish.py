# SPDX-License-Identifier: MIT
"""Store publication without touching the configured store or the developer's Git index."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import publish  # noqa: E402


class PublishTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        root = patch.object(publish, 'ROOT', self.root)
        root.start()
        self.addCleanup(root.stop)

    def test_version_commit_includes_only_app_manifests(self):
        def git(*args):
            return subprocess.check_output(['git', *args], cwd=self.root, text=True).strip()

        git('init', '-q')
        git('config', 'user.name', 'Test')
        git('config', 'user.email', 'test@example.invalid')
        path = self.root / 'fw89.json'
        path.write_text('{"name":"sample", "version": "1.9", "libraries": {"zip": {"version":"1.9"}}}\n')
        git('add', 'fw89.json')
        git('commit', '-qm', 'initial')
        old = publish.revision()
        other = self.root / 'unrelated'
        other.write_text('pending')
        git('add', other)
        with self.assertRaisesRegex(ValueError, 'tracked'):
            publish.revision()
        publish.commit_versions({path: publish.bump(path)})
        self.assertNotEqual(git('rev-parse', 'HEAD'), old)
        self.assertEqual(git('diff', '--cached', '--name-only'), 'unrelated')
        self.assertEqual(path.read_text(), '{"name":"sample", "version": "1.9.1", "libraries": {"zip": {"version":"1.9"}}}\n')
        self.assertEqual(json.loads(publish.bump(path))['version'], '1.9.2')

    def test_next_release(self):
        target, previous = publish.next_release(self.root, '2027-01-01')
        self.assertIsNone(previous)
        self.assertEqual(target.name, '2027-01-01-01')
        target.mkdir()
        self.assertEqual(publish.next_release(self.root, '2027-01-01'),
                         (self.root / '2027-01-01-02', target))
        self.assertEqual(publish.next_release(self.root, '2027-01-02')[0].name, '2027-01-02-01')
        with self.assertRaises(ValueError):
            publish.next_release(self.root, '2026-12-31')

    def test_only_conflicting_versions_are_bumped(self):
        conflict = subprocess.CompletedProcess([], 1, 'package contents changed. Increase the application version')
        same = subprocess.CompletedProcess([], 0, '0 to change')
        with patch.object(publish, 'prepare', side_effect=[conflict, same, conflict]):
            changed = publish.prepare_firmware_apps(None, None, {'a': 'first', 'b': 'second'})
        self.assertEqual(changed, ['second'])
        with patch.object(publish, 'prepare', return_value=subprocess.CompletedProcess([], 1, 'bad SDK')):
            with self.assertRaises(subprocess.CalledProcessError):
                publish.prepare_firmware_apps(None, None, {})

    def test_publish_failure_restores_uploads(self):
        old = self.root / 'uploads/apps/app'
        new = self.root / 'next'
        release = self.root / 'release'
        backup = self.root / 'backup'
        for d in [old, new, release, backup]:
            d.mkdir(parents=True)
        (old / 'app').write_text('original')
        (new / 'app').write_text('changed')
        target = self.root / 'uploads/testing/2027-01-01-01'

        def fail(*args, **kwargs):
            self.assertEqual((old / 'app').read_text(), 'changed')
            self.assertTrue(target.exists())
            raise ValueError('bad package')

        with patch.object(subprocess, 'run', side_effect=fail), self.assertRaisesRegex(ValueError, 'bad package'):
            publish.publish(self.root, [(new, old), (release, target)], backup)
        self.assertFalse(target.exists())
        self.assertEqual((old / 'app').read_text(), 'original')

    def test_kit_requires_matching_commits(self):
        image = self.root / 'flasher/test'
        image.mkdir(parents=True)
        for suffix in ('upd89', 'exports.json'):
            (image / ('test.' + suffix)).write_text('data')
        (image / 'test.release.json').write_text(json.dumps({
            'commit': 'abcd123', 'platform': 'test', 'packages': [],
        }))
        with patch.object(publish.kit, 'FLASH_IMAGES', ['test']):
            with self.assertRaisesRegex(ValueError, 'commit'):
                publish.stage_release(self.root, self.root / 'bad', 'abc9999', None)
            for name in ['first', 'second']:
                publish.stage_release(self.root, self.root / name, 'abcd1234', '1.2.3')
            self.assertEqual(publish.fingerprint(self.root / 'first'), publish.fingerprint(self.root / 'second'))
            self.assertEqual((self.root / 'first/VERSION').read_text(), '1.2.3\n')

    def test_dry_run_then_publish_once_to_empty_store(self):
        store = self.root / 'store'
        (store / 'vendor').mkdir(parents=True)
        (store / 'vendor/autoload.php').touch()
        (store / 'sources.json').write_text('{"apps":{"telegram":{}}}')

        def stage(folder, dest, commit, version):
            dest.mkdir()
            (dest / 'VERSION').write_text(version)
            (dest / 'test.release.json').write_text(commit)

        def external(store, apps, names):
            self.assertEqual(names, ['telegram'])
            (apps / 'telegram').mkdir(exist_ok=True)
            (apps / 'telegram/test').write_text('package')
            return subprocess.CompletedProcess([], 0, '')

        with (patch.object(publish, 'BUILD', self.root),
              patch.object(publish, 'revision', return_value='abc1234'),
              patch.object(publish, 'build'), patch.object(publish, 'inventory'),
              patch.object(publish, 'stage_release', side_effect=stage),
              patch.object(publish, 'prepare_firmware_apps', return_value=[]),
              patch.object(publish, 'prepare', side_effect=external),
              patch.object(subprocess, 'run') as command):
            publish.run(store, 'testing', '1.2.3', True)
            self.assertFalse((store / 'uploads').exists())
            command.assert_not_called()
            publish.run(store, 'testing', '1.2.3', False)
            publish.run(store, 'testing', '1.2.3', False)
            command.assert_called_once_with(['php', 'bin/console', 'store:publish'], cwd=store, check=True)
            self.assertEqual(len(list((store / 'uploads/testing').iterdir())), 1)
            self.assertFalse((store / 'uploads/stable').exists())
            self.assertEqual((store / 'uploads/apps/telegram/test').read_text(), 'package')

    def test_same_plan_ignores_install_image_variation(self):
        previous = self.root / 'old'
        release = self.root / 'new'
        for folder in [previous, release]:
            folder.mkdir()
            (folder / 'image.release.json').write_text('plan')
            (folder / 'install.bin').write_text(folder.name)
        self.assertTrue(publish.same_release(previous, release))
        (release / 'VERSION').write_text('0.2.1')
        self.assertFalse(publish.same_release(previous, release))
        (previous / 'VERSION').write_text('0.2.1')
        (release / 'image.release.json').write_text('other plan')
        self.assertFalse(publish.same_release(previous, release))
