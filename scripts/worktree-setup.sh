#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Run inside a new FW89 worktree (git worktree add ...). Checks out the submodules, borrowing
# objects from the main tree's submodule checkouts (git --reference) so nothing is downloaded
# twice, links the main tree's shared tools and source caches (the Python venv, the node_modules
# of tools/, build/osmocom-src, build/nuttx-archives, build/agave-source) and creates tmp/. In the
# main tree itself it simply initialises the submodules. Safe to rerun.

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
	local_url=$(git config --local --get "submodule.$path.url" || true)
	if [[ "$local_url" == /* ]] && [ -d "$local_url" ]; then
		git_flags=(-c protocol.file.allow=always)
	fi
	reference=""
	if [ -n "$main" ] && [ "$main" != "$here" ] \
		&& [ "$(git -C "$main/$path" rev-parse --show-toplevel 2>/dev/null)" = "$main/$path" ]; then
		reference=$(git -C "$main/$path" rev-parse --absolute-git-dir)
		# A shallow repository can't lend its objects (git refuses it as a reference).
		if [ "$(git -C "$main/$path" rev-parse --is-shallow-repository)" = true ]; then
			log "$path: the main tree's copy is shallow, fetching instead"
			reference=""
		fi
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

if [ -n "$main" ] && [ "$main" != "$here" ]; then
	mkdir -p build
	for shared in .venv tools/fw89img/node_modules tools/fonts/node_modules \
		build/osmocom-src build/nuttx-archives build/agave-source; do
		if [ -e "$main/$shared" ] && [ ! -e "$shared" ] && [ ! -L "$shared" ]; then
			ln -s "$main/$shared" "$shared"
			log "$shared: linked to the main tree's"
		fi
	done
fi

mkdir -p tmp
log "done"
