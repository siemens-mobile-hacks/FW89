# SPDX-License-Identifier: MIT
"""scripts/library-pins.py on scratch repositories: a library with a network origin, a local clone
of it, and a tree that has the clone as a submodule."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from test_worktree_prune import ENV, run

ROOT = Path(__file__).resolve().parents[3]


class LibraryPins(unittest.TestCase):
	def setUp(self):
		self.tmp = tempfile.TemporaryDirectory()
		t = Path(self.tmp.name)
		self.lib, self.tree = t / 'lib', t / 'tree'
		for repo in (self.lib, self.tree):
			repo.mkdir()
			run(repo, 'init', '-q', '-b', 'main')
		run(self.lib, 'commit', '-q', '--allow-empty', '-m', 'published')
		run(self.lib, 'remote', 'add', 'origin', 'git@example.invalid:lib.git')
		run(self.lib, 'update-ref', 'refs/remotes/origin/main', 'HEAD')
		run(self.tree, 'submodule', '-q', 'add', str(self.lib), 'third_party/lib')
		run(self.tree, 'config', '-f', '.gitmodules', 'submodule.third_party/lib.url', '../lib')

	def tearDown(self):
		self.tmp.cleanup()

	def pins(self, *args):
		r = subprocess.run([sys.executable, ROOT / 'scripts/library-pins.py', '--root', self.tree,
		                    *args], env=ENV, capture_output=True, text=True)
		return r.returncode, r.stdout

	def test_published(self):
		status, out = self.pins('--strict')
		self.assertEqual(status, 0, out)
		self.assertIn('ok: third_party/lib', out)

	def test_local_commit(self):
		# On the local library's main, and so on the submodule's origin/main, but not published.
		run(self.lib, 'commit', '-q', '--allow-empty', '-m', 'local')
		sub = self.tree / 'third_party/lib'
		run(sub, 'fetch', '-q')
		run(sub, 'checkout', '-q', 'origin/main')
		run(self.tree, 'add', 'third_party/lib')
		status, out = self.pins()
		self.assertEqual(status, 0, out)
		self.assertIn('warning: third_party/lib', out)
		self.assertEqual(self.pins('--strict')[0], 1)
		run(self.lib, 'update-ref', 'refs/remotes/origin/main', 'HEAD')
		self.assertEqual(self.pins('--strict')[0], 0)

	def test_not_checkable(self):
		run(self.lib, 'remote', 'remove', 'origin')
		self.assertEqual(self.pins()[0], 0)
		self.assertEqual(self.pins('--strict')[0], 1)


if __name__ == '__main__':
	unittest.main()
