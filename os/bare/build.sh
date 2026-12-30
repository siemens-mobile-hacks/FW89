#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Builds the bare-metal images on os/bare.
# Usage:
#   os/bare/build.sh 132x176-bare                  shared flash diagnostic (S66/S75/S68/C81)
#   os/bare/build.sh --ram s66                     S66 cable diagnostic, 8 MiB
#   os/bare/build.sh el71|e71|s75|s68|c81              the first light:
#                                                  build/<board>/fw89-bare.elf and .img
#   os/bare/build.sh [--name NAME] el71|e71|s75|s68|c81 haltest SUITE.c...
#                                                  the HAL test program with the
#                                                  given suites, in that order:
#                                                  build/<board>/NAME.elf and .img (default
#                                                  NAME haltest)
#   os/bare/build.sh --ram el71|s75 haltest SUITE.c...  the same as a RAM-boot payload, for the
#                                                  suites in ram_suites only:
#                                                  build/<board>-ram/haltest.elf and .bin
#   os/bare/build.sh --ram el71|e71|s75|s68|c81        the first light as a RAM-boot payload for the
#                                                  bsp's boot.sh (doc/ramboot.md):
#                                                  build/<board>-ram/fw89-bare.elf and .bin;
#                                                  it stops serving the PMIC watchdog after
#                                                  FW89_BARE_HEARTBEATS heartbeats (default 20,
#                                                  0 = never), so the PMIC switches the phone off
# The image header is filled in by fw89img mkimage (tools/ramboot/mkram.py for --ram); board data
# comes from boardgen in build/<board>/gen-bare/ (build/<board>/gen/ is the phone's view of its
# shared FW89 image, tools/fw89.py, D84).
set -euo pipefail
cd "$(dirname "$0")/../.."

ram=0
haltest_name=haltest
if [ "${1:-}" = --ram ]; then
	ram=1
	shift
elif [ "${1:-}" = --name ] && [ $# -ge 2 ]; then
	haltest_name=$2
	shift 2
fi
if [ $# -lt 1 ] || { [ $# -gt 1 ] && { [ "$2" != haltest ] || [ $# -lt 3 ]; }; } ||
	{ [ "$haltest_name" != haltest ] && [ "${2:-}" != haltest ]; }; then
	echo "usage: $0 [--ram] el71|s75 | $0 [--ram | --name NAME] el71|s75 haltest SUITE.c..." >&2
	exit 2
fi
# scripts/check.sh builds the shared images before its emulator tests run in parallel.
if [ -n "${FW89_CHECK_PARALLEL:-}" ] && [ $# -eq 1 ]; then
	echo "$0: not while check.sh's emulator tests run (FW89_CHECK_PARALLEL): the image is shared;" \
		"give the test --no-build and build it in emu_prepare (scripts/check.sh)" >&2
	exit 2
fi
# RAM-boot HAL tests run on the owner's phone (D38): only suites written for that.
ram_suites=(test/hal/suites/w2182.c test/hal/suites/w2182_diag.c test/hal/suites/w2182_panel.c)
if [ $ram = 1 ] && [ $# -gt 1 ]; then
	for s in "${@:3}"; do
		if [[ " ${ram_suites[*]} " != *" $s "* ]]; then
			echo "$0: $s is not a RAM-boot suite (${ram_suites[*]})" >&2
			exit 2
		fi
	done
fi
board=$1
shift
# Cross-family flash diagnostic only. Never select production features for this image.
if [ "$board" = 132x176-bare ] && { [ "$ram" = 1 ] || [ "$#" != 0 ]; }; then
	echo "132x176-bare is a flash diagnostic" >&2
	exit 2
fi
out=build/$board
ldscript=os/bare/fw89-bare.ld
if [ $ram = 1 ]; then
	out=build/$board-ram
	ldscript=os/bare/fw89-bare-ram.ld
fi
if [ $# -eq 0 ]; then
	name=fw89-bare
	main_src=(os/bare/main.c)
else
	shift
	name=$haltest_name
	main_src=(test/hal/main.c test/hal/tap.c "$@")
fi
obj=$out/$name-obj
gen=$out/gen-bare
rm -rf "$obj"
mkdir -p "$obj"

map=$gen/flashmap.json
if [ "$board" = s66 ] && { [ "$ram" != 1 ] || [ "$#" != 0 ]; }; then
	echo "s66: use --ram s66 or the shared flash diagnostic 132x176-bare" >&2
	exit 2
fi
if [ "$board" = 132x176-bare ] || [ "$board" = s66 ]; then
	python3 tools/boardgen/boardgen.py --image sgold2-132x176 --out "$gen" >/dev/null
	map=$gen/flashmap-s75.json
	if [ "$ram" = 0 ]; then name=fw89-132x176; fi
else
	python3 tools/boardgen/boardgen.py --board "$board" --out "$gen" >/dev/null
fi
# Every image boots the DSP from its own copy of the startup stream (D12): gen/fw89_dsp_stream.h,
# as tools/fw89.py build writes it for the phone's images.
python3 tools/dsp_bundle.py --board "$board" --out "$gen"

cc=arm-none-eabi-gcc
cflags=(-mcpu=arm926ej-s -marm -mfloat-abi=soft -std=c17 -O2 -g -ffreestanding -fno-common
	-ffunction-sections -fdata-sections -fno-tree-loop-distribute-patterns
	-Wall -Wextra -Werror -MMD)
# Register headers are on the path for hal/ only (architecture section 2, hal/regs/pmb887x.h),
# and for the HAL tests in test/hal/, which check register state.
# boardgen's directory comes before the bsp's gen/, which has a board.h of its own.
gsm=third_party/siegsm
python3 tools/prepare_libnor.py "$gen"
hal_inc=(-Ihal/include -I"$gen" -Ihal/regs -Ithird_party/bsp/lib/gen)
os_inc=(-Ihal/include -I"$gen")
test_inc=("${hal_inc[@]}" -Ios/bare -Iplatform/include -I"$gsm/include" -Iplatform/gsm
	-Iplatform/power -Iplatform/dsp -Itest/hal -I"$gsm/platform/gsm-l1" -I"$gsm/platform/gsm-l1/sgold2")

hal_src=(hal/src/boot/head.S hal/src/boot/boot.c hal/src/boot/wdt.c hal/src/boot/clock.c
	hal/src/boot/ebu.c hal/src/boot/flash_id.S hal/src/boot/flash_otp.S
	hal/src/boot/hwid.c hal/src/board/board_detect.c hal/src/board/board_match.c
	hal/src/stm/stm.c hal/src/usart/usart.c hal/src/usart/bt_uart.c hal/src/gpio/clk32.c
	hal/src/vic/vic.c hal/src/dif/dif.c hal/src/dif/w2182.c hal/src/w2182/w2182_chip.c
	hal/src/dma/dma.c
	hal/src/w2182/w2182_seq.c hal/src/i2c/i2c.c
	hal/src/light/light.c hal/src/gpio/gpio.c hal/src/keypad/keypad.c hal/src/dsp/dsp.c
	hal/src/pmic/pmic.c hal/src/pmic/pmic_audio.c hal/src/pmic/pmic_charger.c
	hal/src/pmic/pmic_common.c hal/src/pmic/pmic_type.c
	hal/src/rtc/rtc.c hal/src/adc/adc.c hal/src/mmci/mmci.c
	hal/src/{tpu/tpu,sccu/sccu,rf/rf,rf/rf_channels,rf/rf_bright,afc/afc,sim/sim}.c "$gen/board.c")
# platform/sim, the SIM card's protocol on hal/sim, for the sim suite, with the governor it asks
# for the clock (platform/cpu): the platform sources of the bare build, compiled with the platform
# headers instead of the registers.
platform_src=("$gsm"/platform/sim/{card,pps,sim_info}.c platform/cpu/cpu.c platform/cpu/cpu_policy.c
	platform/gsm/siegsm_{os,cpu,simhw}.c platform/accessory/accessory.c)
platform_inc=(-Ihal/include -Iplatform/include -I"$gsm/include" -Ithird_party/sieeeprom/include)
# The Layer 1 suite replaces the PCM player, which normally dispatches its DSP commands.
if [[ " $* " == *" $gsm/test/emu/gsm-l1/pcm_stub.c "* ]]; then
	main_src+=(test/hal/dsp_no_pcm.c)
fi
# The S75 panel payload draws with FW89's SSD1286 driver; it supplies the driver's helpers itself.
if [[ " $* " == *" test/hal/suites/w2182_panel.c "* ]]; then
	platform_src+=(platform/display/ssd1286.c)
fi
# The NOR driver is left out of RAM-boot payloads: they contain no flash write or erase code.
if [ $ram = 1 ]; then
	cflags+=(-DFW89_RAMBOOT=1 -DFW89_BARE_HEARTBEATS="${FW89_BARE_HEARTBEATS:-20}")
	hal_src+=(hal/src/pmic/pmic_allow.c hal/src/boot/imgcheck.c
		hal/src/boot/imgcheck_core.c)
elif [ "$board" != 132x176-bare ]; then
	hal_src+=(hal/src/cfi/cfi.c hal/src/cfi/cfi_amd.c hal/src/cfi/cfi_bus.c)
fi
if [ "$board" = 132x176-bare ] || [ "$board" = s66 ]; then
	cflags+=(-DFW89_DIAG_132=1 -Wl,--defsym=_small_sdram=1)
	hal_src+=(hal/src/boot/sgold.c)
	if [ "$ram" = 1 ]; then cflags+=(-DFW89_S66_RAM=1); fi
fi
os_src=(os/bare/os.c os/bare/vectors.S)
# Flash images answer the bootcore's service hook (fw89-bare.ld).
if [ $ram = 0 ]; then
	platform_src+=(platform/power/bootsvc.c platform/power/eelite.c
		third_party/sieeeprom/src/sieeeprom.c)
fi

objs=()
compile() {
	local src=$1
	shift
	local o=$obj/${src//\//_}.o
	"$cc" "${cflags[@]}" "$@" -c "$src" -o "$o"
	objs+=("$o")
}
for s in "${hal_src[@]}"; do
	case $s in
		# .ramfunc code that calls into flash (hal/src/cfi/cfi.c).
		hal/src/cfi/*) compile "$s" "${hal_inc[@]}" -mlong-calls ;;
		*) compile "$s" "${hal_inc[@]}" ;;
	esac
done
for s in "${platform_src[@]}"; do
	compile "$s" "${platform_inc[@]}" -I"$gen"
done
for s in "${os_src[@]}"; do
	compile "$s" "${os_inc[@]}"
done
for s in "${main_src[@]}"; do
	case $s in
		os/bare/*) compile "$s" "${os_inc[@]}" ;;
		*) compile "$s" "${test_inc[@]}" ;;
	esac
done

"$cc" "${cflags[@]}" -nostdlib -T "$ldscript" -Wl,--gc-sections \
	-Wl,-Map="$out/$name.map" "${objs[@]}" -lgcc -o "$out/$name.elf"

if [ $ram = 1 ]; then
	python3 tools/ramboot/check_flash_writes.py "$out/$name.elf"
	python3 tools/ramboot/mkram.py --elf "$out/$name.elf" --board "$board" --out "$out/$name.bin"
else
	tools/fw89img/fw89img mkimage --flashmap "$map" --elf "$out/$name.elf" \
		--out "$out/$name.img"
fi
