#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Run inside a new FW89 worktree (git worktree add ...). Checks out the submodules, borrowing
# objects from the main tree's submodule checkouts (git --reference) so nothing is downloaded
# twice, and creates tmp/. In the main tree itself it simply initialises the submodules.
# Safe to rerun.

set -euo pipefail
cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"

log() { echo "worktree-setup: $*"; }

here=$(pwd -P)
common_dir=$(git rev-parse --path-format=absolute --git-common-dir)
main=""
if [ "$(basename "$common_dir")" = .git ]; then
	main=$(cd "$(dirname "$common_dir")" && pwd -P)
fi

git config -f .gitmodules --get-regexp '^submodule\..*\.path$' | while read -r _ path; do
	reference=""
	if [ -n "$main" ] && [ "$main" != "$here" ] \
		&& [ "$(git -C "$main/$path" rev-parse --show-toplevel 2>/dev/null)" = "$main/$path" ]; then
		reference=$(git -C "$main/$path" rev-parse --absolute-git-dir)
	fi
	if [ -n "$reference" ]; then
		log "$path: borrowing objects from $main/$path"
		git submodule update --init --reference "$reference" -- "$path"
	elif [ "$main" = "$here" ]; then
		log "$path: main tree"
		git submodule update --init -- "$path"
	else
		log "$path: no checkout in the main tree to borrow from, fetching"
		git submodule update --init -- "$path"
	fi
done

mkdir -p tmp
log "done"
