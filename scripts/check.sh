#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Runs FW89's checks in tiers and prints PASS, FAIL or SKIP for each.
# Usage: scripts/check.sh [lint] [build] [host] [emu]   (no arguments: all tiers)
# Exits non-zero if any tier fails.

# shellcheck disable=SC2329 # the tier_* functions are called as "tier_$tier"
set -u
cd "$(dirname "$0")/.." || exit 1

readonly SKIP=77
readonly ALL_TIERS=(lint build host emu)

declare -A DESCRIPTION=(
	[lint]="layering, SPDX, blob guard"
	[build]="EL71 and S75 images"
	[host]="host tests (ctest)"
	[emu]="emulator tests"
)

tier_lint() {
	if ! command -v python3 >/dev/null; then
		echo "python3 not found; run scripts/setup-toolchain.sh"
		return 1
	fi
	local status=0
	echo "scan:"
	python3 scripts/lint.py || status=1
	echo "self-tests:"
	python3 scripts/lint.py --self-test || status=1
	return "$status"
}

tier_build() {
	echo "skipped (not implemented yet)"
	return "$SKIP"
}

tier_host() {
	if ! .venv/bin/python -c "import numpy, PIL" 2>/dev/null; then
		echo ".venv missing or incomplete; run scripts/setup-toolchain.sh"
		return 1
	fi
	if ! command -v cmake >/dev/null || ! command -v ctest >/dev/null; then
		echo "cmake/ctest not found; run scripts/setup-toolchain.sh"
		return 1
	fi
	if [ ! -d tools/fw89img/node_modules/tsx ] || ! command -v node >/dev/null; then
		echo "node or fw89img's dependencies missing; run scripts/setup-toolchain.sh"
		return 1
	fi
	if ! command -v gcov >/dev/null; then
		echo "gcov not found; run scripts/setup-toolchain.sh"
		return 1
	fi
	cmake -S test/host -B build/host >/dev/null || return 1
	cmake --build build/host --parallel >/dev/null || cmake --build build/host || return 1
	find build/host -name '*.gcda' -delete
	local status=0
	ctest --test-dir build/host --output-on-failure || status=1
	echo "coverage:"
	python3 scripts/coverage.py --build build/host || status=1
	return "$status"
}

tier_emu() {
	echo "skipped (not implemented yet)"
	return "$SKIP"
}

tiers=("$@")
if [ ${#tiers[@]} -eq 0 ]; then
	tiers=("${ALL_TIERS[@]}")
fi
for tier in "${tiers[@]}"; do
	if [ -z "${DESCRIPTION[$tier]+x}" ]; then
		echo "check.sh: unknown tier '$tier' (tiers: ${ALL_TIERS[*]})" >&2
		exit 2
	fi
done

declare -A RESULT
failed=0
for tier in "${tiers[@]}"; do
	echo "== $tier: ${DESCRIPTION[$tier]}"
	"tier_$tier"
	case $? in
		0) RESULT[$tier]=PASS ;;
		"$SKIP") RESULT[$tier]=SKIP ;;
		*) RESULT[$tier]=FAIL; failed=1 ;;
	esac
done

echo "== summary"
for tier in "${tiers[@]}"; do
	printf '%-6s %s\n' "$tier" "${RESULT[$tier]}"
done
exit $failed
