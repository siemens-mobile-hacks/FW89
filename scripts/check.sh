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

# Both boards: the bare-metal image of T1.3 (os/bare/build.sh), NuttX's NSH image for bring-up
# and FW89's image in release and debug (tools/fw89.py build). fw89.py's output goes to
# build/check-build-<board>-<what>.log.
tier_build() {
	if ! command -v arm-none-eabi-gcc >/dev/null; then
		echo "skipped: arm-none-eabi-gcc not found; run scripts/setup-toolchain.sh"
		return "$SKIP"
	fi
	if [ ! -d tools/fw89img/node_modules/tsx ] || ! command -v node >/dev/null; then
		echo "skipped: node or fw89img's dependencies missing; run scripts/setup-toolchain.sh"
		return "$SKIP"
	fi
	mkdir -p build
	local status=0 board what log
	for board in el71 s75; do
		echo "bare image, $board:"
		os/bare/build.sh "$board" || status=1
		for what in nsh release debug; do
			echo "$what image, $board:"
			log=build/check-build-$board-$what.log
			case $what in
				nsh) set -- --config nsh ;;
				release) set -- ;;
				debug) set -- --debug ;;
			esac
			python3 tools/fw89.py build --board "$board" "$@" >"$log" 2>&1 ||
				{ tail -40 "$log"; status=1; }
			grep -E '^fw89: .*(\.img:|error)' "$log"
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

# On each board whose fullflash is named: the bare-metal first light (T1.3), the NuttX NSH boot
# with the uptime check (T2.1), and FW89's image, release and debug, up to fw89_main's banner and
# bus check (T2.2). Instance names start with the tree's directory name, as BRIEF.md asks.
tier_emu() {
	local status=0 ran=0 board var tree debug log
	tree=$(basename "$PWD")
	for board in el71 s75; do
		var=FW89_FULLFLASH_${board^^}
		if [ -z "${!var:-}" ]; then
			echo "$board: skipped ($var not set)"
			continue
		fi
		ran=1
		python3 test/emu/bare_hello.py --board "$board" --heartbeats 10 \
			--name "$tree-bare-hello-$board" || status=1
		log=build/check-emu-$board-nsh.log
		python3 test/emu/nuttx_nsh.py --board "$board" --uptime 30 \
			--name "$tree-nuttx-nsh-$board" >"$log" 2>&1 || status=1
		grep -E '^(uptime|PM_WADOG|FAIL|PASS)' "$log"
		for debug in release debug; do
			log=build/check-emu-$board-fw89-$debug.log
			set --
			if [ "$debug" = debug ]; then set -- --debug; fi
			python3 test/emu/nuttx_nsh.py --board "$board" --config fw89 "$@" \
				--banner-timeout 30 --main-timeout 30 --idle 5 \
				--name "$tree-fw89-$board" >"$log" 2>&1 || status=1
			grep -E '^(PM_WADOG|FAIL|PASS)' "$log"
		done
		# --- T2.3 HAL tests: every suite in test/hal/suites/, built by os/bare/build.sh; on the
		# EL71 also the selftest whose failing assertion must fail the run (doc/development.md).
		python3 tools/emu/haltest.py --board "$board" \
			--name "$tree-haltest-$board" >"build/check-emu-$board-haltest.log" 2>&1 ||
			status=1
		grep -E '^(PM_WADOG|FAIL|PASS)' "build/check-emu-$board-haltest.log"
		if [ "$board" = el71 ]; then
			python3 tools/emu/haltest.py --board el71 --suite fail \
				--expect-fail 'fail: deliberately failing assertion' \
				--name "$tree-haltest-fail-el71" >build/check-emu-el71-haltest-fail.log 2>&1 ||
				status=1
			grep -E '^(FAIL|PASS)' build/check-emu-el71-haltest-fail.log
		fi
		# --- end of T2.3 HAL tests
		# --- T3.3 keypad: every key, a long END and a repeat through `fw89 key-log`, against
		# test/emu/<board>/goldens/key-log.txt, with END held at start (ONLINE).
		python3 test/emu/key_log.py --board "$board" --name "$tree-keylog-$board" \
			>"build/check-emu-$board-keylog.log" 2>&1 || status=1
		grep -E '^(END held|FAIL|PASS)' "build/check-emu-$board-keylog.log"
		# --- end of T3.3 keypad
		# --- T3.2 display: display-test screenshots, update time, backlight trace
		python3 test/emu/display_test.py --board "$board" --name "$tree-display-$board" \
			>"build/check-emu-$board-display.log" 2>&1 || status=1
		grep -E '^(panel|full-screen update|backlight|W2182 step|FAIL|PASS)' \
			"build/check-emu-$board-display.log"
		# --- end of T3.2 display
		# --- T3.1 /data: mklfs pre-load, persistence, FS overhead, RWW proof, power cuts (5 here;
		# the acceptance run is test/emu/nor_data.py --runs 20), fw89img verify
		python3 test/emu/nor_data.py --board "$board" --runs 5 --name "$tree-nor-data-$board" \
			>"build/check-emu-$board-nor-data.log" 2>&1 || status=1
		grep -E '^(preload|persist|overhead|rww|powercut:|verify|FAIL|PASS)' \
			"build/check-emu-$board-nor-data.log"
		# --- end of T3.1 /data
		# --- T3.6 DSP: tone, volume step and headset route (EL71), corrupted stream refused
		python3 test/emu/dsp_test.py --board "$board" --name "$tree-dsp-$board" \
			>"build/check-emu-$board-dsp.log" 2>&1 || status=1
		grep -E '^(dsp: booted|tone tone|volume|speaker|headset|corrupted: dsp|FAIL|PASS)' \
			"build/check-emu-$board-dsp.log"
		# --- end of T3.6 DSP
		# --- T3.5 power: PMIC, battery within 2 %, RTC and CLOCK_REALTIME across a reset, the
		# UI's switch-off on the PMIC trace, the watchdog hang test
		python3 test/emu/power_test.py --board "$board" --name "$tree-power-$board" \
			>"build/check-emu-$board-power.log" 2>&1 || status=1
		grep -E '^(boot|power-info: battery|start|after reset|rtc|poweroff|hang|PM_WADOG|FAIL|PASS)' \
			"build/check-emu-$board-power.log"
		# --- end of T3.5 power
		# --- T4.2 UI and T4.4 SDK: the uidemo and hello walks (test/ui/*.walk) against
		# test/emu/<board>/goldens/{uidemo,hello}-*.png, LVGL heap and list render time from ui-bench
		python3 test/emu/uidemo.py --board "$board" --name "$tree-uidemo-$board" \
			--walk test/ui/uidemo.walk --walk test/ui/hello.walk \
			>"build/check-emu-$board-uidemo.log" 2>&1 || status=1
		grep -E '^(ui-bench|FAIL|PASS)' "build/check-emu-$board-uidemo.log"
		# --- end of T4.2 UI
		# --- T4.4 SVC: NuttX's own SVCs (context switches) work, a foreign "svc #0x8001" panics in
		# arm_syscall.c with its return address (no foreign-SWI hook, D17)
		python3 test/emu/svc_test.py --board "$board" --name "$tree-svc-$board" \
			>"build/check-emu-$board-svc.log" 2>&1 || status=1
		grep -E '^(svc-test|foreign|FAIL|PASS)' "build/check-emu-$board-svc.log"
		# --- end of T4.4 SVC
		# --- T3.4 memory card: no card; a directory card (names, checksums, read throughput, hot
		# plug); an image card (5 MiB write, reboot, read back, fsck.vfat -n); the same with MMC
		# cards in byte and sector mode (T3.4b, QEMU's eMMC model); the mmci HAL suite with an
		# image card (identification, single and multiple block DMA transfers)
		python3 test/emu/card_test.py --board "$board" --name "$tree-card-$board" \
			>"build/check-emu-$board-card.log" 2>&1 || status=1
		grep -E '^(nocard|dir|throughput|hotplug|image|mmc|mmchc|FAIL|PASS)' \
			"build/check-emu-$board-card.log"
		log=build/check-emu-$board-haltest-card.log
		{ python3 test/fixtures/card/gen.py image "build/check-card-$board.img" &&
			python3 tools/emu/haltest.py --board "$board" --suite mmci \
				--sdcard "build/check-card-$board.img" --name "$tree-haltest-card-$board"; } \
			>"$log" 2>&1 || status=1
		grep -E '^(# CMD18|FAIL|PASS)' "$log"
		# --- end of T3.4 memory card
		# --- T5.2 audiod: per-format match with the host pipeline, EQ, seek, pitch, headset hot
		# plug and unplug pause, a 3-minute MP3 under a UI key script (EL71); the WAV match (S75)
		python3 test/emu/audiod_test.py --board "$board" --name "$tree-audiod-$board" \
			>"build/check-emu-$board-audiod.log" 2>&1 || status=1
		grep -E '^(headset|pipeline|info|eq|seek|pitch|unplug|underruns|FAIL|PASS)' \
			"build/check-emu-$board-audiod.log"
		# --- end of T5.2 audiod
		# --- T5.1d DSP FLAC decoder (EL71): every FLAC fixture's PCM hash with flac-dsp and dr_flac
		# against the host, a 44.1 kHz sine without dropouts, tone and volume afterwards, and the
		# ARM decoder alone with audio.dsp_decoders = 0
		if [ "$board" = el71 ]; then
			python3 test/emu/flac_dsp_test.py --name "$tree-flac-dsp-$board" \
				>"build/check-emu-$board-flac-dsp.log" 2>&1 || status=1
			grep -E '^(time|sine|tone|vol|FAIL|PASS)' "build/check-emu-$board-flac-dsp.log"
		fi
		# --- end of T5.1d DSP FLAC decoder
		# --- T5.4 player: every built-in sample from the idle screen against the host render,
		# the Music walk against test/emu/<board>/goldens/player-*.png, a card's track
		python3 test/emu/player_test.py --board "$board" --name "$tree-player-$board" \
			>"build/check-emu-$board-player.log" 2>&1 || status=1
		grep -E '^(play|ui|card|0[1-6]-|FAIL|PASS)' "build/check-emu-$board-player.log"
		# --- end of T5.4 player
		# --- T6.1 idle screen, menu and keypad lock: test/ui/idle.walk and test/emu/idle-apps.walk
		# against test/emu/<board>/goldens/idle-*.png (every app from the menu and back), the lock's
		# event log, the idle widget's play/pause on the WAV capture, the user wallpaper
		python3 test/emu/idle_test.py --board "$board" --name "$tree-idle-$board" \
			>"build/check-emu-$board-idle.log" 2>&1 || status=1
		grep -E '^(lock|widget|wallpaper|FAIL|PASS)' "build/check-emu-$board-idle.log"
		# --- end of T6.1 idle
		# --- T6.2 files: test/emu/files.walk against test/emu/<board>/goldens/files-*.png (copy,
		# move, delete, rename, new folder, Unicode names, the card pulled mid-copy), /data checked
		# with "fw89 card tree", the card image on the host and with fsck.vfat -n
		python3 test/emu/files_test.py --board "$board" --name "$tree-files-$board" \
			>"build/check-emu-$board-files.log" 2>&1 || status=1
		grep -E '^(files_test|FAIL|PASS)' "build/check-emu-$board-files.log"
		# --- end of T6.2 files
		# --- T7.5 RAM boot: the bare and fw89 payloads through the bsp's boot.sh in serial-boot
		# mode; display, keys, power-info, a quiet tone, a read-only card, stock PMIC writes only,
		# and the flash byte-identical afterwards
		python3 test/emu/ramboot_test.py --board "$board" --name "$tree-ramboot-$board" \
			>"build/check-emu-$board-ramboot.log" 2>&1 || status=1
		grep -E '^(==|pmic|tone|card|player|flash|FAIL|PASS)' "build/check-emu-$board-ramboot.log"
		# T3.4b: the RAM-boot payload with an MMC card (the owner's S75 RS-MMC step), read-only
		python3 test/emu/ramboot_test.py --board "$board" --payload fw89 --card mmc --no-build \
			--name "$tree-ramboot-mmc-$board" >"build/check-emu-$board-ramboot-mmc.log" 2>&1 ||
			status=1
		grep -E '^(==|pmic|card|flash|FAIL|PASS)' "build/check-emu-$board-ramboot-mmc.log"
		# --- end of T7.5 RAM boot
		# --- T4.3 powerd: the gauge for the emulated voltage, backlight timeout and keypad lock on
		# the PMIC trace, settings kept, faked charger, low and empty battery to the switch-off,
		# charge-only mode and switching on with END (screenshots in tmp/powerd-shots)
		python3 test/emu/powerd_test.py --board "$board" --name "$tree-powerd-$board" \
			>"build/check-emu-$board-powerd.log" 2>&1 || status=1
		grep -E '^(start|gauge|status|sleep|after reset|low|empty|charge|FAIL|PASS)' \
			"build/check-emu-$board-powerd.log"
		# --- end of T4.3 powerd
		# --- T6.3 Settings and About: test/ui/settings.walk against the settings-* goldens, every
		# setting changed by keys and kept over a restart (fw89 sys), brightness on the PMIC trace,
		# volume in the WAV, language in a screenshot, fw89 sys reset
		python3 test/emu/settings_test.py --board "$board" --name "$tree-settings-$board" \
			>"build/check-emu-$board-settings.log" 2>&1 || status=1
		grep -E '^(defaults|changed|after restart|brightness|reset|volume|default volume|FAIL|PASS)' \
			"build/check-emu-$board-settings.log"
		# --- end of T6.3 Settings
		# --- S8.2 GSM sync: power scan, FCCH and SCH of the emulator's cell (BSIC, frame number)
		python3 test/emu/gsm-sync/run.py --board "$board" --name "$tree-gsm-sync" \
			>"build/check-emu-$board-gsm-sync.log" 2>&1 || status=1
		grep -E '^(PASS|FAIL|[a-z0-9]+: BSIC)' "build/check-emu-$board-gsm-sync.log"
		# --- end of S8.2 GSM sync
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
