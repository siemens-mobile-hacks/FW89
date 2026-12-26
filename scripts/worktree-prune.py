#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Lists, and with --remove deletes, stale worktrees of this repository.

A worktree is stale when nothing in it would be lost and nobody is using it:
  - it is not locked (`git worktree lock --reason "..." <path>` keeps one for good);
  - its HEAD is on main (an ancestor of --main);
  - `git status` shows nothing, untracked files included (ignored build output doesn't count);
  - every HEAD, branch, tag, stash and other local ref of its submodules, nested ones too, also
    exists in the main checkout's submodule (worktree-setup.sh borrows objects from there, so a
    commit made in a worktree's submodule lives only in that worktree), or is on a branch of the
    submodule's remote;
  - no process has its current directory inside it;
  - git has not touched it (HEAD, index, reflog) for --min-age hours, so a fresh worktree whose
    branch has no commits yet isn't taken from the agent that just made it.
--delete-branches then deletes the removed worktrees' branches with `git branch -d`, which
refuses any branch not merged.

Build folders are a cache kept while builds reuse them: a build/<name> folder, or a run folder
under build/run, untouched for --build-max-age days (2) is stale, in the main tree and in every
worktree, unless a process uses it.

--install-hook writes a post-merge hook that runs `--remove --delete-branches` in the background
after every merge in any worktree, logging to <git common dir>/worktree-prune.log.
"""
import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

HOOK_MARK = '# worktree-prune.py hook'
# Only read once made, and costly to make again (network, sudo, a stock boot): /workspace is mounted
# noatime, so their age says nothing about their use.
SOURCE_CACHES = {'nuttx-archives', 'agave-source', 'osmocom-src', 'gsmnet-sgsn', 'teakra', 'cache'}


LOCAL_ENV = {'GIT_DIR', 'GIT_WORK_TREE', 'GIT_INDEX_FILE', 'GIT_COMMON_DIR', 'GIT_PREFIX',
             'GIT_OBJECT_DIRECTORY', 'GIT_ALTERNATE_OBJECT_DIRECTORIES'}


def git(cwd, *args, check=True):
	# In a hook git sets GIT_DIR and GIT_INDEX_FILE, which would win over cwd.
	env = {k: v for k, v in os.environ.items() if k not in LOCAL_ENV}
	r = subprocess.run(['git', '-C', str(cwd), *args], capture_output=True, text=True, env=env)
	if check and r.returncode != 0:
		raise RuntimeError(f'git {" ".join(args)} in {cwd}: {r.stderr.strip()}')
	return r


def worktrees(repo):
	"""`git worktree list --porcelain` as dicts: path, head, branch, locked (reason or None)."""
	out, cur = [], None
	for line in git(repo, 'worktree', 'list', '--porcelain').stdout.splitlines() + ['']:
		if not line:
			if cur:
				out.append(cur)
			cur = None
			continue
		key, _, value = line.partition(' ')
		if key == 'worktree':
			cur = {'path': Path(value), 'head': None, 'branch': None, 'locked': None,
			       'prunable': False}
		elif key == 'HEAD':
			cur['head'] = value
		elif key == 'branch':
			cur['branch'] = value.removeprefix('refs/heads/')
		elif key == 'locked':
			cur['locked'] = value or 'locked'
		elif key == 'prunable':
			cur['prunable'] = True
	return out


def last_used(path):
	"""Newest mtime of the worktree's HEAD, index and reflog in its git dir."""
	gitdir = Path(git(path, 'rev-parse', '--absolute-git-dir').stdout.strip())
	times = [(gitdir / f).stat().st_mtime for f in ('HEAD', 'index', 'logs/HEAD')
	         if (gitdir / f).exists()]
	return max(times, default=0)


def users(path):
	"""PIDs whose current directory is inside path."""
	pids = []
	root = str(path.resolve())
	for proc in Path('/proc').iterdir():
		if not proc.name.isdigit():
			continue
		try:
			cwd = os.readlink(proc / 'cwd')
		except OSError:
			continue
		if cwd == root or cwd.startswith(root + '/'):
			pids.append(int(proc.name))
	return pids


def busy(path):
	"""Whether a process has its current directory in path or names path on its command line (an
	emulator run's flash copy)."""
	if users(path):
		return True
	root = str(path.resolve())
	for proc in Path('/proc').iterdir():
		if not proc.name.isdigit():
			continue
		try:
			if root.encode() in (proc / 'cmdline').read_bytes():
				return True
		except OSError:
			continue
	return False


def newest_mtime(path, depth=2):
	"""Newest mtime of path and its entries down to depth levels: a build writes .ninja_log or its
	image near the top of its folder, so this follows builds without walking the whole tree."""
	newest = path.lstat().st_mtime
	if depth and path.is_dir() and not path.is_symlink():
		try:
			children = list(path.iterdir())
		except OSError:
			return newest
		for child in children:
			try:
				newest = max(newest, newest_mtime(child, depth - 1))
			except OSError:
				continue
	return newest


def stale_builds(tree, max_age_days, run_max_age_days, now):
	"""build/<name> folders no build has touched for max_age_days, and emulator tests' folders
	(build/run/*, build/check/*, and build/<image>/<test> with a flash in it) untouched for
	run_max_age_days. 0 keeps them."""
	build = tree / 'build'
	if not build.is_dir():
		return []
	def stale(folder, days):
		return days > 0 and (now - newest_mtime(folder)) / 86400 >= days and not busy(folder)

	found = []
	for entry in sorted(build.iterdir()):
		if entry.name in SOURCE_CACHES or not entry.is_dir() or entry.is_symlink():
			continue
		runs = entry.name in ('run', 'check')
		image = (entry / 'cmake').is_dir()
		if not runs and stale(entry, max_age_days):
			found.append(entry)
			continue
		found += [p for p in sorted(entry.iterdir()) if p.is_dir() and not p.is_symlink() and
		          (runs or image and (p / 'flash.bin').is_file()) and stale(p, run_max_age_days)]
	return found


def submodule_losses(path, main_checkout, prefix=''):
	"""What this worktree's submodules, nested ones too, hold in HEAD, local refs or the stash that
	the main checkout's submodule lacks. What is on a remote-tracking branch came with a fetch."""
	losses = []
	r = git(path, 'config', '-f', '.gitmodules', '--get-regexp', r'^submodule\..*\.path$',
	        check=False)
	for line in r.stdout.splitlines():
		sub = line.split(' ', 1)[1]
		here, there = path / sub, main_checkout / sub
		if not (here / '.git').exists():
			continue
		refs = git(here, 'for-each-ref', '--format=%(objectname) %(refname)').stdout.splitlines()
		found = {}
		for ref in refs:
			sha, name = ref.split(' ', 1)
			if not name.startswith('refs/remotes/'):
				found.setdefault(sha, name)
		# refs/stash names only the newest entry; the older ones are in its reflog.
		for sha in git(here, 'stash', 'list', '--format=%H').stdout.split():
			found[sha] = 'stash'
		head = git(here, 'rev-parse', 'HEAD', check=False).stdout.strip()
		if head and found.get(head, 'refs/tags/').startswith('refs/tags/'):
			found[head] = 'HEAD'
		in_main = (there / '.git').exists()
		for sha, name in sorted(found.items()):
			if in_main and not git(there, 'cat-file', '-e', sha, check=False).returncode:
				continue
			if name != 'stash':
				r = git(here, 'rev-list', '--max-count=1', sha, '--not', '--remotes', check=False)
				if r.returncode == 0 and not r.stdout.strip():
					continue
			losses.append(f'{prefix}{sub} {sha[:8]} ({name.removeprefix("refs/")})')
		losses += submodule_losses(here, there, f'{prefix}{sub}/')
	return losses


def keep_reasons(wt, repo, main, min_age, now):
	"""Why this worktree must stay; [] if it is stale."""
	path = wt['path']
	if wt['locked']:
		return [f'locked ({wt["locked"]})']
	reasons = []
	if git(repo, 'merge-base', '--is-ancestor', wt['head'], main, check=False).returncode:
		n = git(repo, 'rev-list', '--count', f'{main}..{wt["head"]}').stdout.strip()
		reasons.append(f'{n} commit(s) not on {main}')
	if git(path, 'status', '--porcelain', '--ignore-submodules=none').stdout.strip():
		reasons.append('uncommitted changes')
	losses = submodule_losses(path, repo)
	if losses:
		reasons.append('submodule commits only here: ' + ', '.join(losses))
	pids = users(path)
	if pids:
		more = f' and {len(pids) - 3} more' if len(pids) > 3 else ''
		reasons.append('in use by pid ' + ', '.join(map(str, pids[:3])) + more)
	age = (now - last_used(path)) / 3600
	if min_age > 0 and age < min_age:
		reasons.append(f'used {max(age, 0):.1f} h ago')
	return reasons


def install_hook(repo):
	common = Path(git(repo, 'rev-parse', '--path-format=absolute', '--git-common-dir').stdout.strip())
	hook = common / 'hooks' / 'post-merge'
	script = Path(__file__).resolve()
	if hook.exists() and HOOK_MARK not in hook.read_text():
		sys.exit(f'{hook} exists and is not ours; add this line to it by hand:\n'
		         f'  {script} --remove --delete-branches')
	hook.parent.mkdir(exist_ok=True)
	hook.write_text(f'#!/bin/sh\n{HOOK_MARK}\n'
	                f'nohup python3 "{script}" --repo "{repo}" --remove --delete-branches '
	                f'>>"{common}/worktree-prune.log" 2>&1 </dev/null &\n')
	hook.chmod(0o755)
	print(f'installed {hook}')


def main():
	p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
	p.add_argument('--repo', type=Path, default=Path(__file__).resolve().parents[1],
	               help='the main checkout (default: this script\'s repository)')
	p.add_argument('--main', default='main', help='the branch merged work lands on')
	p.add_argument('--min-age', type=float, default=12, help='hours without git activity')
	p.add_argument('--remove', action='store_true', help='remove the stale worktrees')
	p.add_argument('--delete-branches', action='store_true',
	               help='also `git branch -d` the removed worktrees\' branches')
	p.add_argument('--build-max-age', type=float, default=2,
	               help='days after which an untouched build/<name> folder '
	                    'is stale, in the main tree and every unlocked worktree (0: keep them all)')
	p.add_argument('--run-max-age', type=float, default=1,
	               help='the same for the folders of emulator tests (build/run/<name> and others)')
	p.add_argument('--install-hook', action='store_true')
	args = p.parse_args()
	repo = args.repo.resolve()
	if args.install_hook:
		install_hook(repo)
		return 0
	print(time.strftime('%Y-%m-%d %H:%M:%S'), 'worktree-prune', 'remove' if args.remove else 'dry run')
	now = time.time()
	for wt in worktrees(repo):
		path = wt['path']
		if path.resolve() == repo or wt['prunable'] or not path.exists():
			continue
		name = f'{path} [{wt["branch"] or "detached"}]'
		try:
			reasons = keep_reasons(wt, repo, args.main, args.min_age, now)
		except RuntimeError as e:
			reasons = [f'not checked: {e}']
		if reasons:
			print(f'keep   {name}: {"; ".join(reasons)}')
			continue
		if not args.remove:
			print(f'stale  {name}')
			continue
		r = git(repo, 'worktree', 'remove', '--force', str(path), check=False)
		if r.returncode:
			print(f'FAILED {name}: {r.stderr.strip()}')
			continue
		print(f'remove {name}')
		if args.delete_branches and wt['branch'] and wt['branch'] != args.main:
			r = git(repo, 'branch', '-d', wt['branch'], check=False)
			print(f'  branch {wt["branch"]}: ' + ('deleted' if r.returncode == 0 else r.stderr.strip()))
	git(repo, 'worktree', 'prune')
	if args.build_max_age > 0 or args.run_max_age > 0:
		for wt in worktrees(repo):
			if wt['locked'] or not wt['path'].exists():
				continue
			for folder in stale_builds(wt['path'], args.build_max_age, args.run_max_age, now):
				if args.remove:
					shutil.rmtree(folder, ignore_errors=True)
					print(f'remove build cache {folder}')
				else:
					print(f'stale  build cache {folder}')
	return 0


if __name__ == '__main__':
	sys.exit(main())
