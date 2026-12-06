#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Builds the pinned Teakra tools FW89 uses for its DSP code: teak-assembler, teak-disassembler
# (and pmb887x_dsp_emu, which is only used for reference). Output: build/teakra/bin/.
# Teakra is MIT licensed (THIRD_PARTY.md). It is fetched at build time, not vendored.
#
# Usage: dsp/tools/build-teakra.sh [--offline]
#   TEAKRA_SRC=DIR   use an existing clone instead of fetching (it must have the pinned commit)
set -euo pipefail
cd "$(dirname "$0")/../.."

readonly URL=https://github.com/siemens-mobile-hacks/teakra.git
readonly COMMIT=48b078bfbe6aa283002f63eaa4176448f56c5f7d
readonly OUT=build/teakra

src=${TEAKRA_SRC:-$OUT/src}
if [ ! -d "$src/.git" ]; then
	if [ "${1:-}" = --offline ]; then
		echo "build-teakra: no clone at $src and --offline given" >&2
		exit 1
	fi
	mkdir -p "$OUT"
	git init -q "$src"
	git -C "$src" remote add origin "$URL"
fi
if ! git -C "$src" cat-file -e "$COMMIT^{commit}" 2>/dev/null; then
	git -C "$src" fetch -q --depth 1 origin "$COMMIT"
fi
git -C "$src" -c advice.detachedHead=false checkout -q "$COMMIT"

if [ -x "$OUT/bin/teak-assembler" ] && [ "$(cat "$OUT/bin/COMMIT" 2>/dev/null)" = "$COMMIT" ]; then
	echo "build-teakra: up to date ($COMMIT)"
	exit 0
fi
cmake -S "$src" -B "$OUT/cmake" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$OUT/cmake" --target teak-assembler teak-disassembler pmb887x_dsp_emu >/dev/null
mkdir -p "$OUT/bin"
cp "$OUT/cmake/src/teak_assembler/teak-assembler" "$OUT/cmake/src/teak_disassembler/teak-disassembler" \
	"$OUT/cmake/src/pmb887x_dsp_emu/pmb887x_dsp_emu" "$OUT/bin/"
echo "$COMMIT" >"$OUT/bin/COMMIT"
echo "build-teakra: built $COMMIT into $OUT/bin"
