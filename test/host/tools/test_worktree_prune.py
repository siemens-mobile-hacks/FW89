# SPDX-License-Identifier: MIT
"""scripts/worktree-prune.py on a scratch repository with a submodule and one worktree per case."""
import importlib.util
import os
import subprocess
import tempfile
import time
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('worktree_prune', ROOT / 'scripts/worktree-prune.py')
wp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wp)

ENV = {**{k: v for k, v in os.environ.items() if not k.startswith('GIT_')},
       'GIT_AUTHOR_NAME': 't', 'GIT_AUTHOR_EMAIL': 't@t', 'GIT_COMMITTER_NAME': 't',
       'GIT_COMMITTER_EMAIL': 't@t', 'GIT_CONFIG_GLOBAL': '/dev/null', 'GIT_CONFIG_NOSYSTEM': '1'}


def run(cwd, *args):
	subprocess.run(['git', '-c', 'protocol.file.allow=always', *args], cwd=cwd, env=ENV,
	               check=True, capture_output=True)


class WorktreePrune(unittest.TestCase):
	def setUp(self):
		self.tmp = tempfile.TemporaryDirectory()
		t = Path(self.tmp.name)
		os.environ.update({k: v for k, v in ENV.items() if k.startswith('GIT_')})
		sub = t / 'sub'
		nested = t / 'nested-lib'
		for repo in (sub, nested):
			repo.mkdir()
			run(repo, 'init', '-q', '-b', 'main')
		(nested / 'f').write_text('1')
		run(nested, 'add', 'f')
		run(nested, 'commit', '-q', '-m', 'n')
		(sub / 'f').write_text('1')
		run(sub, 'add', 'f')
		run(sub, 'submodule', '-q', 'add', str(nested), 'nested')
		run(sub, 'commit', '-q', '-m', 's')
		self.repo = t / 'repo'
		self.repo.mkdir()
		run(self.repo, 'init', '-q', '-b', 'main')
		(self.repo / '.gitignore').write_text('build/\n')
		run(self.repo, 'add', '.gitignore')
		run(self.repo, 'submodule', '-q', 'add', str(sub), 'third_party/sub')
		run(self.repo, 'commit', '-q', '-m', 'base')
		run(self.repo, 'submodule', '-q', 'update', '--init', '--recursive')
		self.wt = {}
		for name in ('merged', 'ahead', 'dirty', 'locked', 'subcommit', 'build', 'stash', 'tag', 'nested', 'fetched'):
			path = t / name
			run(self.repo, 'worktree', 'add', '-q', '-b', f'b-{name}', str(path))
			run(path, 'submodule', '-q', 'update', '--init', '--recursive')
			self.wt[name] = path
		run(self.wt['ahead'], 'commit', '-q', '--allow-empty', '-m', 'work')
		(self.wt['dirty'] / 'new.c').write_text('x')
		run(self.repo, 'worktree', 'lock', '--reason', 'keep', str(self.wt['locked']))
		run(self.wt['subcommit'] / 'third_party/sub', 'checkout', '-q', '-b', 'work')
		run(self.wt['subcommit'] / 'third_party/sub', 'commit', '-q', '--allow-empty', '-m', 'sub')
		run(self.wt['subcommit'] / 'third_party/sub', 'checkout', '-q', '-')
		# Two stashes: refs/stash names the second only.
		for text in ('2', '3'):
			(self.wt['stash'] / 'third_party/sub/f').write_text(text)
			run(self.wt['stash'] / 'third_party/sub', 'stash', '-q')
		tagged = self.wt['tag'] / 'third_party/sub'
		run(tagged, 'commit', '-q', '--allow-empty', '-m', 'tagged')
		run(tagged, 'tag', 'keep')
		run(tagged, 'checkout', '-q', 'HEAD~')
		inner = self.wt['nested'] / 'third_party/sub/nested'
		(inner / 'f').write_text('2')
		run(inner, 'stash', '-q')
		# A tag that came from the submodule's remote with its branch, which the main checkout lacks.
		run(sub, 'commit', '-q', '--allow-empty', '-m', 'newer')
		run(sub, 'tag', 'v2')
		run(self.wt['fetched'] / 'third_party/sub', 'fetch', '-q', '--tags', 'origin')
		(self.wt['build'] / 'build').mkdir()
		(self.wt['build'] / 'build/out.o').write_text('o')

	def tearDown(self):
		self.tmp.cleanup()

	def reasons(self, min_age=0):
		got = {}
		for wt in wp.worktrees(self.repo):
			for name, path in self.wt.items():
				if wt['path'].resolve() == path.resolve():
					got[name] = wp.keep_reasons(wt, self.repo, 'main', min_age, time.time())
		return got

	def test_verdicts(self):
		r = self.reasons()
		self.assertEqual(r['merged'], [])
		self.assertEqual(r['build'], [], 'ignored build output is not a change')
		self.assertIn('1 commit(s) not on main', r['ahead'])
		self.assertIn('uncommitted changes', r['dirty'])
		self.assertEqual(r['locked'], ['locked (keep)'])
		self.assertTrue(any(x.startswith('submodule commits only here: third_party/sub')
		                    for x in r['subcommit']), r['subcommit'])
		self.assertEqual(r['fetched'], [], 'the remote has what was fetched from it')
		for name, ref in (('stash', '(stash)'), ('tag', '(tags/keep)'), ('nested', '(stash)')):
			self.assertEqual(len(r[name]), 1, r[name])
			self.assertIn(ref, r[name][0])
		self.assertEqual(r['stash'][0].count('(stash)'), 2, r['stash'])
		self.assertIn('third_party/sub/nested ', r['nested'][0])

	def test_stale_builds(self):
		tree = self.wt['build']
		old = time.time() - 3 * 86400
		kept = ('build/gsmnet-sgsn', 'build/teakra', 'build/cache')
		for name in ('build/old/cmake', 'build/new/cmake', 'build/run/oldrun', 'build/run/newrun',
		             *kept):
			(tree / name).mkdir(parents=True, exist_ok=True)
			(tree / name / 'f').write_text('x')
		for name in ('build/old/cmake/f', 'build/old/cmake', 'build/old', 'build/run/oldrun/f',
		             'build/run/oldrun', 'build/out.o', *(f'{k}/f' for k in kept), *kept):
			os.utime(tree / name, (old, old))
		got = sorted(p.relative_to(tree).as_posix() for p in wp.stale_builds(tree, 2, 1, time.time()))
		self.assertEqual(got, ['build/old', 'build/run/oldrun'])

	def test_stale_test_folders(self):
		tree = self.wt['build']
		old = time.time() - 1.5 * 86400
		tests = ('build/check/t', 'build/img/t', 'build/img/plain', 'build/kit/phone', 'build/run/t')
		(tree / 'build/img/cmake').mkdir(parents=True)
		for name in tests:
			(tree / name).mkdir(parents=True)
			(tree / name / ('f' if name.endswith('plain') else 'flash.bin')).write_text('x')
		for name in tests:
			for f in (*(tree / name).iterdir(), tree / name):
				os.utime(f, (old, old))
		def got(*days):
			return [p.relative_to(tree).as_posix() for p in wp.stale_builds(tree, *days, time.time())]
		self.assertEqual(got(2, 1), ['build/check/t', 'build/img/t', 'build/run/t'])
		self.assertEqual(got(2, 0), [])

	def test_in_a_hook(self):
		"""git gives a hook its own worktree's GIT_DIR, which must not stand for every worktree."""
		wt = self.wt['merged']
		(wt / 'staged').write_text('x')
		run(self.wt['ahead'], 'commit', '-q', '--allow-empty', '-m', 'more')
		gitdir = str(self.repo / '.git/worktrees/ahead')
		os.environ.update(GIT_DIR=gitdir, GIT_INDEX_FILE=f'{gitdir}/index')
		try:
			r = self.reasons()
		finally:
			del os.environ['GIT_DIR'], os.environ['GIT_INDEX_FILE']
		self.assertEqual(r['merged'], ['uncommitted changes'])
		self.assertEqual(r['build'], [])

	def test_published_branch(self):
		"""A submodule branch that its remote has is no loss, though the main checkout lacks it."""
		lib = self.wt['fetched'] / 'third_party/sub'
		run(lib, 'checkout', '-q', '-b', 'newer', 'origin/main')
		run(lib, 'checkout', '-q', '-')
		self.assertEqual(self.reasons()['fetched'], [])

	def test_locked_builds_stay(self):
		old = time.time() - 9 * 86400
		for name in ('locked', 'build'):
			d = self.wt[name] / 'build/run/x'
			d.mkdir(parents=True)
			os.utime(d, (old, old))
		with unittest.mock.patch.object(wp.sys, 'argv', ['p', '--repo', str(self.repo), '--remove',
		                                                 '--min-age', '100']):
			wp.main()
		self.assertTrue((self.wt['locked'] / 'build/run/x').exists())
		self.assertFalse((self.wt['build'] / 'build/run/x').exists())

	def test_min_age_keeps_fresh(self):
		self.assertTrue(all(self.reasons(min_age=1).values()))


if __name__ == '__main__':
	unittest.main()
