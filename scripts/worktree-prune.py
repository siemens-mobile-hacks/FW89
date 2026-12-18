#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Lists, and with --remove deletes, stale worktrees of this repository.

A worktree is stale when nothing in it would be lost and nobody is using it:
  - it is not locked (`git worktree lock --reason "..." <path>` keeps one for good);
  - its HEAD is on main (an ancestor of --main);
  - `git status` shows nothing, untracked files included (ignored build output doesn't count);
  - every branch and HEAD of its submodules also exists in the main checkout's submodule
    (worktree-setup.sh borrows objects from there, so a commit made in a worktree's submodule
    lives only in that worktree);
  - no process has its current directory inside it;
  - git has not touched it (HEAD, index, reflog) for --min-age hours, so a fresh worktree whose
    branch has no commits yet isn't taken from the agent that just made it.
--delete-branches then deletes the removed worktrees' branches with `git branch -d`, which
refuses any branch not merged.

--install-hook writes a post-merge hook that runs `--remove --delete-branches` in the background
after every merge in any worktree, logging to <git common dir>/worktree-prune.log.
"""
import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

HOOK_MARK = '# worktree-prune.py hook'


def git(cwd, *args, check=True):
	r = subprocess.run(['git', '-C', str(cwd), *args], capture_output=True, text=True)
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


def submodule_losses(path, main_checkout):
	"""Submodule commits (HEAD and local branches) of this worktree that the main checkout's
	submodule lacks."""
	losses = []
	r = git(path, 'config', '-f', '.gitmodules', '--get-regexp', r'^submodule\..*\.path$',
	        check=False)
	for line in r.stdout.splitlines():
		sub = line.split(' ', 1)[1]
		here = path / sub
		if not (here / '.git').exists():
			continue
		shas = set(git(here, 'for-each-ref', '--format=%(objectname)', 'refs/heads').stdout.split())
		head = git(here, 'rev-parse', 'HEAD', check=False).stdout.strip()
		if head:
			shas.add(head)
		for sha in sorted(shas):
			if git(main_checkout / sub, 'cat-file', '-e', f'{sha}^{{commit}}', check=False).returncode:
				losses.append(f'{sub} {sha[:8]}')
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
	return 0


if __name__ == '__main__':
	sys.exit(main())
