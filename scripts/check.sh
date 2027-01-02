#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Runs FW89's checks in tiers and prints PASS, FAIL or SKIP for each.
# Usage: scripts/check.sh [lint] [build] [host] [emu]   (no arguments: all tiers)
# CHECK_JOBS=N: how many builds, host tests and emulator tests run at once (default: half the
# cores; 1 runs them one after another, in table order).
# CHECK_EMU_JOBS=N: how many emulator tests run at once (default: CHECK_JOBS if set, else three
# quarters of the cores: an emulator test keeps about half a core busy on average).
# CHECK_ALONE_JOBS=N: how many --alone tests run at once, and how few jobs must still run before
# they start (default: an eighth of the cores; 1 runs them one at a time after every other test).
# With the short jobs niced (CHECK_EMU_NICE) they start once every other job has started and
# fewer than half the cores' worth of jobs run at normal priority.
# CHECK_EMU_NICE=N: the niceness of the emulator jobs off the critical path, so that a loaded
# host slows them and not the long ones (default 10; 0 keeps every job at normal priority). The
# tests' limits are in the phone's time (tools/emu/emu.py PhoneDeadline), so a slower phone
# doesn't fail them (doc/development.md, Priority).
# The emulator tier has three levels:
#   default: one start of every phone (phone-smoke: board, screen, every key, light, battery, sound,
#     an app, the switch-off). The phones: el71 e71 s75 s68 c81 and those of the SGOLD image.
#   CHECK_FULL=1: every test on the five main phones, el71 e71 s75 s68 c81 (the full check before a release).
#   CHECK_FULL=all: that and the SGOLD tests, on every phone.
# A phone whose FW89_FULLFLASH_<PHONE> (doc/testing.md) isn't set is a visible SKIP.
# CHECK_BOARDS="el71 c65 ...": only these phones in the build and emulator tiers. With CHECK_TESTS the
# default is the five main phones.
# CHECK_TESTS="NAME ...": only these emulator tests, whatever the level (the names of emu_tests below, for example
# CHECK_TESTS="settings idle" scripts/check.sh build emu); the build tier and emu_prepare then
# make only what those tests need (NEEDED_BY). The quick loop while working (AGENTS.md).
# CHECK_GSMNET=1: run the Osmocom network tests even where gsmnet_missing finds that they can't
# work; without it they are skipped there.
# Exits non-zero if any tier fails.

# shellcheck disable=SC2329 # the tier_* functions are called as "tier_$tier"
set -u
cd "$(dirname "$0")/.." || exit 1
# Python test drivers and their subprocesses need the project dependencies.
export PATH="$PWD/.venv/bin:$PATH"

readonly SKIP=77
readonly ALL_TIERS=(lint build host emu)
readonly JOBS=${CHECK_JOBS:-$(( $(nproc) / 2 > 0 ? $(nproc) / 2 : 1 ))}
if ! [[ $JOBS =~ ^[1-9][0-9]*$ ]]; then
	echo "check.sh: CHECK_JOBS must be a positive number, not '$JOBS'" >&2
	exit 2
fi
EMU_JOBS=${CHECK_EMU_JOBS:-${CHECK_JOBS:-$(( $(nproc) * 3 / 4 > 0 ? $(nproc) * 3 / 4 : 1 ))}}
if ! [[ $EMU_JOBS =~ ^[1-9][0-9]*$ ]]; then
	echo "check.sh: CHECK_EMU_JOBS must be a positive number, not '$EMU_JOBS'" >&2
	exit 2
fi
readonly EMU_JOBS
if ((EMU_JOBS == 1)); then
	ALONE_JOBS=1
else
	ALONE_JOBS=${CHECK_ALONE_JOBS:-$(( $(nproc) / 8 > 0 ? $(nproc) / 8 : 1 ))}
fi
readonly ALONE_JOBS
# With the short emulator jobs niced (nice_short_jobs), the jobs at normal priority that may run
# while an --alone job starts: half the cores, so each still has a core of its own.
readonly QUIET_JOBS=$(( $(nproc) / 2 > 0 ? $(nproc) / 2 : 1 ))
if ! [[ $ALONE_JOBS =~ ^[1-9][0-9]*$ ]]; then
	echo "check.sh: CHECK_ALONE_JOBS must be a positive number, not '$ALONE_JOBS'" >&2
	exit 2
fi
TESTS=${CHECK_TESTS:-}
readonly TESTS=${TESTS//,/ }
readonly MAIN_BOARDS="el71 e71 s75 s68 c81"
# The phones of the image sgold (tools/boardgen R65), which finds out at start which it is on.
readonly SGOLD_BOARDS="s66 s65 sp65 cx65 cx70 m65 c65 c6v c72 sl65 c75 me75 cf75 cx75 m75 sk65"
readonly SGOLD_FRAME_TESTS="sgold-frames-s66 sgold-frames-c65 sgold-frames-sl65 sgold-frames-c75 sgold-frames-cx75"
# LEVEL: smoke, main (CHECK_FULL=1) or all.
case ${CHECK_FULL:-0} in
	0) LEVEL=smoke ;;
	1) LEVEL=main ;;
	all) LEVEL=all ;;
	*) echo "check.sh: CHECK_FULL must be 1 or all, not '$CHECK_FULL'" >&2; exit 2 ;;
esac
readonly LEVEL
if [ "$LEVEL" = main ] || { [ -n "$TESTS" ] && [ "$LEVEL" != all ]; }; then
	readonly BOARDS=${CHECK_BOARDS:-$MAIN_BOARDS}
else
	readonly BOARDS=${CHECK_BOARDS:-$MAIN_BOARDS $SGOLD_BOARDS}
fi
for b in $BOARDS; do
	if [[ " $MAIN_BOARDS $SGOLD_BOARDS " != *" $b "* ]]; then
		echo "check.sh: CHECK_BOARDS takes $MAIN_BOARDS $SGOLD_BOARDS, not '$b'" >&2
		exit 2
	fi
done

sgold_board() {
	[[ " $SGOLD_BOARDS " == *" $1 "* ]]
}

# opted NAME...: whether one of the tests outside the main phones' suite runs: named in CHECK_TESTS
# (NAME may be a pattern), or every test of every phone.
opted() {
	local name
	[ "$LEVEL" != all ] || [ -n "$TESTS" ] || return 0
	for name in "$@"; do
		# shellcheck disable=SC2027,SC2053 # a pattern
		[[ " $TESTS " == *" "$name" "* ]] && return 0
	done
	return 1
}

# bt_opted NAME...: whether these tests of the virtual radio run: named, or in a full level with a
# btvirt (tools/emu/btvirt.sh). Without one they are listed as skipped (BT_SKIPPED).
bt_opted() {
	local name
	for name in "$@"; do
		[[ " $TESTS " != *" $name "* ]] || return 0
	done
	[ -z "$TESTS" ] && [ "$LEVEL" != smoke ] || return 1
	[ -z "${BTVIRT:-}" ] || return 0
	BT_SKIPPED+=("$@")
	return 1
}
TREE=$(basename "$PWD")
EMU_RUN_DIR="$(pwd -P)/build/run"
# The relay between the Osmocom cells and the phones speaks one version of the emulator's radio
# protocol: the one next to the emulator the tests run (tools/emu/emu.py). With another the phones
# hear no cell.
export PMB887X_BTS=${PMB887X_BTS:-/workspace/pmb887x-emu-latest/bts}
# make -j for each build: twice the cores' share of $JOBS builds at once, since the builds that
# wait for a shared image's lock or run serial steps (phoneME, the link) leave cores free.
BUILD_J=$(( (2 * $(nproc) + JOBS - 1) / JOBS ))
TIMES=build/check-times.txt

declare -A DESCRIPTION=(
	[lint]="layering, SPDX, blob guard"
	[build]="images of the selected boards"
	[host]="host tests (ctest)"
	[emu]="emulator tests"
)

# --- Emulator tests ------------------------------------------------------------------------------
# One line each:  emu_test NAME BOARDS PATTERN SCRIPT [ARGS...]
# On each board of BOARDS ('el71 s75 s68' or some) whose fullflash is set, the tier runs
#   python3 SCRIPT ARGS... --board BOARD --name <tree>-NAME-BOARD
# with long instance names shortened to fit the socket path. Its output goes in
# build/check-emu-BOARD-NAME.log, and once every test has run it prints the
# lines of each log that match PATTERN (grep -E), in this table's order. The tests run in
# parallel after emu_prepare (below) has built what they share, so a test
#   - builds nothing shared: it takes --no-build (while the tests run, FW89_CHECK_PARALLEL is set
#     and tools/fw89.py and os/bare/build.sh refuse to build shared outputs);
#   - writes only files of its own: under build/run/<its --name>*, or named after its test;
#   - judges time by the phone's clock or output, never by the host's: other jobs load the host.
# Anything new a test needs built goes into emu_prepare. A test that must compare the phone with
# the host's clock is marked "emu_test --alone ...": it runs at normal priority while the short
# jobs are niced and fewer than $QUIET_JOBS jobs run at it, so it has a core of its own (without
# niceness: once every other test has started and fewer than $ALONE_JOBS jobs run; with
# CHECK_ALONE_JOBS=1 one at a time after every other test). "--lock L" runs the tests of lock L one at a time (a fixed host port).
# "--parts 'P1 P2 ...'": a test whose independent parts each start their own phone runs them as
# separate jobs, SCRIPT ARGS... --part P --name <tree>-NAME-P-BOARD, logs
# build/check-emu-BOARD-NAME-P.log; CHECK_TESTS=NAME selects them all.
emu_tests() {
	emu_test --alone adb "el71 s75 s66" '^(adb:|FAIL|PASS)' test/emu/adb_test.py --no-build
	emu_test --alone adb-update "s75 s66" '^(adb:|FAIL|PASS)' test/emu/adb_update.py --no-build
	emu_test --alone adb-update-stdin "s75 s66 el71" '^(adb:|FAIL|PASS)' test/emu/adb_update.py --no-build --stdin
	emu_test usb "el71 e71 s75 s68 c81 s66 s65" '^(usb:|FAIL|PASS)' test/emu/usb_test.py --no-build
	emu_test usb-serial "s75 s66" '^(usb:|FAIL|PASS)' test/emu/usb_test.py --no-build --serial-usb
	emu_test usb-idle "el71 s75 s66" '^(usb:|FAIL|PASS)' test/emu/usb_test.py --no-build --no-host
	emu_test --alone usb-loopback e71 '^(usb:|FAIL|PASS)' test/emu/usb_test.py --no-build --uart-loopback
	emu_test --alone usb-uart "el71 e71 s75" '^(usb:|FAIL|PASS)' test/emu/usb_test.py --no-build --uart-swap
	emu_test e71 e71 '^(e71:|FAIL|PASS)' test/emu/e71_test.py --no-build
	# E71 saves the sub-range move in EEFULL 5436 for the next start (D130).
	# S75, EL71 and C81 save a learning sample in EEFULL 5439 (D132, D137).
	emu_test eefull "e71 s75 el71 c81" '^(e71:|s75:|el71:|c81:|FAIL|PASS)' test/emu/eefull_test.py --no-build
	# One start of each phone, its main functions checked; the default level is this test alone.
	emu_test phone-smoke "$MAIN_BOARDS $SGOLD_BOARDS" '^(smoke|skipped|PASS|FAIL)' \
		test/emu/phone_smoke.py --no-build
	emu_test nor-program "$MAIN_BOARDS $SGOLD_BOARDS" '^(rww|cpu-info: flash|flash-refuse: OK|skipped|PASS|FAIL)' \
		test/emu/nor_program.py --no-build
	emu_test nor-program-spansion "$MAIN_BOARDS s66 sl65 sk65" '^(rww|cpu-info: flash|flash-refuse: OK|skipped|PASS|FAIL)' \
		test/emu/nor_program.py --no-build --spansion
	emu_test nor-program-intel-pair s68 '^(rww|cpu-info: flash|flash-refuse: OK|skipped|PASS|FAIL)' \
		test/emu/nor_program.py --no-build --intel-pair
	if opted nor-program-call; then
		gsmnet_test nor-program-call 'el71 s75 s66 cf75 sk65' '^(rww|.*speech frames|skipped|PASS|FAIL)' \
			test/emu/nor_program.py --no-build --call
	fi
	# The same with FW89's own disk, one phone of each flash layout and part.
	if opted sgold-disk; then
		emu_test sgold-disk 's66 c75 cx75 cf75 sk65' '^(smoke|skipped|PASS|FAIL)' \
			test/emu/phone_smoke.py --no-build --own-disk
	fi
	# The NOR driver's own checks, on an Intel die, a Spansion one and two dies.
	if opted sgold-flash; then
		emu_test sgold-flash 's66 cf75 sk65' '^(rww|flash-refuse|skipped|PASS|FAIL)' \
			test/emu/sgold_flash.py --no-build
	fi
	# The three stock volumes, on each layout with the installed image and by cable.
	if opted sgold-storage; then
		emu_test --alone sgold-storage 's66 c75 cx75 cf75 sk65' '^(skipped|PASS|FAIL)' \
			test/emu/sgold_storage.py --no-build
	fi
	if opted sgold-storage-ram; then
		emu_test --alone sgold-storage-ram 's66 s65 c75 cx75 cf75 sk65' '^(skipped|PASS|FAIL)' \
			test/emu/sgold_storage.py --no-build --ram
	fi
	# A fresh boot per format. Play from /Data while a competing read suspends NOR programming.
	if opted sgold-playback-nor; then
		emu_test --parts 'mp3-128 wav' sgold-playback-nor "$SGOLD_BOARDS" '^(mp3|wav|  NOR:|skipped|FAIL|playback)' \
			test/emu/playback_test.py --no-build --source data --loads program --gsm on --seconds 25
	fi
	# Stock drives on the S66 and views, marking and panel changes on the square SL65.
	if opted sgold-files; then
		emu_test sgold-files 's66 sl65' '^(PASS|FAIL)' test/emu/sgold_files.py --no-build
	fi
	# The Start piece over good, foreign, erased and cut firmwares (doc/sgold-start.md).
	if opted sgold-start; then
		emu_test sgold-start 's66 sl65 c75 sk65' '^(skipped|PASS|FAIL)' test/emu/sgold_start_test.py --no-build
	fi
	# Every panel the stocks find by their straps gets the words its stock sends it.
	if opted sgold-panels && [[ " $BOARDS " == *" s66 "* ]]; then
		emu_test sgold-panels s66 '^(panel|skipped|PASS|FAIL)' test/emu/sgold_panels.py --no-build
	fi
	# The panel's reduced mode in the dark: the stock's words after its wait, on the idle screen only.
	if opted sgold-panel-rest && [[ " $BOARDS " == *" s66 "* ]]; then
		emu_test sgold-panel-rest s66 '^(panel|skipped|PASS|FAIL)' test/emu/sgold_panel_rest.py --no-build
	fi
	# The deep sleep without a network, one phone of each order and the SK65, what keeps the phone awake,
	# and the S66 and CX75 with Bluetooth on.
	if opted sgold-sleep && [[ " $BOARDS " == *" s66 "* ]]; then
		emu_test sgold-sleep s66 '^(sleep|skipped|PASS|FAIL)' test/emu/sgold_sleep_test.py --no-build
	fi
	# DMA frames by panel path. Retain the S66 selection for callers that use it for the
	# whole family, but prefer the phone under test so it needs only its own dump.
	local frame_test frame_phone frame_board
	for frame_test in $SGOLD_FRAME_TESTS; do
		if opted "$frame_test"; then
			frame_phone=${frame_test#sgold-frames-}
			frame_board=$frame_phone
			if [[ " $BOARDS " != *" $frame_phone "* ]]; then
				frame_board=s66
			fi
			emu_test "$frame_test" "$frame_board" '^(skipped|frames|PASS|FAIL)' \
				test/emu/sgold_frames.py --no-build --phone "$frame_phone"
		fi
	done
	# Opt in with CHECK_BOARDS="s66 s75 s68" CHECK_TESTS="sgold-bare sgold-nsh sgold-shell".
	# The memory card behind the display bridge; skipped while the emulator's phones have no slot for it.
	if opted sgold-card; then
		emu_test sgold-card 's66 s65 cx75 m75' \
			'^(throughput|hotplug|nocard|mmc|mmchc|format|full|pull|cut|skipped|PASS|FAIL)' \
			test/emu/card_test.py --no-build
	fi
	# The full image on the S65 (CHECK_BOARDS=s65 CHECK_TESTS=sgold-s65-card-ram).
	if [[ " $BOARDS " == *" s65 "* ]] && opted sgold-s65-card-ram; then
		emu_test sgold-s65-card-ram s65 '^(PASS|FAIL)' test/emu/sgold_s65_card.py --no-build
	fi
	# An update file on an SGOLD phone (test/emu/sgold_update.py; the bases in FW89_FULLFLASH_<PHONE>):
	# S66 and S65 have flash layout A, the others layouts B; the CF75 has a Spansion flash with every
	# sector protected at the start, the SK65 two dies.
	if opted 'sgold-update-*'; then
		emu_test sgold-update-data 's66 s65' '^(ok|FAIL|PASS)' test/emu/update_test.py --no-build --case data
		emu_test sgold-update-disk 's66 s65' '^(ok|FAIL|PASS)' test/emu/update_test.py --no-build --case disk
		emu_test sgold-update-refused 's66 s65' '^(ok|FAIL|PASS)' \
			test/emu/update_test.py --no-build --case refused
		emu_test sgold-update-card s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case card
		emu_test sgold-update-card-cx75 s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case card --phone cx75
		emu_test sgold-update-c75 s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case data --phone c75
		emu_test sgold-update-cx75 s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case data --phone cx75
		emu_test sgold-update-cf75 s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case data --phone cf75
		emu_test sgold-update-sk65 s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case data --phone sk65
		emu_test sgold-update-disk-c75 s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case disk --phone c75
		emu_test sgold-update-refused-c75 s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case refused --phone c75
		emu_test sgold-update-cut s66 '^(ok|FAIL|PASS)' test/emu/update_test.py --no-build --case cut
		emu_test sgold-update-cut-c75 s66 '^(ok|FAIL|PASS|skipped)' \
			test/emu/update_test.py --no-build --case cut --phone c75
	fi
	if [[ " $BOARDS " == *" s66 "* || (-n $TESTS && " $BOARDS " == *" s65 "*) ]]; then
		if opted sgold-audio sgold-audio-ram sgold-audio-c65 sgold-audio-unknown; then
			emu_test sgold-audio s66 '^(audio|PASS|FAIL)' test/emu/sgold_audio.py --no-build
			emu_test sgold-audio-ram s66 '^(audio|PASS|FAIL)' test/emu/sgold_audio.py --no-build --ram
			emu_test sgold-audio-c65 s66 '^(skipped|audio|PASS|FAIL)' test/emu/sgold_audio.py --no-build --phone c65
			emu_test sgold-audio-unknown s66 '^(PASS|FAIL)' test/emu/sgold_audio.py --no-build --unknown
		fi
		if opted sgold-full-ram; then
			emu_test sgold-full-ram s66 '^(app|PASS|FAIL)' test/emu/sgold_full.py --no-build --ram
		fi
		if opted sgold-format sgold-format-unread; then
			emu_test --alone sgold-format s66 '^(PASS|FAIL)' test/emu/sgold_format.py --no-build
			emu_test --alone sgold-format-unread s66 '^(PASS|FAIL)' test/emu/sgold_format.py --no-build --unread
		fi
		# D125: FFS_B's format cut; the question at boot, Not now, Settings' row, Format (goldens)
		if opted sgold-cut-format; then
			emu_test --alone sgold-cut-format s66 '^(found|again|FAIL|PASS)' test/emu/cut_format_test.py --no-build
		fi
		# The stock volumes after cuts of power: repaired at the start, or refused and unchanged.
		if opted sgold-cut; then
			emu_test --alone sgold-cut s66 '^(damage|refused|cuts|FAIL|PASS)' test/emu/sgold_cut_test.py --no-build
		fi
		if opted sgold-full; then
			emu_test sgold-full s66 '^(app|PASS|FAIL)' test/emu/sgold_full.py --no-build
		fi
		# D111: every default package pulled from the Apps folder over OBEX is the build's.
		if opted sgold-reemit; then
			emu_test --alone sgold-reemit s66 '^(ok|FAIL|PASS)' test/emu/reemit_test.py --no-build
		fi
		if opted sgold-light; then
			emu_test sgold-light s66 '^(PASS|FAIL)' test/emu/sgold_light.py --no-build
		fi
		if opted sgold-light-s65; then
			emu_test sgold-light-s65 s66 '^(skipped|PASS|FAIL)' test/emu/sgold_light.py --no-build --phone s65
		fi
		# Charging in the emulator's charger (doc/hw/sgold-s66-charging.md); about 5 min each.
		if opted sgold-charge; then
			emu_test sgold-charge s66 '^(start|charging|temperature|full|guard|PASS|FAIL)' test/emu/sgold_charge.py --no-build
		fi
		if opted sgold-charge-s65; then
			emu_test sgold-charge-s65 s66 '^(skipped|start|charging|PASS|FAIL)' test/emu/sgold_charge.py --no-build --phone s65
		fi
		for phone in cx70 sp65 sl65 sk65 cx65 m65 c65 c6v c72 c75 cf75 cx75 m75 me75; do
			if opted sgold-charge-$phone; then
				emu_test sgold-charge-$phone s66 '^(skipped|start|charging|PASS|FAIL)' test/emu/sgold_charge.py --no-build --phone $phone
			fi
		done
		# The radio against each phone's stock (doc/hw/gsm-l1-sgold.md "FW89 against the stocks"), one
		# phone per transceiver and the S66 on GSM 850; about 4 min each.
		if opted sgold-rf-s65; then
			emu_test sgold-rf-s65 s66 '^(skipped|registered|[0-9]+ diff|PASS|FAIL)' test/emu/sgold_rf_test.py --no-build --phone s65
		fi
		if opted sgold-rf-cx70; then
			emu_test sgold-rf-cx70 s66 '^(skipped|registered|[0-9]+ diff|PASS|FAIL)' test/emu/sgold_rf_test.py --no-build --phone cx70
		fi
		if opted sgold-rf-c75; then
			emu_test sgold-rf-c75 s66 '^(skipped|registered|[0-9]+ diff|PASS|FAIL)' test/emu/sgold_rf_test.py --no-build --phone c75
		fi
		if opted sgold-rf-s66-850; then
			emu_test sgold-rf-s66-850 s66 '^(skipped|registered|[0-9]+ diff|PASS|FAIL)' test/emu/sgold_rf_test.py --no-build \
				'--gsm=--gsm-arfcn 190'
		fi
		# Low, empty and the switch-off on an empty battery; about 2 min each.
		if opted sgold-battery; then
			emu_test sgold-battery s66 '^(low|empty|charger|PASS|FAIL)' test/emu/sgold_battery.py --no-build
		fi
		if opted sgold-battery-s65; then
			emu_test sgold-battery-s65 s66 '^(skipped|low|empty|charger|PASS|FAIL)' test/emu/sgold_battery.py --no-build --phone s65
		fi
		for phone in cx70 sp65 sl65 sk65 cx65 m65 c65 c6v c72 c75 cf75 cx75 m75 me75; do
			if opted sgold-battery-$phone; then
				emu_test sgold-battery-$phone s66 '^(skipped|low|empty|charger|PASS|FAIL)' test/emu/sgold_battery.py --no-build --phone $phone
			fi
		done
		# The stock's restart from the Phone menu and the console, and FW89 starting again; 2 min each.
		if opted sgold-restart; then
			emu_test sgold-restart s66 '^(Phone menu|console|PASS|FAIL)' test/emu/sgold_restart.py --no-build
		fi
		for phone in s65 cx70 sp65 sl65 sk65 cx65 m65 c65 c6v c72 c75 cf75 cx75 m75 me75; do
			if opted sgold-restart-$phone; then
				emu_test sgold-restart-$phone s66 '^(skipped|Phone menu|console|PASS|FAIL)' test/emu/sgold_restart.py --no-build --phone $phone
			fi
		done
		# Starts by the charger, the alarm and on an empty battery, power-info and the fakes; 5 min each.
		if opted sgold-start-modes; then
			emu_test sgold-start-modes s66 '^(info|charge|switch-on|alarm|low|PASS|FAIL)' test/emu/sgold_start_modes.py --no-build
		fi
		for phone in s65 cx70 sp65 sl65 sk65 cx65 m65 c65 c6v c72 c75 cf75 cx75 m75 me75; do
			if opted sgold-start-modes-$phone; then
				emu_test sgold-start-modes-$phone s66 '^(skipped|info|charge|switch-on|alarm|low|PASS|FAIL)' test/emu/sgold_start_modes.py --no-build --phone $phone
			fi
		done
		# Songs, MIDI and recordings on a headset, each request next to the phone's own routing script; 2 min each.
		if opted sgold-headset; then
			emu_test sgold-headset s66 '^(headset:|PASS|FAIL)' test/emu/sgold_headset.py --no-build
		fi
		if opted sgold-headset-mono; then
			emu_test sgold-headset-mono s66 '^(headset:|PASS|FAIL)' test/emu/sgold_headset.py --no-build --headset mono
		fi
		for phone in s65 cx70 sp65 sl65 sk65 cx65 m65 c65 c6v c72 c75 cf75 cx75 m75 me75; do
			if opted sgold-headset-$phone; then
				emu_test sgold-headset-$phone s66 '^(skipped|headset:|PASS|FAIL)' test/emu/sgold_headset.py --no-build --phone $phone
			fi
		done
		if opted sgold-camera; then
			emu_test sgold-camera s66 '^(camera |skipped|PASS|FAIL)' test/emu/sgold_camera.py --no-build
		fi
		if opted sgold-camera-gsm; then
			emu_test sgold-camera-gsm s66 '^(camera |skipped|PASS|FAIL)' test/emu/sgold_camera.py --no-build --gsm
		fi
			# The tone generator, next to the phone's own routing script; 1 min each.
	if opted sgold-tones; then
			emu_test sgold-tones s66 '^(tones:|PASS|FAIL)' test/emu/sgold_tones.py --no-build
		fi
		for phone in s65 c65 cx75; do
			if opted sgold-tones-$phone; then
				emu_test sgold-tones-$phone s66 '^(skipped|tones:|PASS|FAIL)' test/emu/sgold_tones.py --no-build --phone $phone
			fi
		done
		# The connector's lines when a headset goes in and out, next to the stock's; 1 min each.
		if opted sgold-accessory; then
			emu_test sgold-accessory s66 '^(cable|motor|stereo|mono|none|PASS|FAIL)' test/emu/sgold_accessory.py --no-build
		fi
		for phone in s65 cx70 sp65 sl65 sk65 cx65 m65 c65 c6v c72 c75 cf75 cx75 m75 me75; do
			if opted sgold-accessory-$phone; then
				emu_test sgold-accessory-$phone s66 '^(skipped|cable|motor|stereo|mono|none|PASS|FAIL)' test/emu/sgold_accessory.py --no-build --phone $phone
			fi
		done
		# USB noticed and attached as the phone's stock does, without a PC; usb-idle is the S66's.
		for phone in s65 cx70 sp65 sl65 sk65 cx65 m65 c65 c6v c72 c75 cf75 cx75 m75 me75; do
			if opted usb-idle-$phone; then
				emu_test usb-idle-$phone s66 '^(skipped|usb:|PASS|FAIL)' test/emu/usb_test.py --no-build --no-host --phone $phone
			fi
		done
		# Cursor moves in a Files folder of 200 entries: pixels and time per move (ui-stats)
		if opted sgold-files-bench; then
			emu_test sgold-files-bench s66 '^(bench|skipped|PASS|FAIL)' test/emu/files_bench.py --no-build
		fi
		# Every SGOLD phone's stock with FW89 installed: its board or detected-generic, FIQ, FFS,
		# UI (the fullflashes from FW89_SGOLD_DUMPS; two emulators at a time).
		if opted sgold-boards; then
			emu_test --alone sgold-boards s66 '^(phone|phones|skipped|PASS|FAIL)' test/emu/sgold_boards.py --no-build
		fi
		# A stock whose FFS reaches into FW89's image window: nothing mounted or written, UI up.
		if opted sgold-noffs; then
			emu_test --alone sgold-noffs s66 '^(noffs|skipped|PASS|FAIL)' test/emu/sgold_noffs.py --no-build
		fi
		# Java MIDI through the ARM synth on the S66 and S65 (doc/audiod.md)
		if opted sgold-java-midi; then
			emu_test sgold-java-midi 's66 s65' '^(PASS|FAIL)' test/emu/sgold_java_midi.py --no-build
		fi
		# * held at power-on: 104 MHz for that boot only (doc/hw/keypad.md fact 20)
		if opted sgold-cpu-star; then
			emu_test sgold-cpu-star 's66 s65' '^(PASS|FAIL)' test/emu/cpu_star_test.py --no-build
		fi
		# The stocks' key click on the PMIC, and the LR38826 off before 0E = 14 (doc/hw/sgold-s66-peripherals.md)
		if opted sgold-click-off; then
			emu_test sgold-click-off 's66 s65' '^(clicks|switch-off|PASS|FAIL)' test/emu/sgold_click_off.py --no-build
		fi
		# The microphone and the voice recorder
		if opted sgold-mic sgold-mic-c65 sgold-mic-c6v sgold-mic-cx75 sgold-recorder; then
			emu_test sgold-recorder s66 '^(skipped|recorder|PASS|FAIL)' test/emu/sgold_recorder.py --no-build
			emu_test sgold-mic s66 '^(skipped|mic|PASS|FAIL)' test/emu/sgold_mic.py --no-build
			# One phone for each other DSP stream (doc/hw/sgold-s66-dsp.md)
			emu_test sgold-mic-c65 s66 '^(skipped|mic|PASS|FAIL)' test/emu/sgold_mic.py --no-build --phone c65
			emu_test sgold-mic-c6v s66 '^(skipped|mic|PASS|FAIL)' test/emu/sgold_mic.py --no-build --phone c6v
			emu_test sgold-mic-cx75 s66 '^(skipped|mic|PASS|FAIL)' test/emu/sgold_mic.py --no-build --phone cx75
		fi
		# A call's sound against the stock's routing script, one phone for each PMIC and script header
		if opted sgold-call sgold-call-s65 sgold-call-c75 sgold-call-cx75; then
			emu_test sgold-call s66 '^(skipped|audio: call|PASS|FAIL)' test/emu/sgold_call_test.py --no-build
			for phone in s65 c75 cx75; do
				emu_test sgold-call-$phone s66 '^(skipped|audio: call|PASS|FAIL)' test/emu/sgold_call_test.py \
					--no-build --phone $phone
			done
		fi
		# A call with sound both ways on the Osmocom network
		if opted sgold-gsmnet-call sgold-gsmnet-call-c75; then
			gsmnet_test sgold-gsmnet-call s66 '^(skipped|earpiece|loudspeaker|telephony|PASS|FAIL)' \
				test/emu/sgold_gsmnet_call.py --no-build
			gsmnet_test sgold-gsmnet-call-c75 s66 '^(skipped|earpiece|loudspeaker|telephony|PASS|FAIL)' \
				test/emu/sgold_gsmnet_call.py --no-build --phone c75
		fi
		# The radio's programs, words and timing through a call there, against the stock's
		if opted sgold-gsmnet-rf sgold-gsmnet-rf-c75; then
			gsmnet_test sgold-gsmnet-rf s66 '^(skipped|[0-9]+ diff|PASS|FAIL)' test/emu/sgold_gsmnet_rf.py --no-build
			gsmnet_test sgold-gsmnet-rf-c75 s66 '^(skipped|[0-9]+ diff|PASS|FAIL)' \
				test/emu/sgold_gsmnet_rf.py --no-build --phone c75
		fi
		# Messages both ways on it, found by paging
		if opted sgold-gsmnet-sms; then
			gsmnet_test sgold-gsmnet-sms s66 '^(skipped|s66 sms|PASS|FAIL)' test/emu/sgold_gsmnet_sms.py --no-build
		fi
		# Ringing and busy tones there, against the stock's
		if opted sgold-gsmnet-tones; then
			gsmnet_test sgold-gsmnet-tones s66 '^(skipped|s66 call tones|PASS|FAIL)' \
				test/emu/sgold_gsmnet_tones.py --no-build
		fi
		# Paging sleep, a message and a call there with Bluetooth on, each phone with a BlueMoon; 5 min each
		for phone in s66 s65 sp65 cx75 m75 sk65; do
			if opted "sgold-gsmnet-bluetooth-$phone"; then
				gsmnet_test "sgold-gsmnet-bluetooth-$phone" s66 '^(skipped|[^ ]+ (registered|after|in a|call)|PASS|FAIL)' \
					test/emu/sgold_gsmnet_bluetooth.py --no-build --phone "$phone"
			fi
		done
		# Calls and messages both ways, GSM off and on, the switch-off; the main phones' is gsmnet-phone
		if opted sgold-gsmnet-phone; then
			gsmnet_test sgold-gsmnet-phone s66 '^(skipped|s66 |PASS|FAIL)' test/emu/gsmnet_phone.py --no-build
		fi
		# The SIM's PIN, PUK, menu, fixed dialling, messages and page, as the main phones' sim-*
		for sim in menu puk code fixed info sms; do
			if opted "sgold-sim-$sim"; then
				emu_test "sgold-sim-$sim" s66 '^(skipped|PASS|FAIL)' "test/emu/sim_${sim}_test.py" --no-build
			fi
		done
		if opted sgold-sim-sms-copy; then
			emu_test sgold-sim-sms-copy s66 '^(skipped|PASS|FAIL)' test/emu/sim_sms_test.py --no-build --multipart
		fi
		# The clock and the zone from there
		if opted sgold-gsmnet-time; then
			gsmnet_test sgold-gsmnet-time s66 '^(skipped|s66 time|PASS|FAIL)' test/emu/sgold_gsmnet_time.py --no-build
		fi
		# Packet data on the emulator's own cell: Agave and the app store
		if opted sgold-gprs; then
			emu_test sgold-gprs s66 '^(skipped|gprs:|PASS|FAIL)' test/emu/sgold_gprs.py --no-build
		fi
		# A DSP that stops answering, with each of the stocks' streams (doc/dsp-manager.md)
		if opted sgold-hang sgold-hang-c65 sgold-hang-c6v sgold-hang-cx75; then
			emu_test sgold-hang s66 '^(skipped|hang|PASS|FAIL)' test/emu/sgold_hang.py --no-build
			emu_test sgold-hang-c65 s66 '^(skipped|hang|PASS|FAIL)' test/emu/sgold_hang.py --no-build --phone c65
			emu_test sgold-hang-c6v s66 '^(skipped|hang|PASS|FAIL)' test/emu/sgold_hang.py --no-build --phone c6v
			emu_test sgold-hang-cx75 s66 '^(skipped|hang|PASS|FAIL)' test/emu/sgold_hang.py --no-build --phone cx75
		fi
		if opted sgold-agave; then
			# Agave from the 8 MiB apps area, with the memory it leaves (doc/browser.md)
			emu_test sgold-agave s66 '^(ok|skipped|PASS|FAIL)' test/emu/agave_test.py --no-build
		fi
		# The image's console
		if opted sgold-console; then
			emu_test sgold-console s66 '^(console|PASS|FAIL)' test/emu/sgold_console.py --no-build
		fi
		if opted sgold-console-cx70; then
			emu_test sgold-console-cx70 s66 '^(skipped|console|PASS|FAIL)' test/emu/sgold_console.py --no-build --phone cx70
		fi
		# The crash writer on SGOLD (D117): the stock's EXIT, faults put in through gdb's fixed
		# port 1234, so one at a time.
		if opted sgold-logs; then
			emu_test --alone --lock gdb sgold-logs 's66 s65 c75 sk65' '^(logs|FAIL|PASS)' \
				test/emu/logs_test.py --no-build
		fi
		# The time set in Settings survives a reset (doc/hw/rtc.md)
		if opted sgold-rtc; then
			emu_test sgold-rtc s66 '^(first start|after reset|PASS|FAIL)' test/emu/sgold_rtc_test.py --no-build
		fi
		if opted sgold-rtc-ram; then
			emu_test sgold-rtc-ram s66 '^(first start|after reset|PASS|FAIL)' test/emu/sgold_rtc_test.py --no-build --ram
		fi
		# The BlueMoon of the six phones that have one, against their stocks' start and stop; then, on
		# the S66 with the virtual radio, the pages and services SGOLD2 has (doc/hw/bluetooth.md)
		for phone in s66 s65 sp65 cx75 m75 sk65; do
			if opted "sgold-bluetooth-$phone"; then
				emu_test "sgold-bluetooth-$phone" s66 '^(skipped|PASS|FAIL)' \
					test/emu/sgold_bluetooth.py --no-build --phone "$phone"
			fi
		done
		for mode in "network local" "network reverse" "network package" incoming-connect incoming-direct reconnect readonly gamepad restart; do
			name=sgold-bluetooth-${mode#network }
			if bt_opted "$name"; then
				# shellcheck disable=SC2086 # "network local" is an option and its value
				emu_test "$name" s66 '^(bluetooth:|PASS|FAIL)' test/emu/bluetooth_files_test.py --no-build --$mode
			fi
		done
		if bt_opted sgold-bluetooth-files; then
			emu_test sgold-bluetooth-files s66 '^(PASS|FAIL)' test/emu/bluetooth_files_test.py --no-build
		fi
		for mode in sbc aac headphones-sbc headphones-aac; do
			if bt_opted "sgold-bluetooth-$mode"; then
				emu_test "sgold-bluetooth-$mode" s66 '^(bluetooth:|PASS|FAIL)' test/emu/bluetooth_files_test.py --no-build --audio "$mode"
			fi
		done
		if bt_opted sgold-bluetooth-speaker; then
			# With ideal memory the ARM keeps up with streams that break off on a phone.
			emu_test sgold-bluetooth-speaker s66 '^(bluetooth:|PASS|FAIL)' test/emu/bluetooth_files_test.py --no-build --audio speaker --memory-timing
		fi
		if bt_opted sgold-bluetooth-pan; then
			emu_test sgold-bluetooth-pan s66 '^(bluetooth:|PASS|FAIL)' test/emu/bluetooth_test.py --no-build
		fi
		if opted sgold-r65; then
			emu_test sgold-r65 s66 '^(navigation|keys|skipped|PASS|FAIL)' test/emu/sgold_shell.py --no-build --profile r65 --all-keys
		fi
		if opted sgold-sirius; then
			emu_test sgold-sirius s66 '^(navigation|keys|skipped|PASS|FAIL)' test/emu/sgold_shell.py --no-build --profile sirius --all-keys
		fi
		if opted sgold-sk65; then
			emu_test sgold-sk65 s66 '^(navigation|keys|skipped|PASS|FAIL)' test/emu/sgold_shell.py --no-build --profile sk --all-keys
		fi
		if opted sgold-package; then
			emu_test sgold-package s66 '^(flash:|cable:|skipped|PASS|FAIL)' test/emu/sgold_package.py
		fi
		if opted sgold-bootsvc; then
			emu_test sgold-bootsvc s66 '^(cable|flash|control|FAIL|PASS)' test/emu/bootsvc_test.py --no-build
		fi
		emu_test sgold-shell s66 '^(navigation|PASS|FAIL)' test/emu/sgold_shell.py --no-build
		emu_test sgold-nsh s66 '^(tick|heap|stack|pattern|keys|ostest|PASS|FAIL)' test/emu/sgold_nsh.py --no-build
		[[ " $BOARDS " != *" s66 "* ]] || emu_test sgold-bare 's66 s75 s68' '^(image:|PASS|FAIL)' test/emu/sgold_bare.py --no-build
	fi
	if opted uart-probe; then
		emu_test uart-probe 's66 el71 s75 s68' '^(PASS|FAIL)' test/emu/uart_probe.py --no-build
	fi
	# Bare-metal first light; NuttX NSH with the uptime check; FW89's image,
	# up to fw89_main's banner and bus check
	emu_test bare-hello 'el71 e71 s75 s68 c81' '^(PM_WADOG|FAIL|PASS)' \
		test/emu/bare_hello.py --no-build --heartbeats 10
	emu_test --alone nuttx-nsh 'el71 e71 s75 s68 c81' '^(uptime|PM_WADOG|FAIL|PASS)' \
		test/emu/nuttx_nsh.py --no-build --uptime 30
	emu_test fw89 'el71 e71 s75 s68 c81' '^(PM_WADOG|FAIL|PASS)' \
		test/emu/nuttx_nsh.py --no-build --config fw89 --banner-timeout 30 --main-timeout 30 --idle 5
	# D83: a thread's stack overflow stops the phone with the thread's name
	emu_test stack-guard 'el71 s75 s68 c81' '^(stack-guard|FAIL|PASS)' \
		test/emu/stack_guard_test.py --no-build
	# D143: quick keys' "ui-stats:" lines stay out of dmesg.log, the screen goes off 3 s after the
	# keypad locks, Developer → Logging off and on, kept over a restart
	emu_test logging 'el71 s75' '^(keys|lock|off|on|FAIL|PASS)' \
		test/emu/logging_test.py --no-build
	# D101, D113: /data/fw89var/logs/dmesg.log after a boot, FW89's files only under
	# /data/fw89var after a restart, and a panic stops the phone with no restart
	emu_test logs 'el71 s75 s68 c81' '^(logs|FAIL|PASS)' test/emu/logs_test.py --no-build
	emu_test crash-now 'el71 s75 c81' '^(crash-now|FAIL|PASS)' test/emu/crash_now_test.py --no-build
	emu_test logs-spansion 's75 c81' '^(logs|FAIL|PASS)' test/emu/logs_test.py --no-build --spansion
	# A wired headset takes AC_TX and AC_RX from the console's UART and gives them back
	emu_test headset-uart 'el71 s75 c81' '^(headset|console|FAIL|PASS)' test/emu/headset_uart_test.py --no-build
	# Every kind of hang and of a crash inside the crash path leaves its report in EXIT
	emu_test --parts 'hang panic flash sleep off' hang 'el71 s75 c81' '^(hang|FAIL|PASS)' test/emu/hang_test.py --no-build
	emu_test --parts 'hang panic flash sleep off' hang-spansion 's75 c81' '^(hang|FAIL|PASS)' test/emu/hang_test.py --no-build --spansion
	# D127: /data filled by a thread at 100 (the console's fill; the S66's OBEX push into obexd)
	# without a "wdt:" missed or late line, and powerd's longest heartbeat gap under 2.5 s
	emu_test disk-fill 'el71 s66' '^(fill|big|push|wdt|off|FAIL|PASS)' test/emu/disk_fill_test.py --no-build
	emu_test disk-fill-own 'el71 s68' '^(fill|big|wdt|off|FAIL|PASS)' test/emu/disk_fill_test.py --own --no-build
	# D113: with /data's layout unknown or /data read-only the log goes to the card;
	# fw89 dmesg
	emu_test logs-card 'el71 s75 c81' '^(card|no card|read-only|FAIL|PASS)' test/emu/logs_card_test.py --no-build
	emu_test cpu-star 'el71 s75' '^(PASS|FAIL)' test/emu/cpu_star_test.py --no-build
	# HAL tests: every suite in test/hal/suites/ (haltest.py builds its own image, named after
	# the instance); on the EL71 also the selftest whose failing assertion must fail the run
	emu_test haltest 'el71 s75 s68 c81' '^(PM_WADOG|FAIL|PASS)' tools/emu/haltest.py
	emu_test haltest-fail el71 '^(FAIL|PASS)' \
		tools/emu/haltest.py --suite fail --expect-fail 'fail: deliberately failing assertion'
	# keypad: every key, a long END and a repeat through `fw89 key-log`, against
	# test/emu/<board>/goldens/key-log.txt, with END held at start (ONLINE)
	emu_test keylog 'el71 s75 s68 c81' '^(END held|FAIL|PASS)' test/emu/key_log.py --no-build
	# display: display-test screenshots, update time, backlight trace
	emu_test display 'el71 s75 s68 c81' '^(panel|full-screen update|backlight|w2182|FAIL|PASS)' \
		test/emu/display_test.py --no-build
	# /data: pre-loaded sieffs image, persistence, FS overhead, RWW proof, power cuts (5 here; the
	# acceptance run is test/emu/nor_data.py --runs 20), fw89img verify
	emu_test nor-data 'el71 s75 c81' '^(preload|persist|overhead|rww|powercut:|verify|FAIL|PASS)' \
		test/emu/nor_data.py --no-build --runs 5
	# DSP: tone, volume step and headset route (EL71), corrupted stream refused; the DSP boots
	# from the image's own stream with every other copy zeroed (D12)
	emu_test dsp 'el71 s75 s68 c81' '^(stripped|dsp: booted|tone tone|volume|speaker|headset|corrupted: dsp|FAIL|PASS)' \
		test/emu/dsp_test.py --no-build
	# D123: the DSP hung during playback with layer 1 camped (fw89 dsp-hang): restarted, the track
	# plays to its end, layer 1 restarts and camps again, the hang's lines in dmesg.log
	emu_test dsp-hang 'el71 s75 s68 c81' '^(camped|playing|hang|audio|gsm|info|logged|FAIL|PASS)' \
		test/emu/dsp_hang_test.py --no-build
	# power: PMIC, battery within 2 %, RTC and CLOCK_REALTIME across a reset, the UI's
	# switch-off on the PMIC trace, the watchdog hang test. Alone: the start's CLOCK_REALTIME is
	# compared with the host's clock (+-10 s; 18 s behind with 24 jobs, 2026-12-19)
	emu_test --alone power 'el71 s75' \
		'^(boot|power-info: battery|start|after reset|rtc|poweroff|hang|PM_WADOG|FAIL|PASS)' \
		test/emu/power_test.py --no-build
	# Settings, Keys and the switcher's keys by real presses, a Java program's softkeys too (D213).
	emu_test keys 'el71 e71 s75 s66' '^(keys|skipped|PASS|FAIL)' test/emu/keys_test.py --no-build
	# The steady LED stays lit through display blank and wake.
	emu_test torch 'el71 s75' '^(FAIL|PASS)' test/emu/torch_test.py --no-build
	# The idle screen's Phone menu: GSM off stops layer 1 and stays off over a restart (the
	# setting read at start), GSM on resumes the search, Restart boots FW89 again, Switch off
	emu_test power-menu el71 '^(menu|gsm|restart|reset|off|FAIL|PASS)' \
		test/emu/power_menu_test.py --no-build
	# The bench's "fw89 radio tx off|on" (D38, images): each kept and read at the next
	# start ("telephony: transmit off", "on").
	emu_test transmit 'el71 s75 s68 c81' '^(start|setting|restart|FAIL|PASS)' \
		test/emu/transmit_test.py --no-build
	# The crystal behind the Bluetooth radio is tuned with GSM off too (doc/hw/bluetooth.md)
	emu_test crystal 'el71 s75 s68 c81' '^(gsm|FAIL|PASS)' test/emu/crystal_test.py
	# Restart (doc/hw/watchdog.md facts 24-31): the method line whole on the console, the stock's
	# restart sequence before SCU_RST_CON; RAM boot: the boot ROM and the stock's PM_WADOG
	# take-over after it, powerd's stack; flash: FW89 starts again
	emu_test restart 'el71 s75 s68 c81' '^(record|ram:|sequence|stock:|radio:|powerd|flash:|FAIL|PASS)' \
		test/emu/restart_test.py --no-build
	# UI and SDK: the shell and messages walks against
	# test/emu/<board>/goldens/{shell,messages}-*.png, LVGL heap and list render time from ui-bench
	emu_test shell 'el71 s75 s68 c81' '^(ui-bench|FAIL|PASS)' \
		test/emu/uidemo.py --no-build --walk test/ui/shell.walk --walk test/emu/messages.walk
	emu_test history 'el71 s75' '^(ui-bench|FAIL|PASS)' test/emu/uidemo.py --no-build --walk test/emu/history.walk
	emu_test features 'el71 s75' '^(ui-bench|FAIL|PASS)' test/emu/uidemo.py --no-build --walk test/emu/features.walk
	emu_test t9 'el71 s75' '^(ui-bench|FAIL|PASS)' test/emu/uidemo.py --no-build --walk test/emu/t9.walk
	emu_test organizer 'el71 s75' '^(ui-bench|FAIL|PASS)' test/emu/uidemo.py --no-build --walk test/emu/organizer.walk
	# An alarm in a phone that is off: the RTC's alarm at each switch-off, starts by it (doc/powerd.md)
	emu_test alarm-start 'el71 s75' '^(off|start|no|yes|end|snooze|alone|empty|summer|stock|FAIL|PASS)' \
		test/emu/alarm_start_test.py --no-build
	emu_test reminder 'el71 s75' '^(off|start|close|snooze|on|FAIL|PASS)' test/emu/reminder_test.py --no-build
	emu_test alarm 'el71 s75' '^(FAIL|PASS)' test/emu/uidemo.py --no-build --keys-only --walk test/emu/alarm.walk
	# The Camera with the emulated OV9650 seeing test/emu/camera_input.py's shapes: the viewfinder
	# and the saved photos' screens against goldens, Settings, the Photo/Video switch
	emu_test camera el71 '^(ui-bench|FAIL|PASS)' test/emu/uidemo.py --no-build --walk test/emu/camera.walk \
		--camera image:shapes
	# The Camera's keys while the viewfinder streams, with the memory cost model:
	# scan to screen within a budget on the phone's clock, Settings, the video switch, recording
	emu_test camera-latency el71 '^(latency|ui-bench|FAIL|PASS)' test/emu/uidemo.py --no-build \
		--keys-only --walk test/emu/camera-latency.walk --camera image:shapes \
		--memory-timing
	# The Camera's photos (D138) at every size through the keys, all qualities and formats on EL71/E71, pulled off the
	# card: geometry, PSNR/SSIM and colour against what the sensor saw, the JPEG Exif
	emu_test camera-photo 'el71 e71 s75 c81' '^(camera_photo_test: IMG|FAIL|PASS)' \
		test/emu/camera_photo_test.py --no-build
	# The Camera's flash modes: the steady LED around a photo, never the high-current trigger
	emu_test camera-flash 'el71 s75' '^(FAIL|PASS)' test/emu/camera_flash_test.py --no-build
	emu_test camera-bridge s75 '^(ui-bench|FAIL|PASS)' test/emu/uidemo.py --no-build --walk test/emu/camera-bridge.walk --camera image:shapes
	# The folder picker: Settings → Storage → Screenshots, a new folder on the phone chosen, and a
	# screenshot (the switcher's *) that must land in it (fw89 card tree)
	emu_test folder-pick 'el71 s75' '^(ui-bench|FAIL|PASS)' test/emu/uidemo.py --no-build --walk test/ui/folder-pick.walk
	# Disk usage on a card with 900 small files: cancel, browse, an entry shown in Files and deleted
	# there, the card pulled while it is shown and read; then the card on the host
	emu_test disk-usage 'el71 s75' '^(FAIL|PASS)' test/emu/disk_usage_test.py --no-build
	# The voice recorder: pause, background, play, rename, delete, a call, the card pulled, the power
	# cut; every file on the card decodes, on the EL71 with the tone the microphone heard
	emu_test screenrec 'el71 s75 c81' '^(screenrec|FAIL|PASS)' test/emu/screenrec_test.py --no-build
	emu_test recorder 'el71 s75 c81' '^(recorder_test|FAIL|PASS)' test/emu/recorder_test.py --no-build
	emu_test terminal 'el71 s75 s68 c81' '^(ui-bench|FAIL|PASS)' \
		test/emu/uidemo.py --no-build --walk test/ui/terminal.walk
	# SVC: NuttX's own SVCs (context switches) work, a foreign "svc #0x8001" panics in
	# arm_syscall.c with its return address (no foreign-SWI hook, D17)
	emu_test svc 'el71 s75 s68 c81' '^(svc-test|foreign|FAIL|PASS)' test/emu/svc_test.py --no-build
	# The Java VM, in every image (test/emu/<board>/goldens/java-hello.png): it runs a CLDC
	# program and the hello MIDlet, a failed run is followed by a good one.
	emu_test java 'el71 s75 s68 c81' '^(java:|FAIL|PASS)' test/emu/java_test.py --no-build
	# The same with /data/fw89var/java/nojit: the interpreter alone, where the collections hit
	# interpreted frames (patch 0017).
	emu_test java-nojit 'el71 s75' '^(java:|FAIL|PASS)' test/emu/java_test.py --no-build --nojit
	# Apps and the main menu have each suite's own icon, read from its jar only once, also over a
	# restart. The list against test/emu/<board>/goldens/java-icons-*.png, and
	# decoding the icon of a game-sized jar takes less than half a second.
	emu_test java-icons 'el71 s75' '^(java_icons_test|FAIL|PASS)' test/emu/java_icons_test.py --no-build
	# Apps has every Java program in its first frame, and follows changes in place.
	emu_test apps-list 'el71 s75' '^(apps_list_test|FAIL|PASS)' test/emu/apps_list_test.py --no-build
	# A MIDlet killed from the switcher ends within its grace period, the next one starts with
	# its own screen, and the free memory comes back; a run that doesn't end is reported stuck.
	emu_test java-kill 'el71 s75 s68 c81' '^(java-kill|ok|FAIL|PASS)' test/emu/java_kill_test.py --no-build
	# Nano is downloaded only for this explicitly requested package test.
	if [[ " $TESTS " == *" nano "* ]]; then
		emu_test nano el71 "^(FAIL|PASS)" packages/nano/test.py --no-build --bench
	fi
	# D111: .elf programs and apps run from RAM: arguments, stdin, Ctrl-C, faults that end only the
	# program, out of memory, freed leaks, and a UI app from Files.
	emu_test programs 'el71 s75' '^(ok|FAIL|PASS)' test/emu/programs_test.py --no-build
	emu_test programs-card 'el71 s75' '^(ok|FAIL|PASS)' test/emu/programs_test.py --no-build --card
	# D111 step 4: installed packages: install from the terminal and Files, run from the PATH and
	# the hot window, uninstall from the terminal, Files and Settings → Apps, a power cut while
	# installing, and the relink after a new core.
	emu_test packages 'el71 s75' '^(ok|FAIL|PASS)' test/emu/packages_test.py --no-build
	emu_test launcher 'el71 s75' '^(FAIL|PASS)' test/emu/launcher_test.py --no-build
	# Packages run from a file without installing, on an installed image and in a RAM boot; the
	# uninstall of a library with what uses it.
	emu_test memory-packages 'el71 s75' '^(memory:|FAIL|PASS)' \
		test/emu/memory_packages_test.py --no-build
	# The S75 has no display in the emulator after a RAM boot, so no UI.
	emu_test memory-packages-ram 'el71' '^(memory:|FAIL|PASS)' \
		test/emu/memory_packages_test.py --no-build --ram
	# D147: an .upd89 update opened in Files, written by the updater, and the new firmware's start:
	# from the card and from /data, over the stock from a RAM boot (not the S75: no display in the
	# emulator), and updates that are refused. The S68 has no card slot.
	emu_test update-card 'el71 e71 s75 c81' '^(ok|FAIL|PASS)' test/emu/update_test.py --no-build --case card
	emu_test update-data 'el71 e71 s75 s68 c81' '^(ok|FAIL|PASS)' test/emu/update_test.py --no-build --case data
	emu_test update-dyb 's75 c81' '^(ok|FAIL|PASS)' test/emu/update_test.py --no-build --case dyb
	emu_test update-refused 'el71 e71 s75 s68 c81' '^(ok|FAIL|PASS)' \
		test/emu/update_test.py --no-build --case refused
	emu_test update-ram-card 'el71 e71' '^(ok|FAIL|PASS)' test/emu/update_test.py --no-build --case ram-card
	emu_test update-ram-data 'el71 e71 s68' '^(ok|FAIL|PASS)' test/emu/update_test.py --no-build --case ram-data
	# D131: the CJK font as the cjkfont package: boxes while the store writes or without it.
	emu_test cjk-font 'el71 s75' '^(ok|FAIL|PASS)' test/emu/cjk_font_test.py --no-build
	# D111: /app's files are the packages again: Files and OBEX copy each default package out,
	# Files uninstalls it and installs the copy, and it runs. Alone: OBEX's timeouts are the host's.
	emu_test --alone reemit 'el71' '^(ok|FAIL|PASS)' test/emu/reemit_test.py --no-build
	# D111: FFmpeg as a library package: installed, the video service resolves it, and ffbench's
	# three variants (built in, apps flash, SDRAM hot code) decode the same frames.
	emu_test ffmpeg-package 'el71' '^(ok|FAIL|PASS)' test/emu/ffmpeg_package_test.py --no-build
	# FFmpeg's second package: missing, for another build, installed and removed (doc/video.md).
	emu_test video-extra 'el71 s66' '^(skipped|ok|FAIL|PASS)' test/emu/video_extra_test.py --no-build
	# D70: a minimized MIDlet drops javad's 52 MHz floor, its own thread keeps time, and back in
	# front it holds 52 again and gets keys and frames.
	emu_test java-hidden 'el71 s75 s68 c81' '^(java-hidden|ok|FAIL|PASS)' test/emu/java_hidden_test.py --no-build
	# Java's speed (doc/java.md "Speed"): bench.jar's timings; its scene, drawn by the drawing
	# natives, must be the JDK's picture of the same Java code.
	emu_test java-bench 'el71 s75' '^(Bench:|FAIL|PASS)' test/emu/java_bench.py --no-build
	# M3G (doc/java.md "M3G"): m3g.jar's checks, its frames' hashes (the same on every phone and
	# on the JDK, test_m3g_java.py) and its frames per second.
	emu_test java-m3g 'el71 s75' '^(M3G:|FAIL|PASS)' test/emu/java_m3g.py --no-build
	# The VM's doubles and floats (doc/java.md "Doubles"): math.jar against the host's JDK 8,
	# with the compiler and interpreted.
	emu_test java-math el71 '^(java-math|ok|FAIL|PASS)' test/emu/java_math.py --no-build
	# memory card: no card; a directory card (names, checksums, read throughput, hot plug); an
	# image card (5 MiB write, reboot, read back, fsck.vfat -n); the same with MMC cards in byte and
	# sector mode (QEMU's eMMC model); the mmci HAL suite with an image card (identification,
	# single and multiple block DMA transfers)
	emu_test card 'el71 s75 c81' '^(nocard|dir|throughput|hotplug|image|mmc|mmchc|FAIL|PASS)' \
		test/emu/card_test.py --no-build
	emu_test haltest-card 'el71 s75' '^(# CMD18|FAIL|PASS)' \
		tools/emu/haltest.py --suite mmci --sdcard build/check-card.img
	# D71 PC file access (doc/obex.md): the stock's AT answers, the capacity query against statfs,
	# sieobex's list, push, pull and delete in /Data and on the card, the console after the session.
	# Alone: the "+++" guards and sieobex's response timeouts run on the host's clock.
	emu_test --alone obex 'el71 s75' '^(at|info|sieobex|console|FAIL|PASS)' \
		test/emu/obex_test.py --no-build
	# A PC's whole session on a phone in use: GSM off, a cable the EL71 doesn't know, keys pressed. No
	# console byte in the dialogue, no SCCU sleep during it, the console back, a client gone mid-PUT.
	emu_test --alone obex-session 'el71 s75' '^(sleep|session|console|reopen|FAIL|PASS)' \
		test/emu/obex_session_test.py --no-build
	# D128 speed negotiation: AT+IPR's list, the fallbacks (silence, "+++", the cable), sieobex at
	# 115200 and at the fastest speed (with $FW89_SIEOBEX a sieobex that negotiates). Alone: the
	# "+++" guards and sieobex's timeouts run on the host's clock. s66 with CHECK_BOARDS.
	emu_test --alone obex-speed 'el71 s66' '^(at|fallback|escape|unplug|sieobex|FAIL|PASS)' \
		test/emu/obex_speed_test.py --no-build
	# audiod: per-format match with the host pipeline, EQ, seek, pitch, headset hot plug and
	# unplug pause, a 3-minute MP3 under a UI key script (EL71); the WAV match (S75)
	emu_test audiod 'el71 s75 s68 c81' '^(headset|pipeline|info|eq|seek|pitch|unplug|underruns|FAIL|PASS)' \
		test/emu/audiod_test.py --no-build
	# Music without a break while the phone is busy, followed through the captured sound; then a queue
	# that is paused, sought and skipped, with the place heard against the place shown.
	emu_test playback 'el71 s75' '^(mp3|wav|FAIL|playback)' \
		test/emu/playback_test.py --no-build --kinds mp3,wav --loads hold,keys,data --seconds 25
	# Live NOR suspend and resume with a competing reader, the speaker and GSM on.
	emu_test playback-nor "$MAIN_BOARDS" '^(mp3|wav|  NOR:|FAIL|playback)' \
		test/emu/playback_test.py --no-build --source data --kinds mp3,wav --loads program --gsm on --seconds 25
	emu_test playback-nor-spansion 's75 c81' '^(mp3|wav|  NOR:|FAIL|playback)' \
		test/emu/playback_test.py --no-build --source data --kinds mp3,wav --loads program --gsm on --seconds 25 --spansion
	# The radio switched on and off, also in a packet uplink, which shares the DSP.
	emu_test playback-radio 'el71 s75' '^(mp3|FAIL|playback)' \
		test/emu/playback_test.py --no-build --kinds mp3 --loads radio --gsm on --seconds 60
	emu_test playback-controls 'el71 s75' '^(controls|FAIL|playback)' \
		test/emu/playback_test.py --no-build --kinds mp3,wav,flac --seconds 30 --controls 25
	# DSP synthesis hashes against the ARM paths and captured speaker tones.
	emu_test mp3-dsp 'el71 s75 s68 c81' '^(mp3|FAIL|PASS)' test/emu/mp3_dsp_test.py --no-build
	# AAC-LC synthesis jobs (D122): the model's PCM, direct output, FLAC/MP3/AAC overlay switches;
	# then decodes and a play across the built-in cell's packet channel (77 without one).
	emu_test aac-dsp 'el71 s75 s68 c81' '^(aac|FAIL|PASS)' test/emu/aac_dsp_test.py --no-build
	emu_test aac-dsp-gprs 'el71' '^(aac gprs|FAIL|PASS|SKIP)' test/emu/aac_dsp_test.py --no-build --gprs
	# A steady tone while the synthesis moves between the DSP and the ARM.
	for codec in aac mp3; do
		emu_test "$codec-dsp-handover" 'el71 s75' "^($codec handover|FAIL|PASS|SKIP)" \
			test/emu/aac_dsp_test.py --no-build --handover "$codec"
	done
	# DSP FLAC decoder (EL71): every FLAC fixture's PCM hash with flac-dsp and dr_flac against
	# the host, a 44.1 kHz sine without dropouts, tone and volume afterwards, and the ARM decoder
	# alone with audio.dsp_decoders = 0
	emu_test flac-dsp el71 '^(time|sine|tone|vol|FAIL|PASS)' test/emu/flac_dsp_test.py --no-build
	# The microphone through audiod's capture (doc/audiod.md "Capture", D140): micfeed's 1 kHz tone,
	# every 20 ms block for 10 s, the pitch and level, playback refused meanwhile
	emu_test mic el71 '^(mic|FAIL|PASS)' test/emu/mic_test.py --no-build
	# Video recording (D140): fw89 camera-record from the test pattern with micfeed's tone at both
	# sizes, FW89's video player playing it with sound, FFmpeg decoding both files on the host
	emu_test camera-record el71 '^(record|camera-record|player|host|1|3|FAIL|PASS)' test/emu/camera_record_test.py --no-build
	# Video sound (the owner, 2026-12-20): recorded AVI (IMA ADPCM) stopped mid-way, then MP4 (AAC),
	# then the MP4 again after a DSP hang with GSM off: the 1 kHz tone in the WAV for each play
	emu_test video-sound el71 '^(avi|mp4|restart|dsp: (hung|restarted)|audiod: output|FAIL|PASS)' \
		test/emu/video_sound_test.py --no-build
	# Keep GSM on across the hang to exercise the concurrent layer 1 restart.
	emu_test video-sound-gsm el71 '^(avi|mp4|restart|late|dsp: (hung|restarted)|audiod: output|FAIL|PASS)' \
		test/emu/video_sound_test.py --no-build --gsm-on
	# The same from the emulated camera seeing test/emu/camera_input.py's clip: the pictures are the
	# clip's frames in step with their times, both sizes the same field of view, the frame rate and
	# each stage's cost, the sound
	emu_test camera-record-cam 'el71 e71' '^(mp4|avi|camera |FAIL|PASS)' \
		test/emu/camera_record_cam_test.py --no-build
	# The zoom during a recording, by the console and by the keys: every picture whole and at one
	# step, the steps in order, the times and the sound across them
	emu_test camera-zoom-record 'el71 e71 s75 c81' '^(mp4|avi|zoom|FAIL|PASS)' \
		test/emu/camera_zoom_record_test.py --no-build
	# player: every built-in sample from the idle screen against the host render, the Music
	# walk against test/emu/<board>/goldens/player-*.png, a card's track
	emu_test player 'el71 s75' '^(play|ui|card|lag|folder|open|0[1-6]-|FAIL|PASS)' test/emu/player_test.py --no-build
	# a song with a long title: what the screen draws while it is lit, dark, and another app's
	# the music key, * and #, Music's menus, a deleted song, Music closed in the switcher
	emu_test player-keys 'el71 s75' '^(ui|FAIL|PASS)' test/emu/player_test.py --no-build --only keys
	emu_test player-draw s75 '^(draw|FAIL|PASS)' test/emu/player_draw_test.py --no-build
	# MIDI through the DSP synth with the stock bank copied in (doc/audiod.md "MIDI", doc/java.md
	# "Sound"): a MIDI file in audiod and test/java/midi.jar's MMAPI and vendor sounds. A failed wave
	# download fails it (doc/hw/dsp-midi.md fact 21).
	emu_test midi 'el71 s75 s68 c81' '^(player|hold|bank|java|FAIL|PASS)' test/emu/midi_test.py --no-build
	# idle screen, menu and keypad lock: test/ui/idle.walk and test/emu/idle-apps.walk against
	# test/emu/<board>/goldens/idle-*.png (every app from the menu and back), the lock's event log,
	# the idle widget's play/pause on the WAV capture, the user wallpaper
	emu_test idle 'el71 s75' '^(lock|widget|wallpaper|FAIL|PASS)' test/emu/idle_test.py --no-build
	# D70 CPU clock governor: 6.5 MHz residency on the idle screen, governor off/on, audiod's request
	# while a sample plays (no underrun)
	emu_test cpu 'el71 s75 s68 c81' '^(idle|off|on|audio|FAIL|PASS)' test/emu/cpu_test.py --no-build
	# D86 SCCU sleep, no data cable: the stock's sleeps traced, then FW89 camped, 5 min with the screen on
	# and 10 min off, of phone time (residency, a sleep per paging period, own paging blocks, PMIC
	# watchdog window, RTC against the system clock), a key ending a sleep
	emu_test sccu-sleep 'el71 s75 s68 c81' '^(stock|soak|residency|key|FAIL|PASS)' test/emu/sccu_sleep_test.py --no-build
	emu_test sccu-off 'el71 s75 s68 c81' '^(off|FAIL|PASS)' test/emu/sccu_off_test.py --no-build
	# GSM on without a network: asleep between two searches as the stock, then a cell comes into reach
	emu_test sccu-nocell 'el71 e71 s75 s68 c81' '^(pause|key|cell|FAIL|PASS)' test/emu/sccu_nocell_test.py --no-build
	emu_test sccu-nocell-pin el71 '^(pause|key|cell|FAIL|PASS)' \
		test/emu/sccu_nocell_test.py --no-build --sim pin
	# what ends that sleep, a few seconds into a rest: charger, USB, SIM, call, manual search, GSM off
	# and on, the clock set back, a Bluetooth link, a tone that plays on through a search, the alarm
	local -a events=()
	if [ -z "${BTVIRT:-}" ] && [ -n "${bt_why:-}" ]; then
		BT_SKIPPED+=(sccu-nocell-events/bluetooth)
		events=(--without-bluetooth)
	fi
	emu_test sccu-nocell-events 'el71 s75 e71' '^(event|sound|FAIL|PASS)' \
		test/emu/sccu_nocell_events_test.py --no-build "${events[@]}"
	# doc/power-wakeups.md: an idle, camped phone's timer wake-ups per owner over 60 s, screen on
	# and off; only the stock's periodic work (the watchdog's check, the battery reading)
	emu_test wakeups 'el71 s75 s68 c81' '^(on|off|FAIL|PASS)' test/emu/wakeups_test.py --no-build --strict
	# files: test/emu/files.walk against test/emu/<board>/goldens/files-*.png (copy, move,
	# delete, rename, new folder, Unicode names, the card pulled mid-copy), /data checked with
	# "fw89 card tree", the card image on the host and with fsck.vfat -n
	emu_test files 'el71 s75' '^(files_test|FAIL|PASS)' test/emu/files_test.py --no-build
	# Install for .jar files in Files: test/emu/files-install.walk with FW89's own MIDlets, onto the card
	# and the phone, a new version with its saved data, the card pulled mid-copy
	emu_test files-install 'el71 s75' '^(files_install_test|FAIL|PASS)' test/emu/files_install_test.py --no-build
	# The idle screen asks for the card's free space while the scan for Java programs holds the card's
	# volume and a thread at a copy's priority keeps the CPU (os/nuttx/patches/0043)
	emu_test card-wait 'el71 s75' '^(wait|FAIL|PASS)' test/emu/card_wait_test.py --no-build
	# Files' drives installed over the stock FFS: Cache and Config next to Phone and the card, and
	# Config read-only on a damaged FFS_2 (test/emu/files-drives*.walk)
	emu_test files-drives 'el71' '^(files_drives_test|FAIL|PASS)' test/emu/files_drives_test.py --no-build
	emu_test files-panels 'el71 s75 s68' '^(files_drives_test|FAIL|PASS)' test/emu/files_drives_test.py --no-build --panels-only
	# D76 pictures: test/emu/pictures.walk against test/emu/<board>/goldens/pictures-*.png, the
	# viewer opened from Files on a card, by extension and by the first bytes; Camera/'s photos
	# (a Siemens camera's layout, Exif orientation, 12 MP baseline, progressive, the preview of a
	# progressive one too large) with their decode times and peak heap
	emu_test pictures 'el71 s75' '^(pictures_test|FAIL|PASS)' test/emu/pictures_test.py --no-build
	# D79 viewer: test/emu/viewer.walk against test/emu/el71/goldens/viewer-*.png, opened from
	# Files on a card: a 6 MiB log paged and jumped to its end, Windows-1251 found by itself, a
	# binary file in hex rows, Files' Open as hex; the layouts' times on the phone's clock
	emu_test viewer el71 '^(viewer_test|FAIL|PASS)' test/emu/viewer_test.py --no-build
	# D77 video: the player on a card's clips, the sound in the WAV capture: the A/V offset within
	# 100 ms, beeps 1000 ms apart, pause, seek, the end, frames dropped on a heavy clip while its
	# tone plays without a gap; 640 x 480 and 1024 x 576 H.264 clips open and play, a
	# 1920 x 1080 one is refused (the memory estimate); the technical overlay (*) in the view
	# and in full screen
	emu_test video 'el71 s75' '^(heap|sync|pause|seek|drops|large|wide|huge|overlay|audio|FAIL|PASS)' \
		test/emu/video_test.py --no-build
	# Video audio with the default DSP interpolation and forced AAC decoder.
	emu_test dsp-bench 'el71 s75' '^(FAIL|PASS)' test/emu/dsp_bench_test.py --no-build
	emu_test video-fir 'el71 s75' '^(aac|fir|FAIL|PASS)' test/emu/video_test.py --no-build --only fir
	emu_test video-modes 'el71 s75' '^(mode|FAIL|PASS)' test/emu/video_test.py --no-build --only modes
	emu_test video-aac 'el71 s75' '^(aac|FAIL|PASS)' test/emu/video_test.py --no-build --only aac
	# The same with the display-path prototype "yuv" on (doc/display-path.md): pictures
	# nothing covers go to the panel as VUY words converted by the DIF; it must have engaged
	emu_test video-yuv 'el71 s75' \
		'^(heap|sync|pause|seek|drops|large|wide|huge|overlay|audio|yuv|FAIL|PASS)' \
		test/emu/video_test.py --no-build --yuv
	# RAM boot: the bare and fw89 payloads through the bsp's boot.sh in serial-boot mode;
	# display, keys, power-info, a quiet tone, a file written, renamed and deleted on the card,
	# stock PMIC writes only, flash-refuse, and the flash changed only in the stock FFS volumes
	# (bare: byte-identical); on a nearly full FFS_0: the start, MIDP on /rom, a stock MIDlet,
	# /data filled until ENOSPC and its space back once removed, every thread's stack.
	# the fw89 payload with an MMC card (the owner's S75 RS-MMC step), on the stock FFS as it is.
	# Where FFS_0 isn't filled (the S68, --stock-data), --ballast: before fill, big and push the
	# phone's files stay and 64 KiB files are added on the host until 300 KiB are free, so the
	# phone writes about that much and sieffs's reserve, not the 10-14 MB the volumes have free
	# (S75 ramboot-mmc:push 614 s against 2171 s; doc/ramboot.md "Ballast")
	emu_test paging 'el71 s75 s68 c81' '^(paging|FAIL|PASS)' \
		test/emu/paging_test.py --no-build
	emu_test --parts 'bare main fill big push' ramboot 'el71 s75 s68' \
		'^(==|pmic|tone|card|player|midlet|full|flash|stacks|FAIL|PASS)' \
		test/emu/ramboot_test.py --no-build --ballast 300
	emu_test --parts 'main fill big push' ramboot-mmc 'el71 s75' '^(==|pmic|card|flash|FAIL|PASS)' \
		test/emu/ramboot_test.py --no-build --payload fw89 --card mmc --stock-data --ballast 300
	# The image check (doc/ramboot.md "Image check"): the page CRCs at start, a good payload, a
	# page zeroed, a page swapped for another and a write between the two checks, each reported
	emu_test --parts 'good zeros copy dma' imgcheck 'el71 s75 s68 c81' \
		'^((el71|s75|s68|c81) cable|zeros|copy|dma|FAIL|PASS)' \
		test/emu/imgcheck_test.py --no-build
	# D38: what a RAM boot writes to /data (files, a directory, a rename, a
	# delete, a full disk, a power cut mid-write), the stock firmware finds over OBEX
	# (node-sie-ffs's harness; 77 is its skip without it). --ballast: room for the files and
	# about 400 KiB more for the full disk.
	emu_test ramboot-stock "$MAIN_BOARDS" '^(full|power cut|after the cut|stock|SKIP|FAIL|PASS)' \
		test/emu/ramboot_stock_test.py --no-build --ballast 2048
	emu_test vibration 'el71 e71 s75 s68 c81 s66' '^(vibra:|PASS|FAIL)' test/emu/vibration_test.py --no-build
	# powerd: the gauge for the emulated voltage, backlight timeout and keypad lock on the PMIC
	# trace, settings kept, faked charger, low and empty battery to the switch-off, charge-only mode
	# and switching on with END (screenshots in tmp/powerd-shots); the light registers after a
	# screen off and a key, and backlight writes under a thread above powerd
	emu_test powerd 'el71 e71 s75 s68 c81' \
		'^(start|gauge|status|sleep|wake|stress|after reset|low|empty|charge|FAIL|PASS)' \
		test/emu/powerd_test.py --no-build
	# The slider: the keypad lock, the idle screen, the display's and the keypad's light
	emu_test slider 'el71' '^(idle|keys|dark|hash|always|never|FAIL|PASS)' \
		test/emu/slider_test.py --no-build
	# Charging (doc/powerd.md, D98): CHARGE_CONTROL and GPIO 44 per path against the stocks'
	# documented writes on every phone, a pause, a fault, USB refused, the diagnostics view
	# (screenshots in tmp/charge-shots)
	emu_test charge 'el71 e71 s75 s68 c81' \
		'^(plug|pulsed|stepped|hot|cool|overvoltage|usb|diag|refused|charge-only|FAIL|PASS)' \
		test/emu/charge_test.py --no-build
	# The start's readings and the supply's settle time (doc/powerd.md): a low first reading
	# raises no alert, a charger that holds for milliseconds isn't reported
	emu_test gauge-start 'el71' '^(first|start|blip|held|low|FAIL|PASS)' \
		test/emu/gauge_start.py --no-build
	# D141: the level follows a discharge driven through QOM (a load in the start's learning, a
	# lit fall, a rest) and agrees within 10 points with the next start after "fw89 restart"
	emu_test gauge-follow 'el71 s75 s68 c81' '^(load|fall|dark|session|next start|agree|FAIL|PASS)' \
		test/emu/gauge_follow_test.py --no-build
	# Virtual BR/EDR network requires a native emulator with --bt-socket and BlueZ btvirt.
	if bt_opted bluetooth-local bluetooth-reverse; then
		for mode in local reverse; do
			emu_test "bluetooth-$mode" el71 "^(bluetooth:|PASS|FAIL)" test/emu/bluetooth_files_test.py --no-build --network "$mode"
		done
	fi
	# The SSH server's package: missing, installed, both logins, removed and replaced (doc/pan-ssh.md)
	if bt_opted bluetooth-package; then
		emu_test bluetooth-package 'el71 s75' "^(bluetooth:|PASS|FAIL)" test/emu/bluetooth_files_test.py --no-build --network package
	fi
	if bt_opted bluetooth-fast; then
		emu_test bluetooth-fast el71 "^(bluetooth:|PASS|FAIL)" test/emu/bluetooth_files_test.py --no-build --baud 3250000
	fi
	for mode in sbc aac headphones-sbc headphones-aac; do
		if bt_opted "bluetooth-$mode"; then
			emu_test "bluetooth-$mode" el71 "^(bluetooth:|PASS|FAIL)" test/emu/bluetooth_files_test.py --no-build --audio "$mode"
		fi
	done
	if bt_opted bluetooth-speaker; then
		emu_test bluetooth-speaker 'el71 s75' '^(bluetooth:|PASS|FAIL)' test/emu/bluetooth_files_test.py --no-build --audio speaker
	fi
	if bt_opted bluetooth-midi; then
		emu_test bluetooth-midi el71 '^(bluetooth:|PASS|FAIL)' test/emu/bluetooth_files_test.py --no-build --audio headphones-sbc --midi
	fi
	# The same for a headset whose radio stands still for 150 ms every 5 s.
	for mode in sbc aac; do
		if bt_opted "playback-$mode"; then
			emu_test "playback-$mode" el71 '^(mp3|air|FAIL|playback)' \
				test/emu/playback_test.py --no-build --output "$mode" --kinds mp3 --loads keys,hold --seconds 40
		fi
		if bt_opted "playback-filters-$mode"; then
			emu_test "playback-filters-$mode" el71 '^(amr|awb|wav|  DSP|air|FAIL|playback)' \
				test/emu/playback_test.py --no-build --output "$mode" --kinds amr,awb,wav \
				--loads quiet --seconds 10 --check-filters --air 0,5
		fi
	done
	# A tone while the GPRS attach takes the DSP and the song goes on through the ARM: no click, no
	# sample lost or played twice.
	if bt_opted playback-handover; then
		emu_test playback-handover 'el71 s75' '^(mp3|aac|air|FAIL|playback)' \
			test/emu/playback_test.py --no-build --output sbc --kinds mp3,aac --handover --gsm on \
			--seconds 30 --air 0,0
	fi
	# Standing still for 3 s while flash is written: whole again within 1.5 s.
	if bt_opted playback-stop; then
		emu_test playback-stop el71 '^(mp3|air|FAIL|playback)' \
			test/emu/playback_test.py --no-build --output aac --kinds mp3 --loads data --seconds 60 --air 3000,15
	fi
	for mode in reconnect readonly gamepad incoming inbox restart; do
		if bt_opted "bluetooth-$mode"; then
			emu_test "bluetooth-$mode" el71 "^(bluetooth:|PASS|FAIL)" test/emu/bluetooth_files_test.py --no-build "--$mode"
		fi
	done
	# What the user sees of files that arrive: doc/ui/README.md, "Receiving files"
	if bt_opted bluetooth-receive; then
		emu_test bluetooth-receive 'el71 s75' '^(bluetooth:|PASS|FAIL)' test/emu/bt_receive_test.py --no-build
	fi
	if bt_opted bluetooth-files; then
		emu_test bluetooth-files el71 "^(bluetooth:|PASS|FAIL)" test/emu/bluetooth_files_test.py --no-build
	fi
	if bt_opted bluetooth-speed; then
		emu_test bluetooth-speed "el71 e71 s75 s68 c81" "^(bluetooth:|PASS|FAIL)" test/emu/bluetooth_speed_test.py --no-build
	fi
	# doc/hw/bluetooth.md, "Controller sleep": the SCCU sleep with Bluetooth on, a page that wakes the phone
	if bt_opted bluetooth-sleep; then
		emu_test bluetooth-sleep 'el71 s75 s68 c81' '^(off|on|page|again|FAIL|PASS)' test/emu/bt_sleep_test.py --no-build
	fi
	# doc/audiod.md, "A sink that comes back": the music goes on after a codec change, and only then
	if bt_opted bluetooth-codec; then
		emu_test bluetooth-codec s75 '^(bluetooth:|PASS|FAIL)' test/emu/bt_codec_switch_test.py --no-build
	fi
	if bt_opted bluetooth; then
		emu_test bluetooth el71 '^(bluetooth:|PASS|FAIL)' test/emu/bluetooth_test.py --no-build
	fi
	# Settings and About: test/ui/settings.walk against the settings-* goldens, every setting
	# changed by keys and kept over a restart (fw89 sys), brightness on the PMIC trace, volume in the
	# WAV, language in a screenshot, fw89 sys reset
	emu_test settings 'el71 s75 s68 c81' \
		'^(defaults|changed|after restart|brightness|reset|volume|default volume|FAIL|PASS)' \
		test/emu/settings_test.py --no-build
	# contacts typed in and opened from the card, kept over a restart, the name on a call; 1000 of them
	emu_test contacts 'el71 s75' '^(contacts_test|FAIL|PASS)' test/emu/contacts_test.py --no-build
	# the main menu and speed dial with apps, a Java program and settings pages, kept over a restart
	emu_test menu 'el71 s75' '^(menu_test|FAIL|PASS)' test/emu/menu_test.py --no-build
	# D148: a .7cscheme file opened from the card in Files, installed, kept over a restart, reset
	emu_test themes 'el71 s75' '^(themes_test|FAIL|PASS)' test/emu/themes_test.py --no-build
	emu_test icons 'el71 s75' '^(themes_test|FAIL|PASS)' test/emu/themes_test.py --icons --no-build
	emu_test fonts 'el71 s75' '^(themes_test|FAIL|PASS)' test/emu/themes_test.py --fonts --no-build
	# D103: with key clicks on, every key press writes the stock's click to the PMIC's key-click
	# generator (44 = 62, 46 = 67, 42 with bit 3), in the PMIC trace
	emu_test key-click 'el71 s75 c81' '^(clicks|FAIL|PASS)' test/emu/key_click_test.py --no-build
	# D105: the stock's SRT tones through audiod: the PMIC writes in the stock's order and at the
	# stock's note lengths (doc/hw/srt.md), from the tone table the image takes from the base
	emu_test srt el71 '^(srt|FAIL|PASS)' test/emu/srt_test.py --no-build
	# Settings > Storage > Erase drives on the image installed as the flasher kit does: the
	# stock FFS, then one FW89 volume, each erased and mounted after a restart (waits and key
	# pauses in the phone's time)
	emu_test --parts 'erase resize stock' erase-drives 'el71 s75 s68 c81' '^(stock|packages|cancel|erase|again|resize|sizes|FAIL|PASS)' \
		test/emu/erase_drives_test.py --no-build
	emu_test --parts 'erase resize stock' erase-drives-spansion 's75 c81' '^(stock|packages|cancel|erase|again|resize|sizes|protection|FAIL|PASS)' \
		test/emu/erase_drives_test.py --no-build --spansion
	emu_test --parts 'erase resize stock' erase-drives-pair s68 '^(stock|packages|cancel|erase|again|resize|sizes|FAIL|PASS)' \
		test/emu/erase_drives_test.py --no-build --intel-pair
	# D125: the stock /cache's format cut: the question once the UI is up (golden), Not now, the
	# Settings > Storage row asking again, Format (golden), and /cache formatted after a reset
	emu_test --alone cut-format 'el71 s75' '^(found|again|FAIL|PASS)' \
		test/emu/cut_format_test.py --no-build
	# Cursor moves in a Files folder of 200 entries on the card, image: pixels and time per
	# move from the image's ui-stats lines (the S66's is sgold-files-bench)
	emu_test files-bench 'el71 s75' '^(bench|skipped|PASS|FAIL)' test/emu/files_bench.py --no-build
	# The IMEI from the OTP (doc/hw/imei.md) against the test IMEI the emulator was given, and
	# *#06# opening About; the S75 also with its Spansion die; then from the EEPROM, OTP blank
	emu_test imei 'el71 s75 s68 c81' '^(otp|spansion|eeprom|FAIL|PASS)' test/emu/imei_test.py --no-build
	# D84: the S75 and S68 image finds its phone at start (the S75 with both its flash models),
	# and stops on the EL71, which isn't in it
	emu_test dyb 's75 c81' '^(FAIL|PASS)' test/emu/dyb_test.py --no-build
	emu_test board-detect 's75 s68 c81' '^(image|s75|s68|c81|el71|FAIL|PASS)' \
		test/emu/board_detect_test.py --no-build
	# A keyless cable loader reaches a phone with FW89 installed: the service hook's header
	# (platform/power/bootsvc.c); without it the loader is locked out (doc/hw/uart-boot.md)
	emu_test bootsvc 'el71 e71 s75 s68 c81' '^(cable|flash|control|FAIL|PASS)' \
		test/emu/bootsvc_test.py --no-build
	# GSM sync: power scan, FCCH and SCH of the emulator's cell (BSIC, frame number); a HAL-test
	# suite that builds its own image, named after the instance
	emu_test gsm-sync 'el71 e71 s75 s68' '^(PASS|FAIL|[a-z0-9]+: BSIC)' third_party/siegsm/test/emu/gsm-sync/run.py
	# GSM layer 1 (third_party/siegsm/platform/gsm-l1): the cell, BCCH/CCCH, RACH and the assignment, the SDCCH/4
	# with SABM and UA; a HAL-test suite that builds its own image, named after the instance
	emu_test gsm-l1 'el71 e71 s75 s68' '^(PASS|FAIL|(el71|e71|s75|s68): (FBSB|RACH|SDCCH))' third_party/siegsm/test/emu/gsm-l1/run.py
	# Paired GSMTAP and RF captures at cold, nominal and hot board temperatures through DISC.
	emu_test gsm-rf 'el71 s68' '^(PASS|FAIL|DIFF|(el71|s68): skipped)' test/emu/gsm_rf_test.py --no-build
	emu_test gsm-rf-900 's75 c81 s68' '^(PASS|FAIL|DIFF|(s75|c81|s68): skipped)' test/emu/gsm_rf_test.py --no-build --arfcn 30
	# G6 transmit power: the stock (the base flash) and the image to their first uplink
	# burst on the built-in cell, DCS 512 and GSM 900 30: the RF init telegrams, the burst's R1, R3
	# and R4 with their times, and the ramp RAM must be the stock's (all read from both traces), with
	# the board temperature's input at the emulator's 9300 Ohm (about 22 C); then the
	# image alone at about 22 and 63 C: the report's temperature and state 1 and 2
	emu_test tx-power 'el71 e71 s75 c81 s68' '^(PASS|FAIL|(el71|e71|s75|c81|s68): skipped)' test/emu/tx_power_test.py --no-build \
		--arfcn 512 --arfcn 30
	# The AFC start value (doc/hw/gsm-l1-rf.md facts 27-34): the stock and the image with
	# the temperature sensor's input at 9300, 3000 and 20000 Ohm; FW89's first AFCVAL with ENAFC
	# must be the stock's (both from the traces) and the report must call it the model's
	emu_test afc 'el71 s75' '^(PASS|FAIL|(el71|s75): skipped)' third_party/siegsm/test/emu/afc_test.py --no-build
	emu_test market 'el71 s75' '^(PASS|FAIL|SKIP)' test/emu/market_test.py --no-build
	# An approved update whose apps are missing after the restart: the Store opens by itself once
	# there is a connection, not before, and fetches what is missing
	emu_test apps-after-update 'el71 s75' '^(PASS|FAIL|SKIP)' test/emu/apps_after_update_test.py --no-build
	emu_test market-update 'el71 s75 s66 sl65' '^(PASS|FAIL|SKIP)' test/emu/market_update_test.py --no-build
	emu_test market-broken 'el71 s66' '^(PASS|FAIL|SKIP)' test/emu/market_update_test.py --no-build --broken
	emu_test market-cut 'el71' '^(PASS|FAIL|SKIP)' test/emu/market_update_test.py --no-build --cut
	# The Updates screens, the channel kept and one app updated from the testing channel
	emu_test updates 'el71 s75 s66 sl65' '^(PASS|FAIL|SKIP)' test/emu/updates_test.py --no-build
	# The kit's one file of every default package, installed by a phone without any, telephony on, and
	# again over them: all are installed and none lacks memory
	emu_test apps-file 'el71 s75' '^(ok|FAIL|PASS)' test/emu/apps_file_test.py --no-build
	# Agave, the web browser (doc/browser.md): the menu opens it, the phone's test page over HTTP and
	# TLS is painted, also with music playing; Settings uninstalls it, the menu says so, Files
	# installs it again
	emu_test agave 'el71 s75' '^(ok|FAIL|PASS|SKIP|skipped)' test/emu/agave_test.py --no-build
	# A call's outputs, moves, levels and mute without a network, each PMIC write and DSP command
	# against the stock script's (doc/audiod.md "Calls")
	emu_test call-route 'el71 s75 s68 c81' '^(ok|FAIL|PASS|SKIP)' test/emu/call_route_test.py --no-build
	# telephony (services/telephony, D64, D66; 77 is its skip without the Osmocom sources): the
	# image registers on the built-in cell and unlocks the SIM with its PIN; then one boot
	# with the location update and the SIM's number, the GPRS attach and PDP context (the packet
	# channel, third_party/siegsm/platform/gsm-l1 l1_pdch.c), a page by address over GPRS, a call dialled to its
	# dedicated channel, the page again, About. Its host server listens on 18099 (EL71), 18098 (S75),
	# 18097 (S68), 18096 (E71) and 18095 (C81).
	# A boot whose start refuses to transmit (D38) is checked receive only: camped, the
	# SIM read, the refusal once, no uplink burst, no registration, About.
	emu_test telephony 'el71 e71 s75 s68 c81' '^(PASS|FAIL|SKIP|(el71|e71|s75|s68|c81): |skipped)' third_party/siegsm/test/emu/telephony.py --no-build
	# The heap used up during the GPRS attach: the stack lives on its reserve and attaches once
	# memory is back (doc/gsm.md, "When memory runs out").
	emu_test telephony-oom 'el71' '^(PASS|FAIL|SKIP|el71: |skipped)' third_party/siegsm/test/emu/telephony_oom.py --no-build
	emu_test sim-menu 'el71 e71 s75 s68 c81' '^(PASS|FAIL)' test/emu/sim_menu_test.py --no-build
	emu_test sim-puk 'el71 s75' '^(PASS|FAIL)' test/emu/sim_puk_test.py --no-build
	emu_test sim-info 'el71 s75' '^(PASS|FAIL)' test/emu/sim_info_test.py --no-build
	emu_test sim-code 'el71 s75' '^(PASS|FAIL)' test/emu/sim_code_test.py --no-build
	emu_test sim-fixed 'el71 s75' '^(PASS|FAIL)' test/emu/sim_fixed_test.py --no-build
	emu_test network-choice 'el71 s75' '^(PASS|FAIL)' test/emu/network_choice_test.py --no-build
	emu_test sim-sms 'el71 e71 s75' '^(PASS|FAIL)' test/emu/sim_sms_test.py --no-build
	emu_test sim-sms-copy 'el71 s75' '^(PASS|FAIL)' test/emu/sim_sms_test.py --no-build --copy
	emu_test sim-sms-multipart 'el71 s75' '^(PASS|FAIL)' test/emu/sim_sms_test.py --no-build --multipart
	# HTTPS over GPRS: Agave loads https://example.com/ over the telephony app's TUN
	# (os/nuttx/siegsm/osmo_tun.c). The loopback pages are the row above.
	emu_test gprs-ip 'el71' '^(ok|FAIL|PASS|SKIP|skipped)' test/emu/agave_test.py --no-build --gprs --name gprs-ip
	# The traffic channel (third_party/siegsm/platform/gsm-l1 l1_tch.c): the Osmocom network assigns a TCH/F and the
	# image establishes it (ASSIGNMENT COMPLETE on FACCH, the SACCH both ways) and is released. The
	# network's ports are fixed: alone, after the others.
	gsmnet_test gsmnet-call 'el71 e71 s68' '^(PASS|FAIL|SKIP|el71: |e71: |s68: |gsmnet: |skipped)' \
		third_party/siegsm/test/emu/gsmnet_call.py --no-build
	# One phone's time, calls and messages both ways, GSM off and on, switch-off
	gsmnet_test gsmnet-phone 'el71 e71 s75 c81 s68' '^(PASS|FAIL|SKIP|(el71|e71|s75|c81|s68) |skipped)' \
		test/emu/gsmnet_phone.py --no-build
	# A cell with a separate SDCCH/8 on TN1, as in the E71 field log.
	gsmnet_test gsmnet-sdcch8 'e71' '^(PASS|FAIL|SKIP|e71 |skipped)' test/emu/gsmnet_phone.py --no-build --sdcch8
	# The cell monitor (apps/cellmon, doc/gsm-cell-monitor.md): the Osmocom network with two cells; the
	# console's "fw89 cellmon" must name the serving cell (ARFCN 512, BSIC, PLMN, LAC, CI, a receive
	# level) and the second cell as a neighbour. The network's ports are fixed: alone.
	gsmnet_test cellmon 'el71 s75' '^(PASS|FAIL|SKIP|(el71|s75): |cellmon: |gsmnet: |skipped)' \
		test/emu/cellmon_test.py --no-build
	# Native web fork and local relay, enabled with FW89_GSM_RELAY (doc/testing.md).
	gsmnet_test gsm-relay 'el71 s75' '^(PASS|FAIL|SKIP|el71|s75|skipped)' \
		test/emu/gsm_relay_test.py --no-build
	# The board named first in each run pairs with the S75. Both take both roles.
	if [[ " $EMU_BOARDS " == *" s75 "* ]]; then
		gsmnet_test gsmnet-pair 'el71 s68' '^(PASS|FAIL|SKIP|el71|s68|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_pair.py --no-build --dtmf reject
		gsmnet_test gsmnet-services 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_services.py --no-build
		gsmnet_test gsmnet-waiting 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_services.py --no-build --waiting
		gsmnet_test gsmnet-conference 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_services.py --no-build --conference
		gsmnet_test gsmnet-release 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_release.py --no-build
		gsmnet_test gsmnet-detach 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_detach.py --no-build
		gsmnet_test gsmnet-sms 'el71 s68' '^(PASS|FAIL|SKIP|el71|s68|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_sms.py --no-build
		gsmnet_test gsmnet-cbch-loaded-tn1 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 1 --loaded
		gsmnet_test gsmnet-cbch-loaded-tn2 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 2 --loaded
		gsmnet_test gsmnet-cbch-loaded-tn3 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 3 --loaded
		gsmnet_test gsmnet-cbch-unreserved 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 --unreserved
		gsmnet_test gsmnet-cbch-unreserved-tn2 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 2 --unreserved
		gsmnet_test gsmnet-cbch-unreserved-tn3 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 3 --unreserved
		gsmnet_test gsmnet-cbch-multipage 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --multipage
		gsmnet_test gsmnet-cbch 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build
		gsmnet_test gsmnet-cbch8 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8
		gsmnet_test gsmnet-cbch8-tn3 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --sdcch8 3
		gsmnet_test gsmnet-reassign 'el71 s68' '^(PASS|FAIL|SKIP|el71|s68|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_reassign.py --no-build
		gsmnet_test gsmnet-hr 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_pair.py --no-build --codecs hr --trace-meas
		gsmnet_test gsmnet-hr1 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_pair.py --no-build --codecs hr --trace-meas --hr-subslot 1
		gsmnet_test gsmnet-sms-incall 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_sms.py --no-build --in-call --trace-meas
		gsmnet_test gsmnet-access 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_access.py --no-build
		gsmnet_test gsmnet-pacch-el71 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_access.py --no-build --page el71
		gsmnet_test gsmnet-pacch-s75 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_access.py --no-build --page s75
		gsmnet_test gsmnet-one-phase 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_access.py --no-build --one-phase
		gsmnet_test gsmnet-sms-report 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_sms.py --no-build --report
		gsmnet_test gsmnet-sms-named 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_sms.py --no-build --named
		gsmnet_test gsmnet-sms-multipart 'el71' '^(PASS|FAIL|SKIP|el71|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_sms.py --no-build --multipart
		# Authentication and ciphering (third_party/siegsm/src/l1.c L1CTL_CRYPTO_REQ, the CIPH_KEY
		# command): on an A5/1 network both phones authenticate, register and attach to GPRS.
		# Check PDP activation, EFR calls in both directions and the TPU deadlines on each board.
		gsmnet_test gsmnet-cipher 'el71 e71 c81 s68' '^(PASS|FAIL|SKIP|el71|e71|c81|s68|s75|gsmnet: |skipped)' \
			third_party/siegsm/test/emu/gsmnet_cipher.py --no-build --packet --calls --codecs efr,fr
	fi
}

# What the emulator tests share, built before they run, at the same time (for the boards in
# $EMU_BOARDS): prepare WHAT COMMAND... logs to build/check-emu-prepare-WHAT.log. The images of
# the build tier are skipped when that tier built them in this run (tier_emu fails for those it
# failed to build); a build tier that was skipped built none.
emu_prepare() {
	local board build=${RESULT[build]:-SKIP} queued
	[ "$build" != SKIP ] || mark_sources
	if opted uart-probe; then
		prepare uart-probe sh tools/uart_probe/build.sh
	fi
	if [[ " $BOARDS " == *" s66 "* ]] && needed sgold-bare; then
		prepare sgold-cable env FW89_BARE_HEARTBEATS=0 os/bare/build.sh --ram s66
	fi
	queued=${#Q_LABEL[@]}
	for board in $EMU_BOARDS; do
		if [ "$build" = SKIP ]; then
			queue_images "$board" emu-prepare
		fi
	done
	# The image of sgold-bare on the other phones, when the S66's own (queue_images) aren't built.
	if [[ $build = SKIP && " $BOARDS " == *" s66 "* && " $EMU_BOARDS " != *" s66 "* ]] &&
		needed sgold-bare; then
		prepare "s66 bare" os/bare/build.sh 132x176-bare
	fi
	IMAGES_USED=1
	if [ "$build" = SKIP ] && ((${#Q_LABEL[@]} == queued)); then
		IMAGES_USED=0 # the tests build what they run
	fi
	needed mp3-model && prepare mp3-model python3 test/emu/mp3_dsp_test.py --prepare
	needed host-tools && prepare host-tools sh -c 'cmake -S test/host -B build/host >/dev/null &&
		cmake --build build/host --target audiod_render amrtool pcmdec'
	# mksieffs, and each board's empty /data (tools/fw89.py empty_data_image): a test's flash
	# carries it unless the test asks for an erased region (--blank-data), so that its first boot
	# mounts instead of formatting.
	# The host tools the tests build on first use (tools/hosttool.py), once before they start.
	needed mksieffs && prepare mksieffs python3 -c 'import sys; sys.path[:0] = ["tools", "tools/appstore"]
import fw89, appstore, eeprom
fw89.build_mksieffs(); appstore.storetool(); eeprom.tool()
for board in sys.argv[1:]:
    fw89.log(str(fw89.empty_data_image(board)))' $(for board in $EMU_BOARDS; do
		sgold_board "$board" || echo "$board"; done)
	# boot.sh installs the bsp's node_modules on its first run.
	needed bsp-boot && prepare bsp-boot third_party/bsp/boot.sh --help
	needed card-image && prepare card-image python3 test/fixtures/card/gen.py image build/check-card.img
	return 0
}

# When the images' build started: changed_sources lists the files they are made of that changed
# since (up to five), which the images may lack.
BUILD_MARK=build/check-build-start
mark_sources() {
	mkdir -p build
	: >"$BUILD_MARK"
}

changed_sources() {
	local dir
	local -a dirs=()
	for dir in CMakeLists.txt apps assets boards cmake doc/ui dsp hal lib os platform sdk services third_party \
		tools ui; do
		[ ! -e "$dir" ] || dirs+=("$dir")
	done
	((${#dirs[@]})) || return 0
	find "${dirs[@]}" \( -name .git -o -name node_modules -o -name __pycache__ -o -name build \
		-o -name test -o -name tests -o -path tools/emu -o -path tools/re/ghidra \) -prune \
		-o -type f ! -name '*.md' -newer "$BUILD_MARK" -print | sort | head -n 5
}

# What the build tier and emu_prepare make, and the emulator tests that need it: '*' every test,
# '!' every test but those listed (they build their own images). Without CHECK_TESTS everything
# is made.
declare -A NEEDED_BY=(
	[sgold-full]='sgold-full sgold-recorder disk-fill sgold-light sgold-light-s65 sgold-charge sgold-charge-s65 sgold-charge-cx70 sgold-charge-sl65 sgold-charge-sk65 sgold-charge-cx65 sgold-charge-m65 sgold-charge-c65 sgold-charge-sp65 sgold-charge-c6v sgold-charge-c72 sgold-charge-c75 sgold-charge-cf75 sgold-charge-cx75 sgold-charge-m75 sgold-charge-me75 sgold-battery sgold-battery-s65 sgold-battery-cx70 sgold-battery-sl65 sgold-battery-sk65 sgold-battery-cx65 sgold-battery-m65 sgold-battery-c65 sgold-battery-sp65 sgold-battery-c6v sgold-battery-c72 sgold-battery-c75 sgold-battery-cf75 sgold-battery-cx75 sgold-battery-m75 sgold-battery-me75 sgold-files sgold-files-bench sgold-rtc sgold-audio sgold-audio-c65 sgold-audio-unknown sgold-storage sgold-format sgold-format-unread sgold-cut-format sgold-cut sgold-bootsvc sgold-boards sgold-noffs sgold-java-midi sgold-cpu-star sgold-click-off sgold-logs sgold-reemit obex-speed sgold-start sgold-rf-s65 sgold-rf-cx70 sgold-rf-c75 sgold-rf-s66-850 adb adb-update adb-update-stdin sgold-camera-gsm sgold-gsmnet-phone sgold-gsmnet-bluetooth-s66 sgold-gsmnet-bluetooth-s65 sgold-gsmnet-bluetooth-sp65 sgold-gsmnet-bluetooth-cx75 sgold-gsmnet-bluetooth-m75 sgold-gsmnet-bluetooth-sk65 sgold-sim-menu sgold-sim-puk sgold-sim-code sgold-sim-fixed sgold-sim-info sgold-sim-sms sgold-sim-sms-copy vibration sgold-restart sgold-restart-s65 sgold-restart-cx70 sgold-restart-sp65 sgold-restart-sl65 sgold-restart-sk65 sgold-restart-cx65 sgold-restart-m65 sgold-restart-c65 sgold-restart-c6v sgold-restart-c72 sgold-restart-c75 sgold-restart-cf75 sgold-restart-cx75 sgold-restart-m75 sgold-restart-me75 sgold-mic sgold-mic-c65 sgold-mic-c6v sgold-mic-cx75 sgold-hang sgold-hang-c65 sgold-hang-c6v sgold-hang-cx75 phone-smoke sgold-disk sgold-panels sgold-update-disk-c75 sgold-console sgold-console-cx70 sgold-update-data sgold-update-disk sgold-update-refused sgold-update-c75 sgold-update-cx75 sgold-update-refused-c75 sgold-update-cut sgold-update-cut-c75 sgold-accessory sgold-accessory-s65 sgold-accessory-cx70 sgold-accessory-sp65 sgold-accessory-sl65 sgold-accessory-sk65 sgold-accessory-cx65 sgold-accessory-m65 sgold-accessory-c65 sgold-accessory-c6v sgold-accessory-c72 sgold-accessory-c75 sgold-accessory-cf75 sgold-accessory-cx75 sgold-accessory-m75 sgold-accessory-me75 sgold-call sgold-call-s65 sgold-call-c75 sgold-call-cx75 sgold-gsmnet-call sgold-gsmnet-call-c75 sgold-gsmnet-sms sgold-gsmnet-tones sgold-gsmnet-time sgold-gprs sgold-gsmnet-rf sgold-gsmnet-rf-c75 keys sgold-start-modes sgold-start-modes-s65 sgold-start-modes-cx70 sgold-start-modes-sp65 sgold-start-modes-sl65 sgold-start-modes-sk65 sgold-start-modes-cx65 sgold-start-modes-m65 sgold-start-modes-c65 sgold-start-modes-c6v sgold-start-modes-c72 sgold-start-modes-c75 sgold-start-modes-cf75 sgold-start-modes-cx75 sgold-start-modes-m75 sgold-start-modes-me75 sgold-panel-rest sgold-tones sgold-tones-s65 sgold-tones-c65 sgold-tones-cx75 sgold-headset sgold-headset-mono sgold-headset-s65 sgold-headset-cx70 sgold-headset-sp65 sgold-headset-sl65 sgold-headset-sk65 sgold-headset-cx65 sgold-headset-m65 sgold-headset-c65 sgold-headset-c6v sgold-headset-c72 sgold-headset-c75 sgold-headset-cf75 sgold-headset-cx75 sgold-headset-m75 sgold-headset-me75 usb usb-serial usb-idle sgold-bluetooth-s66 sgold-bluetooth-s65 sgold-bluetooth-sp65 sgold-bluetooth-cx75 sgold-bluetooth-m75 sgold-bluetooth-sk65 sgold-bluetooth-local sgold-bluetooth-reverse sgold-bluetooth-incoming-connect sgold-bluetooth-incoming-direct sgold-bluetooth-reconnect sgold-bluetooth-readonly sgold-bluetooth-gamepad sgold-bluetooth-restart sgold-bluetooth-files sgold-bluetooth-sbc sgold-bluetooth-aac sgold-bluetooth-headphones-sbc sgold-bluetooth-headphones-aac sgold-bluetooth-pan sgold-card sgold-flash sgold-playback-nor nor-program nor-program-spansion nor-program-call sgold-update-card sgold-update-card-cx75 sgold-update-cf75 sgold-update-sk65 usb-idle-s65 usb-idle-cx70 usb-idle-sp65 usb-idle-sl65 usb-idle-sk65 usb-idle-cx65 usb-idle-m65 usb-idle-c65 usb-idle-c6v usb-idle-c72 usb-idle-c75 usb-idle-cf75 usb-idle-cx75 usb-idle-m75 usb-idle-me75 sgold-sleep sgold-camera sgold-bluetooth-speaker sgold-agave sgold-bluetooth-package' [sgold-full-ram]='sgold-storage-ram sgold-audio-ram sgold-full-ram sgold-rtc-ram sgold-s65-card-ram' [sgold-shell]='sgold-shell sgold-r65 sgold-sirius sgold-sk65 sgold-package' [sgold-bare]='sgold-bare' [sgold-nsh]='sgold-nsh' [bare]='bare-hello' [nsh]='nuttx-nsh'
	[firmware]='! sgold-camera-gsm sgold-gsmnet-phone sgold-gsmnet-bluetooth-s66 sgold-gsmnet-bluetooth-s65 sgold-gsmnet-bluetooth-sp65 sgold-gsmnet-bluetooth-cx75 sgold-gsmnet-bluetooth-m75 sgold-gsmnet-bluetooth-sk65 sgold-sim-menu sgold-sim-puk sgold-sim-code sgold-sim-fixed sgold-sim-info sgold-sim-sms sgold-sim-sms-copy sgold-restart sgold-restart-s65 sgold-restart-cx70 sgold-restart-sp65 sgold-restart-sl65 sgold-restart-sk65 sgold-restart-cx65 sgold-restart-m65 sgold-restart-c65 sgold-restart-c6v sgold-restart-c72 sgold-restart-c75 sgold-restart-cf75 sgold-restart-cx75 sgold-restart-m75 sgold-restart-me75 uart-probe sgold-recorder sgold-mic sgold-mic-c65 sgold-mic-c6v sgold-mic-cx75 sgold-hang sgold-hang-c65 sgold-hang-c6v sgold-hang-cx75 sgold-disk sgold-panels sgold-update-disk-c75 sgold-console sgold-console-cx70 sgold-update-data sgold-update-disk sgold-update-refused sgold-update-c75 sgold-update-cx75 sgold-update-refused-c75 sgold-storage-ram sgold-logs sgold-reemit sgold-files-bench sgold-boards sgold-noffs sgold-bootsvc sgold-rtc sgold-rtc-ram sgold-format sgold-format-unread sgold-cut-format sgold-cut sgold-storage sgold-audio sgold-audio-c65 sgold-audio-unknown sgold-audio-ram sgold-full sgold-light sgold-light-s65 sgold-charge sgold-charge-s65 sgold-charge-cx70 sgold-charge-sl65 sgold-charge-sk65 sgold-charge-cx65 sgold-charge-m65 sgold-charge-c65 sgold-charge-sp65 sgold-charge-c6v sgold-charge-c72 sgold-charge-c75 sgold-charge-cf75 sgold-charge-cx75 sgold-charge-m75 sgold-charge-me75 sgold-files sgold-full-ram sgold-s65-card-ram sgold-java-midi sgold-cpu-star sgold-click-off sgold-shell sgold-r65 sgold-sirius sgold-sk65 sgold-package sgold-bare sgold-nsh bare-hello nuttx-nsh haltest haltest-fail haltest-card gsm-sync gsm-l1 sgold-update-cut sgold-update-cut-c75 sgold-start sgold-accessory sgold-accessory-s65 sgold-accessory-cx70 sgold-accessory-sp65 sgold-accessory-sl65 sgold-accessory-sk65 sgold-accessory-cx65 sgold-accessory-m65 sgold-accessory-c65 sgold-accessory-c6v sgold-accessory-c72 sgold-accessory-c75 sgold-accessory-cf75 sgold-accessory-cx75 sgold-accessory-m75 sgold-accessory-me75 sgold-call sgold-call-s65 sgold-call-c75 sgold-call-cx75 sgold-gsmnet-call sgold-gsmnet-call-c75 sgold-gsmnet-sms sgold-gsmnet-tones sgold-gsmnet-time sgold-gprs sgold-gsmnet-rf sgold-gsmnet-rf-c75 sgold-start-modes sgold-start-modes-s65 sgold-start-modes-cx70 sgold-start-modes-sp65 sgold-start-modes-sl65 sgold-start-modes-sk65 sgold-start-modes-cx65 sgold-start-modes-m65 sgold-start-modes-c65 sgold-start-modes-c6v sgold-start-modes-c72 sgold-start-modes-c75 sgold-start-modes-cf75 sgold-start-modes-cx75 sgold-start-modes-m75 sgold-start-modes-me75 sgold-panel-rest sgold-tones sgold-tones-s65 sgold-tones-c65 sgold-tones-cx75 sgold-headset sgold-headset-mono sgold-headset-s65 sgold-headset-cx70 sgold-headset-sp65 sgold-headset-sl65 sgold-headset-sk65 sgold-headset-cx65 sgold-headset-m65 sgold-headset-c65 sgold-headset-c6v sgold-headset-c72 sgold-headset-c75 sgold-headset-cf75 sgold-headset-cx75 sgold-headset-m75 sgold-headset-me75 sgold-bluetooth-s66 sgold-bluetooth-s65 sgold-bluetooth-sp65 sgold-bluetooth-cx75 sgold-bluetooth-m75 sgold-bluetooth-sk65 sgold-bluetooth-local sgold-bluetooth-reverse sgold-bluetooth-incoming-connect sgold-bluetooth-incoming-direct sgold-bluetooth-reconnect sgold-bluetooth-readonly sgold-bluetooth-gamepad sgold-bluetooth-restart sgold-bluetooth-files sgold-bluetooth-sbc sgold-bluetooth-aac sgold-bluetooth-headphones-sbc sgold-bluetooth-headphones-aac sgold-bluetooth-pan sgold-card sgold-flash sgold-playback-nor sgold-update-card sgold-update-card-cx75 sgold-update-cf75 sgold-update-sk65 usb-idle-s65 usb-idle-cx70 usb-idle-sp65 usb-idle-sl65 usb-idle-sk65 usb-idle-cx65 usb-idle-m65 usb-idle-c65 usb-idle-c6v usb-idle-c72 usb-idle-c75 usb-idle-cf75 usb-idle-cx75 usb-idle-m75 usb-idle-me75 sgold-sleep sgold-camera sgold-agave sgold-bluetooth-speaker sgold-bluetooth-package'
	[ram-bare]='ramboot' [ram]='ramboot ramboot-mmc ramboot-stock imgcheck paging restart update-ram-card update-ram-data memory-packages-ram' [bsp-boot]='uart-probe bootsvc sgold-bootsvc sgold-storage-ram sgold-rtc-ram sgold-audio sgold-audio-c65 sgold-audio-unknown sgold-audio-ram sgold-full sgold-files sgold-full-ram sgold-s65-card-ram sgold-java-midi sgold-cpu-star sgold-click-off sgold-shell sgold-r65 sgold-sirius sgold-sk65 sgold-package sgold-bare sgold-nsh ramboot ramboot-mmc ramboot-stock imgcheck paging update-ram-card update-ram-data'
	[mksieffs]='*' [host-tools]='audiod player flac-dsp idle playback-filters-sbc playback-filters-aac'
	[card-image]='haltest-card' [mp3-model]='mp3-dsp aac-dsp aac-dsp-gprs aac-dsp-handover mp3-dsp-handover'
)
NEEDED_BY[sgold-full]+=" $SGOLD_FRAME_TESTS market-update updates"
NEEDED_BY[firmware]+=" $SGOLD_FRAME_TESTS"

# needed WHAT: whether a test that runs needs WHAT: those of CHECK_TESTS, else phone-smoke in the
# default level (SMOKE_NEEDS: the build tier adds what else it makes there), else every one.
SMOKE_NEEDS=phone-smoke
needed() {
	local by=${NEEDED_BY[$1]} t tests=$TESTS
	[ -n "$TESTS" ] || [ "$LEVEL" != smoke ] || tests=$SMOKE_NEEDS
	[ -n "$tests" ] && [ "$by" != '*' ] || return 0
	for t in $tests; do
		if [[ $by == '!'* ]]; then
			[[ " ${by#!} " == *" $t "* ]] || return 0
		elif [[ " $by " == *" $t "* ]]; then
			return 0
		fi
	done
	return 1
}

prepare() {
	local what=$1
	shift
	queue_job "emu-prepare $what" "build/check-emu-prepare-${what// /-}.log" "$@"
}

# --- Jobs ----------------------------------------------------------------------------------------
# queue_job LABEL LOG COMMAND... queues a command; run_jobs [LIMIT] runs the queue with up to
# LIMIT (default $JOBS) at once, each in its own process group with its output in LOG, longest
# first by the times of the last run ($TIMES) unless LIMIT is 1, and sets JOB_STATUS[LABEL] (exit status) and
# JOB_TIME[LABEL] (seconds). A job queued with Q_ALONE set (queue_job, then Q_ALONE[-1]=1) comes
# after every other job and starts only while fewer than $ALONE_JOBS jobs run. After each job,
# JOB_CLEANUP[LABEL], if set, is evaluated. A job with JOB_NICE[LABEL] set runs at that niceness.
# Ctrl-C or TERM interrupts every running job, cleans up after it and makes run_jobs return 130.
declare -a Q_LABEL=() Q_LOG=() Q_CMD=() Q_ALONE=()
declare -A JOB_STATUS=() JOB_TIME=() JOB_CLEANUP=() JOB_NICE=() LAST_TIME=()

queue_job() {
	local label=$1 log=$2
	shift 2
	Q_LABEL+=("$label")
	Q_LOG+=("$log")
	Q_CMD+=("$(printf '%q ' "$@")")
	Q_ALONE+=(0)
}

load_times() {
	local line
	[ -f "$TIMES" ] || return 0
	while IFS= read -r line; do
		LAST_TIME[${line% *}]=${line##* }
	done <"$TIMES"
}

save_times() {
	local label
	for label in "${!JOB_TIME[@]}"; do
		LAST_TIME[$label]=${JOB_TIME[$label]}
	done
	for label in "${!LAST_TIME[@]}"; do
		printf '%s %s\n' "$label" "${LAST_TIME[$label]}"
	done | sort >"$TIMES.new" && mv "$TIMES.new" "$TIMES"
}

job_order() {
	local i
	((${#Q_LABEL[@]})) || return 0 # printf with no arguments still prints an empty line
	# The --alone jobs last, unless the short jobs are niced (alone_early): then in their place
	# among the others. With LIMIT 1 the queue's order, otherwise jobs without a time from an
	# earlier run first, then the longest. A part without a time of its own takes its test's.
	local label early=0
	! alone_early || early=1
	for i in "${!Q_LABEL[@]}"; do
		label=${Q_LABEL[$i]}
		if [ "$1" -eq 1 ]; then
			printf '%s 0 %s\n' "${Q_ALONE[$i]}" "$i"
		else
			printf '%s %s %s\n' "$((early ? 0 : Q_ALONE[i]))" \
				"${LAST_TIME[$label]:-${LAST_TIME[${label%:*}]:-999999}}" "$i"
		fi
	done | sort -k1,1n -k2,2nr -k3,3n | cut -d' ' -f3
}

# Whether an --alone job may start before every other job has started: when the short jobs run
# niced (nice_short_jobs), so that the jobs at normal priority, QUIET_JOBS at most, keep a core
# each. CHECK_ALONE_JOBS=1 keeps them one at a time after every other job.
alone_early() {
	((${#JOB_NICE[@]} && ALONE_JOBS > 1))
}

# can_start I LIMIT: whether queued job I may start now (run_jobs' counters).
can_start() {
	if ((Q_ALONE[$1])); then
		if alone_early; then
			((alone < ALONE_JOBS && running < $2 && normal < QUIET_JOBS))
		else
			((running < ALONE_JOBS))
		fi
	else
		((running < $2))
	fi
}

INTERRUPTED=0

run_jobs() {
	local limit=${1:-$JOBS}
	local -a order
	local -A job_of=() started=() taken=()
	local i k pid next=0 running=0 done_pid st cmd alone=0 normal=0
	mapfile -t order < <(job_order "$limit")
	mkdir -p build
	INTERRUPTED=0
	trap 'INTERRUPTED=1' INT TERM
	set -m
	while ((next < ${#order[@]} || running > 0)); do
		while ((INTERRUPTED == 0 && next < ${#order[@]})); do
			# The first job in order that may start; an --alone job that may not yet is passed
			# over, any other one stops the search (no later one may start either).
			for ((k = next; k < ${#order[@]}; k++)); do
				[ -z "${taken[$k]:-}" ] || continue
				i=${order[k]}
				can_start "$i" "$limit" && break
				((Q_ALONE[i])) || k=${#order[@]}
			done
			((k < ${#order[@]})) || break
			taken[$k]=1
			while ((next < ${#order[@]})) && [ -n "${taken[$next]:-}" ]; do
				next=$((next + 1))
			done
			cmd=${Q_CMD[$i]}
			[ -z "${JOB_NICE[${Q_LABEL[$i]}]:-}" ] || cmd="nice -n ${JOB_NICE[${Q_LABEL[$i]}]} $cmd"
			(eval "$cmd") >"${Q_LOG[$i]}" 2>&1 </dev/null &
			pid=$!
			job_of[$pid]=$i
			started[$i]=$SECONDS
			running=$((running + 1))
			alone=$((alone + Q_ALONE[i]))
			[ -n "${JOB_NICE[${Q_LABEL[$i]}]:-}" ] || normal=$((normal + 1))
		done
		if ((INTERRUPTED)); then
			stop_jobs "${!job_of[@]}"
			for pid in "${!job_of[@]}"; do
				i=${job_of[$pid]}
				JOB_STATUS[${Q_LABEL[$i]}]=130
				[ -z "${JOB_CLEANUP[${Q_LABEL[$i]}]:-}" ] || eval "${JOB_CLEANUP[${Q_LABEL[$i]}]} ${JOB_STATUS[${Q_LABEL[$i]}]}"
			done
			break
		fi
		done_pid=
		wait -n -p done_pid
		st=$?
		[ -n "${done_pid:-}" ] && [ -n "${job_of[$done_pid]+x}" ] || continue
		i=${job_of[$done_pid]}
		unset "job_of[$done_pid]"
		running=$((running - 1))
		alone=$((alone - Q_ALONE[i]))
		[ -n "${JOB_NICE[${Q_LABEL[$i]}]:-}" ] || normal=$((normal - 1))
		JOB_STATUS[${Q_LABEL[$i]}]=$st
		JOB_TIME[${Q_LABEL[$i]}]=$((SECONDS - started[$i]))
		[ -z "${JOB_CLEANUP[${Q_LABEL[$i]}]:-}" ] || eval "${JOB_CLEANUP[${Q_LABEL[$i]}]} ${JOB_STATUS[${Q_LABEL[$i]}]}"
	done
	set +m
	trap - INT TERM
	Q_LABEL=() Q_LOG=() Q_CMD=() Q_ALONE=()
	if ((INTERRUPTED)); then
		echo "interrupted: every job stopped"
		return 130
	fi
	save_times
}

# Ends the jobs' process groups: SIGINT first (the tests stop their emulators on
# KeyboardInterrupt), SIGTERM after 10 s (SIGINT is ignored when check.sh itself was started in
# the background), SIGKILL after 5 s more. The emulators run in sessions of their own: the
# jobs' JOB_CLEANUP stops those.
stop_jobs() {
	local pid sig wait
	for sig in INT:10 TERM:5 KILL:0; do
		for pid in "$@"; do
			kill -"${sig%:*}" -- "-$pid" 2>/dev/null
		done
		wait=$((SECONDS + ${sig#*:}))
		while [ -n "$(jobs -rp)" ] && ((SECONDS < wait)); do
			sleep 0.5
		done
	done
	for pid in "$@"; do
		wait "$pid" 2>/dev/null
	done
}

# Keep failed runs for diagnosis, and the flash and card images they started from. A matching name alone does not identify our files.
stop_instances() {
	local d
	for d in "build/run/$1" "build/run/$1"-*; do
		[[ ! -L $d && -f $d/.check-run && $(<"$d/.check-run") == "$2" ]] || continue
		if [ -f "$d/pid" ] || [ -f "$d/bridge.pid" ]; then
			python3 tools/emu/emu.py stop "${d#build/run/}" || continue
		fi
		if [[ $3 == 0 ]]; then
			rm -rf -- "$d"
		fi
	done
	local made=build/check-made-$2
	if [[ $3 == 0 && -f $made ]]; then
		while IFS= read -r d; do
			rm -f -- "$d"
		done <"$made"
	fi
	rm -f -- "$made"
}

job_result() {
	case ${JOB_STATUS[$1]:-} in
		0) echo PASS ;;
		"$SKIP") echo SKIP ;;
		'') echo "NOT RUN" ;;
		*) echo FAIL ;;
	esac
}

# --- Tiers ---------------------------------------------------------------------------------------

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
	# Every SGOLD phone has these bytes and no build may change them (doc/sgold-start.md).
	if command -v arm-none-eabi-gcc >/dev/null; then
		python3 tools/sgold/start.py || status=1
	else
		echo "Start piece: not checked, no arm-none-eabi-gcc"
	fi
	return "$status"
}

# queue_images BOARD TIER: BOARD's images in the build tier, from the one list of them
# (tools/targets.py), those CHECK_TESTS needs (NEEDED_BY). What is up to date isn't built again
# (tools/build_stamp.py). Logs: build/check-TIER-BOARD-WHAT.log.
IMAGES=(ram bare nsh firmware ram-bare)
TARGETS=
queue_images() {
	local board=$1 tier=$2 phone what need args
	[ -n "$TARGETS" ] || TARGETS=$(python3 tools/targets.py ${EMU_BOARDS:-$BOARDS}) || return 1
	while IFS=$'\t' read -r phone what need args _; do
		[ "$phone" = "$board" ] && needed "$need" || continue
		# shellcheck disable=SC2086 # the words of one command
		queue_job "$tier $board $what" "build/check-$tier-$board-$what.log" \
			python3 tools/fw89.py build $args -j "$BUILD_J"
	done <<<"$TARGETS"
}

# On main the places in the images just built must be in sdk/layout (D204); a branch leaves that to
# the merge.
check_layouts() {
	local phone what need image
	local -A made=()
	while IFS=$'\t' read -r phone what need _ image; do
		case $need in
			firmware|sgold-full) ;;
			*) continue ;;
		esac
		[ "${JOB_STATUS[build $phone $what]:-1}" -eq 0 ] || continue
		made[build/$image]=1
	done <<<"$TARGETS"
	((${#made[@]} == 0)) && return 0
	.venv/bin/python tools/sdk/update_cost.py "${!made[@]}" || return 1
	git merge-base --is-ancestor HEAD main 2>/dev/null || return 0
	if .venv/bin/python tools/sdk/layout.py check "${!made[@]}"; then
		echo "saved layout: PASS"
	else
		echo "saved layout: FAIL"
		return 1
	fi
}

# The images of CHECK_BOARDS, built at the same time. S66 only has bare and cable NSH.
tier_build() {
	if ! command -v arm-none-eabi-gcc >/dev/null; then
		echo "skipped: arm-none-eabi-gcc not found; run scripts/setup-toolchain.sh"
		return "$SKIP"
	fi
	if [ ! -d tools/fw89img/node_modules/tsx ] || ! command -v node >/dev/null; then
		echo "skipped: node or fw89img's dependencies missing; run scripts/setup-toolchain.sh"
		return "$SKIP"
	fi
	local status=0 board what i label log
	# The smoke run uses the shared application images.
	local SMOKE_NEEDS="phone-smoke fw89 sgold-boards"
	mark_sources
	for board in $BOARDS; do
		queue_images "$board" build
	done
	if ((${#Q_LABEL[@]} == 0)); then
		echo "skipped: the tests of CHECK_TESTS need none of its images"
		return "$SKIP"
	fi
	# Every image queued is judged, the SGOLD ones too (run_jobs empties the queue).
	local -a labels=("${Q_LABEL[@]}") logs=("${Q_LOG[@]}")
	run_jobs || status=$?
	[ "$status" -ne 130 ] || return 1
	for i in "${!labels[@]}"; do
		label=${labels[$i]} log=${logs[$i]}
		read -r _ board what <<<"$label"
		echo "$what image, $board: $(job_result "$label") (${JOB_TIME[$label]:-?} s)"
		if [ "${JOB_STATUS[$label]:-1}" -ne 0 ]; then
			tail -n 40 "$log"
			status=1
		fi
		grep -E '^(fw89: .*(\.img:|error)|wrote )' "$log"
	done
	check_layouts || status=1
	return "$status"
}

# A host test that was killed leaves its message queues ("/fw89<name><pid>."), and the system has room
# for 256 only: without it the tests fail at random.
drop_dead_queues() {
	local queue pid
	for queue in /dev/mqueue/*; do
		pid=$(basename "$queue" | sed -nE 's/^(fw89[a-z]+|jvstop)([0-9]+)\..*/\2/p')
		if [ -n "$pid" ] && [ ! -d "/proc/$pid" ]; then rm -f -- "$queue"; fi
	done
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
	cmake --build build/host --parallel "$(nproc)" >/dev/null || cmake --build build/host --parallel "$(nproc)" || return 1
	find build/host -name '*.gcda' -delete
	drop_dead_queues
	local status=0
	ctest --test-dir build/host --output-on-failure -j "$JOBS" || status=1
	echo "coverage:"
	python3 scripts/coverage.py --build build/host || status=1
	return "$status"
}

# emu_test [--alone] [--lock L] [--parts 'P ...'] NAME BOARDS PATTERN SCRIPT [ARGS...]: see
# emu_tests above. Records the test and queues a job for each board and part.
EMU_NAMES=() EMU_BOARDS_OF=() EMU_PATTERN=() EMU_PARTS=()
emu_test() {
	local alone=0 lock='' parts=-
	while :; do
		case $1 in
			--alone) alone=1; shift ;;
			--lock) lock=$2; shift 2 ;;
			--parts) parts=$2; shift 2 ;;
			*) break ;;
		esac
	done
	local name=$1 boards=$2 pattern=$3 board part
	local LC_ALL=C # Measure socket paths in bytes, as tools/emu/emu.py does.
	shift 3
	if [ -n "$TESTS" ]; then
		[[ " $TESTS " == *" $name "* ]] || return 0
	else
		[ "$LEVEL" != smoke ] || [ "$name" = phone-smoke ] || return 0
	fi
	EMU_NAMES+=("$name")
	EMU_BOARDS_OF+=("$boards")
	EMU_PATTERN+=("$pattern")
	EMU_PARTS+=("$parts")
	for board in $boards; do
		[[ " $EMU_BOARDS " == *" $board "* ]] || continue
		for part in $parts; do
			local id=$name args=()
			if [ "$part" != - ]; then
				id=$name-$part
				args=(--part "$part")
			fi
			local instance="$TREE-$id-$board" label checksum short_instance
			local socket_path="$EMU_RUN_DIR/$instance/serial-in.sock"
			# Test drivers can append suffixes such as -el71-20000-stock.
			if ((${#socket_path} + 17 > 107)); then
				checksum=$(cksum <<< "$instance")
				printf -v short_instance '%s--%08x-%s' "$TREE" "${checksum%% *}" "$board"
				if ((${#short_instance} < ${#instance})); then
					instance=$short_instance
				fi
			fi
			label=$(emu_label "$board" "$name" "$part")
			local owner="$BASHPID-$RANDOM-$RANDOM"
			local cmd=(env "FW89_CHECK_RUN=$owner" python3 "$@" "${args[@]}" --board "$board" --name "$instance")
			# build/check-made-OWNER: what the test makes for its phones (tools/emu/emu.py note_source).
			# shellcheck disable=SC2016 # sh expands it when the job starts
			cmd=(sh -c 'FW89_CHECK_START=$(date +%s.%N); export FW89_CHECK_START
				: >"build/check-made-$FW89_CHECK_RUN"; exec "$@"'
				sh "${cmd[@]:2}")
			cmd=(env "FW89_CHECK_RUN=$owner" "${cmd[@]}")
			[ -z "$lock" ] || cmd=(flock "build/check-lock-$lock" "${cmd[@]}")
			queue_job "$label" "build/check-emu-$board-$id.log" "${cmd[@]}"
			Q_ALONE[-1]=$alone
			JOB_CLEANUP[$label]="stop_instances $(printf '%q' "$instance") $owner"
		done
	done
}

# Whether a job of emulator test NAME is queued, on any board.
queued() {
	local label
	for label in "${Q_LABEL[@]}"; do
		label=${label%:*}
		[ "${label##* }" != "$1" ] || return 0
	done
	return 1
}

# Fails for a name in CHECK_TESTS that no emu_test registers on any of CHECK_BOARDS.
check_test_names() {
	local EMU_BOARDS=" $BOARDS " t status=0
	GSMNET_SKIPPED=() BT_SKIPPED=()
	emu_tests
	for t in $TESTS; do
		if ! queued "$t" && [[ " ${GSMNET_SKIPPED[*]} " != *" $t "* ]]; then
			echo "check.sh: CHECK_TESTS: no emulator test '$t' on $BOARDS" >&2
			status=1
		fi
	done
	Q_LABEL=() Q_LOG=() Q_CMD=() Q_ALONE=() JOB_CLEANUP=()
	return "$status"
}

# Why this machine can't run the whole Osmocom network (doc/gsm-test-network.md, "What it
# needs"), or nothing.
gsmnet_missing() {
	python3 - <<-'EOF'
		import shutil, socket, sys
		sys.path.insert(0, 'tools/gsmnet')
		import gsmnet
		missing = [p for p in ('osmo-bsc', 'osmo-bts-trx') if not shutil.which(p)]
		try:
		    socket.socket(socket.AF_INET, socket.SOCK_STREAM, 132).close()
		except OSError as e:
		    missing.append(f'SCTP: {e.strerror}')
		if why := gsmnet.tun_error():
		    missing.append(why)
		print('; '.join(missing))
	EOF
}

# The Osmocom network tests: their network's ports are fixed, so one at a time, and alone.
# Skipped where the network can't run.
gsmnet_test() {
	if [ -n "$TESTS" ]; then
		[[ " $TESTS " == *" $1 "* ]] || return 0
	else
		[ "$LEVEL" != smoke ] || return 0
	fi
	if [ "${CHECK_GSMNET:-0}" != 1 ]; then
		[ -n "${GSMNET_MISSING+set}" ] || GSMNET_MISSING=$(gsmnet_missing) ||
			GSMNET_MISSING="a working tools/gsmnet/gsmnet.py"
		if [ -n "$GSMNET_MISSING" ]; then
			GSMNET_SKIPPED+=("$1")
			return 0
		fi
	fi
	emu_test --alone --lock gsmnet "$@"
}

# emu_label BOARD NAME PART: the job's label ("-": a test without parts).
emu_label() {
	if [ "$3" = - ]; then
		echo "emu $1 $2"
	else
		echo "emu $1 $2:$3"
	fi
}

# The queued jobs that are not on the run's critical path get niceness CHECK_EMU_NICE (default
# 10; 0: off), so that a host with more emulators than free cores slows them and not
# the long ones the run waits for. On the critical path: a job that has no time from an earlier
# run, or whose last time is at least half the tier's expected length (the longest job's time or
# the average lane's, the times summed over $EMU_JOBS lanes, whichever is longer). The --alone
# jobs keep their priority: they run on a quiet host and some compare with its clock.
nice_short_jobs() {
	local level=${CHECK_EMU_NICE:-10} i t total=0 longest=0 bar critical=0
	local -a times=()
	[[ $level =~ ^[0-9]+$ ]] && ((level > 0 && ${#Q_LABEL[@]})) || return 0
	for i in "${!Q_LABEL[@]}"; do
		t=${LAST_TIME[${Q_LABEL[$i]}]:-${LAST_TIME[${Q_LABEL[$i]%:*}]:-}}
		times[i]=$t
		total=$((total + ${t:-0}))
		((${t:-0} <= longest)) || longest=$t
	done
	bar=$(( (total / EMU_JOBS > longest ? total / EMU_JOBS : longest) / 2 ))
	for i in "${!Q_LABEL[@]}"; do
		t=${times[i]}
		if ((Q_ALONE[i])); then
			continue
		elif [ -z "$t" ] || ((t >= bar)); then
			critical=$((critical + 1))
		else
			JOB_NICE[${Q_LABEL[$i]}]=$level
		fi
	done
	echo "critical path: $critical jobs at normal priority (a last time of $bar s or more, or" \
		"none), the others at nice $level"
}

# On each board whose fullflash is named: emu_prepare, then the tests of emu_tests, in parallel.
# Instance names start with the tree's directory name, as BRIEF.md asks.
tier_emu() {
	local board var status=0 i label log
	EMU_BOARDS=
	for board in $BOARDS; do
		var=FW89_FULLFLASH_${board^^}
		if [ -z "${!var:-}" ]; then
			echo "$board: skipped ($var not set)"
		else
			EMU_BOARDS+=" $board"
		fi
	done
	[ -n "$EMU_BOARDS" ] || return "$SKIP"
	EMU_BOARDS+=" "

	local start=$SECONDS images_failed=0
	emu_prepare
	local n=${#Q_LABEL[@]}
	run_jobs || status=$?
	# The package needs the SDK generated by the image above.
	if [[ $status == 0 && " $TESTS " == *" nano "* ]]; then
		prepare nano make -C packages/nano -j4
		n=$((n + 1))
		run_jobs || status=$?
	fi
	[ "$status" -ne 130 ] || return 1
	for label in "${!JOB_STATUS[@]}"; do
		[[ $label == emu-prepare* ]] || continue
		if [ "${JOB_STATUS[$label]}" -ne 0 ]; then
			echo "$label: FAIL"
			tail -n 40 "build/check-${label// /-}.log"
			# A board image fails only the tests that need it; anything else every test.
			if [[ " ${IMAGES[*]} " == *" ${label##* } "* ]] && [[ $label == "emu-prepare "*" "* ]]; then
				images_failed=1
			else
				status=1
			fi
		fi
	done
	EMU_PREPARE_TIME=$((SECONDS - start))
	echo "prepare: $n jobs $( ((status || images_failed)) && echo FAIL || echo PASS) in" \
		"$EMU_PREPARE_TIME s (logs build/check-emu-prepare-*.log)"
	[ "$status" -eq 0 ] || return 1
	for label in "${!JOB_STATUS[@]}"; do
		if [[ $label == "build "* ]] && [ "${JOB_STATUS[$label]}" -ne 0 ]; then
			echo "${label#build } image: not built in this run, its tests use an older one or none: FAIL"
			images_failed=1
		fi
	done
	local changed=
	((IMAGES_USED == 0)) || changed=$(changed_sources)
	if [ -n "$changed" ]; then
		echo "sources changed since the images' build started, the images may be older: FAIL"
		echo "$changed"
		images_failed=1
	fi
	status=$images_failed

	EMU_NAMES=() EMU_BOARDS_OF=() EMU_PATTERN=() EMU_PARTS=() GSMNET_SKIPPED=() BT_SKIPPED=()
	local bt_why=
	if { [ -z "$TESTS" ] && [ "$LEVEL" != smoke ]; } ||
		[[ $TESTS == *bluetooth* || " $TESTS " == *" sccu-nocell-events "* ]]; then
		bt_why=$({ BTVIRT=$(tools/emu/btvirt.sh) && echo "=$BTVIRT"; } 2>&1)
		if [[ $bt_why == =* ]]; then
			export BTVIRT=${bt_why#=}
		else
			unset BTVIRT
		fi
	fi
	emu_tests
	local alone=0 a part id t ran=0
	if ((${#GSMNET_SKIPPED[@]})); then
		echo "-- Osmocom network: SKIP ${#GSMNET_SKIPPED[@]} tests: this machine lacks $GSMNET_MISSING" \
			"(doc/gsm-test-network.md): ${GSMNET_SKIPPED[*]}"
	fi
	if ((${#BT_SKIPPED[@]})); then
		echo "-- Bluetooth's virtual radio: SKIP ${#BT_SKIPPED[@]} tests: $bt_why: ${BT_SKIPPED[*]}"
	fi
	for t in $TESTS; do
		[[ " ${GSMNET_SKIPPED[*]} " != *" $t "* ]] || continue
		queued "$t" || echo "$t: skipped (no fullflash for its boards)"
	done
	((${#Q_LABEL[@]})) || return "$SKIP"
	for a in "${Q_ALONE[@]}"; do
		alone=$((alone + a))
	done
	nice_short_jobs
	if alone_early; then
		echo "running ${#Q_LABEL[@]} jobs, up to $EMU_JOBS at once; $alone of them --alone, up to" \
			"$ALONE_JOBS at once, in their place by time, while fewer than $QUIET_JOBS run at" \
			"normal priority"
	else
		echo "running ${#Q_LABEL[@]} jobs, up to $EMU_JOBS at once; $alone of them --alone, up to" \
			"$ALONE_JOBS at once once fewer than $ALONE_JOBS jobs run"
	fi
	start=$SECONDS
	export FW89_CHECK_PARALLEL=1
	run_jobs "$EMU_JOBS" || status=$?
	unset FW89_CHECK_PARALLEL
	EMU_TESTS_TIME=$((SECONDS - start))
	[ "$status" -ne 130 ] || return 1
	for board in $EMU_BOARDS; do
		for i in "${!EMU_NAMES[@]}"; do
			[[ " ${EMU_BOARDS_OF[$i]} " == *" $board "* ]] || continue
			for part in ${EMU_PARTS[$i]}; do
				label=$(emu_label "$board" "${EMU_NAMES[$i]}" "$part")
				id=${EMU_NAMES[$i]}
				[ "$part" = - ] || id+=-$part
				log=build/check-emu-$board-$id.log
				echo "-- $board ${label#"emu $board "}: $(job_result "$label")" \
					"(${JOB_TIME[$label]:-?} s, $log)"
				[ "${JOB_STATUS[$label]:-1}" -eq "$SKIP" ] || ran=1
				[ "${JOB_STATUS[$label]:-1}" -eq 0 ] || [ "${JOB_STATUS[$label]:-1}" -eq "$SKIP" ] ||
					status=1
				grep -E "${EMU_PATTERN[$i]}" "$log"
			done
		done
	done
	if [ "$LEVEL" = all ] && [ -z "$TESTS" ]; then
		for board in $EMU_BOARDS; do
			n=0
			for i in "${!EMU_NAMES[@]}"; do
				[[ " ${EMU_BOARDS_OF[$i]} " == *" $board "* ]] || n=$((n + 1))
			done
			echo "-- $board: SKIP $n of ${#EMU_NAMES[@]} tests: written for other phones (emu_tests)"
		done
	fi
	((status || ran)) || return "$SKIP"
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

if [ -n "$TESTS" ] && [[ " ${tiers[*]} " =~ \ (build|emu)\  ]]; then
	check_test_names || exit 2
fi

# The host tier runs alongside the build tier when it comes right after it (the default order):
# neither needs the other's output, and the builds' serial steps (phoneME, the links) leave cores
# free. Its output is printed after the build tier's.
HOST_PID=
start_host() {
	mkdir -p build
	rm -f build/check-host.status
	set -m
	(
		start=$SECONDS
		tier_host
		echo "$? $((SECONDS - start))" >build/check-host.status
	) >build/check-host.log 2>&1 </dev/null &
	HOST_PID=$!
	set +m
}

finish_host() {
	local st=1 t=0
	wait "$HOST_PID" 2>/dev/null # run_jobs may have reaped it already
	while kill -0 "$HOST_PID" 2>/dev/null; do
		sleep 1
	done
	cat build/check-host.log
	[ -f build/check-host.status ] && read -r st t <build/check-host.status
	HOST_PID=
	TIER_TIME[host]=$t
	return "$st"
}

load_times
declare -A RESULT TIER_TIME
failed=0
run_start=$SECONDS
for i in "${!tiers[@]}"; do
	tier=${tiers[$i]}
	start=$SECONDS
	if [ "$tier" = host ] && [ -n "$HOST_PID" ]; then
		echo "== host: ${DESCRIPTION[host]} (alongside the build)"
		finish_host
	else
		echo "== $tier: ${DESCRIPTION[$tier]}"
		if [ "$tier" = build ] && [ "${tiers[i + 1]:-}" = host ]; then
			start_host
		fi
		"tier_$tier"
	fi
	case $? in
		0) RESULT[$tier]=PASS ;;
		"$SKIP") RESULT[$tier]=SKIP ;;
		*) RESULT[$tier]=FAIL; failed=1 ;;
	esac
	[ "$tier" = host ] && [ -n "${TIER_TIME[host]:-}" ] || TIER_TIME[$tier]=$((SECONDS - start))
	((INTERRUPTED == 0)) || break
done
if [ -n "$HOST_PID" ]; then
	stop_jobs "$HOST_PID"
fi

mins() {
	echo "$(($1 / 60)) min $(($1 % 60)) s"
}

echo "== summary (CHECK_JOBS=$JOBS, CHECK_EMU_JOBS=$EMU_JOBS, CHECK_ALONE_JOBS=$ALONE_JOBS)"
for tier in "${tiers[@]}"; do
	printf '%-6s %-7s %s\n' "$tier" "${RESULT[$tier]:-NOT RUN}" \
		"${TIER_TIME[$tier]+$(mins "${TIER_TIME[$tier]}")}"
done
if [ -n "${EMU_TESTS_TIME:-}" ]; then
	echo "emu: prepare $(mins "$EMU_PREPARE_TIME"), tests $(mins "$EMU_TESTS_TIME")"
fi
echo "whole run: $(mins $((SECONDS - run_start)))"
if ((${#JOB_TIME[@]})); then
	echo "longest jobs (their times order the next run, $TIMES):"
	for label in "${!JOB_TIME[@]}"; do
		echo "${JOB_TIME[$label]} $label"
	done | sort -k1,1nr | head -n 12 | while read -r t label; do
		printf '  %-34s %s\n' "$label" "$(mins "$t")"
	done
fi
((INTERRUPTED == 0)) || exit 130
exit $failed
