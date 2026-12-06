#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Builds a NuttX image of FW89's chip and board (task T2.1) until T2.2's tools/fw89.py replaces
# it. NuttX's Make build writes into its own tree, the apps tree and the board's src/, so it runs
# in a build tree (doc/spikes/S0.1-nuttx.md, section 2); third_party/ is never written.
#
# Usage: os/nuttx/build.sh [--again] el71|s75 nsh|fw89
#   --again  reuse the configured build tree: refresh FW89's sources in it and run make
#
# Build tree build/<board>/nuttx-<config>/:
#   nuttx/  apps/   git archive of third_party/nuttx and third_party/nuttx-apps
#   fw89/           hal/, os/nuttx/, boardgen's gen/ and the bsp's lib/gen headers
# Output: build/<board>/nuttx-<config>.elf and .img (header filled in by fw89img mkimage).
set -euo pipefail
cd "$(dirname "$0")/../.."
root=$PWD

again=0
if [ "${1:-}" = --again ]; then
	again=1
	shift
fi
if [ $# -ne 2 ] || [ ! -f "os/nuttx/boards/pmb887x/configs/$2/defconfig" ]; then
	echo "usage: $0 [--again] el71|s75 nsh|fw89" >&2
	exit 2
fi
board=$1
config=$2
out=$root/build/$board/nuttx-$config

python3 tools/boardgen/boardgen.py --board "$board" --out "build/$board/gen" >/dev/null

if [ "$again" -eq 0 ] || [ ! -f "$out/nuttx/.config" ]; then
	again=0
	rm -rf "$out"
	mkdir -p "$out/nuttx" "$out/apps"
	git -C third_party/nuttx archive --format=tar HEAD | tar -x -C "$out/nuttx"
	git -C third_party/nuttx-apps archive --format=tar HEAD | tar -x -C "$out/apps"
	# NuttX's version.sh reads "git describe"; the archive has no .git.
	version=$(git -C third_party/nuttx describe --tags --match 'nuttx-*' | sed 's/^nuttx-//')
	IFS=. read -r major minor patch <<<"$version"
	printf '#!/bin/bash\n\nCONFIG_VERSION_STRING="%s"\nCONFIG_VERSION_MAJOR=%s\nCONFIG_VERSION_MINOR=%s\nCONFIG_VERSION_PATCH=%s\nCONFIG_VERSION_BUILD="%s"\n' \
		"$version" "$major" "$minor" "$patch" "$(git -C third_party/nuttx rev-parse HEAD)" \
		>"$out/nuttx/.version"
fi

# cp -a keeps modification times, so make rebuilds only what changed.
mkdir -p "$out/fw89/os" "$out/fw89/bsp/lib"
cp -a hal "$out/fw89/"
cp -a os/nuttx "$out/fw89/os/"
cp -a "build/$board/gen" "$out/fw89/"
cp -a third_party/bsp/lib/gen "$out/fw89/bsp/lib/"
cp -p "build/$board/gen/defconfig.fragment" \
	"$out/fw89/os/nuttx/boards/pmb887x/configs/common/boardgen.defconfig"

export PATH="$root/.venv/bin:$PATH"
cd "$out/nuttx"
if [ "$again" -eq 0 ]; then
	./tools/configure.sh -l -a ../apps "../fw89/os/nuttx/boards/pmb887x/configs/$config"
fi
make -j"$(nproc)"

cd "$root"
cp "$out/nuttx/nuttx" "build/$board/nuttx-$config.elf"
tools/fw89img/fw89img mkimage --flashmap "build/$board/gen/flashmap.json" \
	--elf "build/$board/nuttx-$config.elf" --out "build/$board/nuttx-$config.img"
