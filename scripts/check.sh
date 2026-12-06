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

# Until T2.2: the bare-metal image of T1.3 (os/bare/build.sh) and the NuttX images of T2.1
# (os/nuttx/build.sh, logs in build/nuttx-<board>-<config>.log) for each board.
tier_build() {
	if ! command -v arm-none-eabi-gcc >/dev/null; then
		echo "skipped: arm-none-eabi-gcc not found; run scripts/setup-toolchain.sh"
		return "$SKIP"
	fi
	if [ ! -d tools/fw89img/node_modules/tsx ] || ! command -v node >/dev/null; then
		echo "skipped: node or fw89img's dependencies missing; run scripts/setup-toolchain.sh"
		return "$SKIP"
	fi
	local status=0 board config
	for board in el71 s75; do
		echo "bare image, $board:"
		os/bare/build.sh "$board" || status=1
		for config in nsh fw89; do
			echo "NuttX $config image, $board:"
			mkdir -p build
			os/nuttx/build.sh --again "$board" "$config" >"build/nuttx-$board-$config.log" 2>&1 ||
				{ tail -40 "build/nuttx-$board-$config.log"; status=1; }
			tail -1 "build/nuttx-$board-$config.log"
		done
	done
	return "$status"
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

# The bare-metal first light (T1.3) and the NuttX nsh and fw89 boots (T2.1) on each board whose
# fullflash is named. Instance names start with the tree's directory name, as BRIEF.md asks.
tier_emu() {
	local status=0 ran=0 board var
	for board in el71 s75; do
		var=FW89_FULLFLASH_${board^^}
		if [ -z "${!var:-}" ]; then
			echo "$board: skipped ($var not set)"
			continue
		fi
		ran=1
		python3 test/emu/bare_hello.py --board "$board" --heartbeats 10 \
			--name "$(basename "$PWD")-bare-hello-$board" || status=1
		python3 test/emu/nuttx_nsh.py --board "$board" --uptime 30 \
			--name "$(basename "$PWD")-nuttx-nsh-$board" >"build/nuttx-nsh-$board.emu.log" 2>&1 ||
			status=1
		grep -E '^(uptime|PM_WADOG|FAIL|PASS)' "build/nuttx-nsh-$board.emu.log"
		python3 test/emu/nuttx_nsh.py --board "$board" --config fw89 --idle 5 \
			--name "$(basename "$PWD")-nuttx-fw89-$board" >"build/nuttx-fw89-$board.emu.log" 2>&1 ||
			status=1
		grep -E '^(PM_WADOG|FAIL|PASS)' "build/nuttx-fw89-$board.emu.log"
		# --- T2.3 HAL tests: every suite in test/hal/suites/, built by os/bare/build.sh; on the
		# EL71 also the selftest whose failing assertion must fail the run (doc/development.md).
		python3 tools/emu/haltest.py --board "$board" \
			--name "$(basename "$PWD")-haltest-$board" >"build/haltest-$board.emu.log" 2>&1 ||
			status=1
		grep -E '^(PM_WADOG|FAIL|PASS)' "build/haltest-$board.emu.log"
		if [ "$board" = el71 ]; then
			python3 tools/emu/haltest.py --board el71 --suite fail \
				--expect-fail 'fail: deliberately failing assertion' \
				--name "$(basename "$PWD")-haltest-fail-el71" >build/haltest-fail-el71.emu.log 2>&1 ||
				status=1
			grep -E '^(FAIL|PASS)' build/haltest-fail-el71.emu.log
		fi
		# --- end of T2.3 HAL tests
	done
	[ "$ran" -eq 1 ] || return "$SKIP"
	return "$status"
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
