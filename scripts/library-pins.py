#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks that FW89's own libraries (the submodules with a ../ URL) are pinned to commits on their
published main branch, so that a fresh clone can check them out.

A submodule's origin is often another local repository (worktree-setup.sh, the sibling checkouts in
/workspace), so its origin/main says nothing about GitHub. The check follows local origins to the
repository whose origin is on the network and reads the main branch last fetched there. It never
uses the network itself: `git fetch` in the repository it names brings the answer up to date.

Pins that are not published are warnings, as local work needs them. --strict makes them errors: run
it before a release or before pushing FW89.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def git(cwd, *args):
	"""The command's output, or None if it failed."""
	r = subprocess.run(['git', '-C', str(cwd), *args], capture_output=True, text=True)
	return r.stdout.strip() if r.returncode == 0 else None


def libraries(root):
	"""(path, pinned commit) of each submodule whose URL is relative; the pin is the index's."""
	out = git(root, 'config', '-f', '.gitmodules', '--get-regexp', r'^submodule\..*\.url$') or ''
	for line in out.splitlines():
		key, url = line.split(' ', 1)
		if not url.startswith('../'):
			continue
		path = git(root, 'config', '-f', '.gitmodules', key.removesuffix('.url') + '.path')
		yield path, git(root, 'ls-files', '-s', '--', path).split()[1]


def published(repo):
	"""The repository, repo or a local one its origin leads to, whose origin is on the network;
	None if there is none."""
	seen = set()
	while repo not in seen:
		seen.add(repo)
		url = git(repo, 'remote', 'get-url', 'origin')
		if not url:
			return None
		url = url.removeprefix('file://')
		if re.match(r'[^/]+:', url):
			return repo
		repo = (repo / url).resolve()
	return None


def problem(root, path, pin):
	"""Why the pin can't be taken for published; None if it is on the published main."""
	if not (root / path / '.git').exists():
		return 'not checked out, so not checked'
	repo = published(root / path)
	if repo is None:
		return 'no origin on the network, so not checked'
	for branch in ('main', 'master'):
		ref = f'refs/remotes/origin/{branch}'
		if git(repo, 'rev-parse', '--verify', '-q', ref):
			break
	else:
		return f'no origin/main fetched in {repo}'
	if git(repo, 'merge-base', '--is-ancestor', pin, ref) is None:
		return f'not on origin/{branch} as last fetched in {repo}'
	return None


def main():
	p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
	p.add_argument('--root', type=Path, default=ROOT, help='the FW89 checkout')
	p.add_argument('--strict', action='store_true', help='fail for a pin that is not published')
	args = p.parse_args()
	root = args.root.resolve()
	bad = 0
	for path, pin in libraries(root):
		why = problem(root, path, pin)
		if why:
			bad += 1
			print(f'{"error" if args.strict else "warning"}: {path} {pin[:12]}: {why}')
		else:
			print(f'ok: {path} {pin[:12]}')
	if bad and not args.strict:
		print('push these libraries before FW89 (scripts/library-pins.py --strict)')
	return 1 if bad and args.strict else 0


if __name__ == '__main__':
	sys.exit(main())
