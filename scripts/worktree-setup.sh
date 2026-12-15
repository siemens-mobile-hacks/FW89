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
	# Local unpublished sibling repositories. Trust an explicit absolute path from
	# this checkout's config only, never a file URL supplied by .gitmodules.
	git_flags=()
	case "$path" in
		third_party/sieffs|third_party/siegsm|third_party/siesexit)
			local_url=$(git config --local --get "submodule.$path.url" || true)
			if [[ "$local_url" == /* ]] && [ -d "$local_url" ]; then
				git_flags=(-c protocol.file.allow=always)
			fi
			;;
	esac
	reference=""
	if [ -n "$main" ] && [ "$main" != "$here" ] \
		&& [ "$(git -C "$main/$path" rev-parse --show-toplevel 2>/dev/null)" = "$main/$path" ]; then
		reference=$(git -C "$main/$path" rev-parse --absolute-git-dir)
	fi
	if [ -n "$reference" ]; then
		log "$path: borrowing objects from $main/$path"
		git "${git_flags[@]}" submodule update --init --reference "$reference" -- "$path"
	elif [ "$main" = "$here" ]; then
		log "$path: main tree"
		git "${git_flags[@]}" submodule update --init -- "$path"
	else
		log "$path: no checkout in the main tree to borrow from, fetching"
		git "${git_flags[@]}" submodule update --init -- "$path"
	fi
done

mkdir -p tmp
log "done"
