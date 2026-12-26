#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Builds the updater (doc/updates.md) for an image: OUT/updater.elf and OUT/updater.bin.
# Usage: os/updater/build.sh GEN OUT
# GEN is the image's boardgen output. tools/fw89.py runs this before the image, which contains the
# result.
set -euo pipefail
cd "$(dirname "$0")/../.."
[ $# -eq 2 ] || { echo "usage: $0 GEN OUT" >&2; exit 2; }
gen=$1
out=$2
obj=$out/obj
rm -rf "$obj"
mkdir -p "$obj"

cc=arm-none-eabi-gcc
cflags=(-mcpu=arm926ej-s -marm -mfloat-abi=soft -std=c17 -Os -g -ffreestanding -fno-common
	-ffunction-sections -fdata-sections -fno-tree-loop-distribute-patterns
	-Wall -Wextra -Werror -DFW89_UPDATER=1
	"-ffile-prefix-map=$PWD=." "-ffile-prefix-map=$(realpath "$out")=updater")
miniz=(-DMINIZ_NO_STDIO -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_DEFLATE_APIS -DMINIZ_NO_ZLIB_APIS
	-DMINIZ_NO_TIME -DMINIZ_NO_MALLOC -DNDEBUG)
hal_inc=(-Ihal/include -I"$gen" -Ihal/regs -Ithird_party/bsp/lib/gen)
platform_inc=(-Ihal/include -Iplatform/include -I"$gen")

objs=()
compile() {
	local o=$obj/${1//\//_}.o
	"$cc" "${cflags[@]}" "${@:2}" -c "$1" -o "$o"
	objs+=("$o")
}
compile os/updater/start.S
for s in hal/src/boot/{wdt.c,ebu.c,flash_id.S,flash_otp.S} hal/src/board/board_match.c hal/src/stm/stm.c \
	hal/src/usart/usart.c hal/src/vic/vic.c hal/src/dif/dif.c hal/src/dma/dma.c \
	hal/src/i2c/i2c.c hal/src/light/light.c hal/src/gpio/gpio.c hal/src/mmci/mmci.c \
	hal/src/pmic/{pmic,pmic_type}.c; do
	compile "$s" "${hal_inc[@]}"
done
for s in hal/src/cfi/{cfi,cfi_amd,cfi_bus}.c; do
	compile "$s" "${hal_inc[@]}" -mlong-calls
done
compile "$gen/board.c" "${hal_inc[@]}"
# newlib has no EMEDIUMTYPE; the value is NuttX's.
platform_inc+=(-DEMEDIUMTYPE=124)
for s in platform/display/{display,panel_detect,jbt6k71,pd161971a,ssd1286,l2f50333t,s75_panels}.c \
	platform/sd/{sd,sd_regs}.c; do
	compile "$s" "${platform_inc[@]}"
done
compile os/bare/os.c -Ihal/include -I"$gen"
compile os/bare/vectors.S
compile os/updater/mem.c -Ihal/include -I"$gen"
compile os/updater/main.c "${platform_inc[@]}" -Ihal/src/boot -Ilib/upd89/include -isystem third_party/miniz \
	"${miniz[@]}"
compile lib/upd89/src/upd89.c -Ilib/upd89/include
# Speed matters more than size where the update is unpacked.
compile third_party/miniz/miniz.c "${miniz[@]}" -O2 -w

"$cc" "${cflags[@]}" -nostdlib -T os/updater/updater.ld -Wl,--gc-sections \
	-Wl,-Map="$out/updater.map" "${objs[@]}" -lgcc -o "$out/updater.elf"
python3 tools/check_updater.py "$out/updater.elf"
arm-none-eabi-objcopy -O binary -j .text "$out/updater.elf" "$out/updater.bin.tmp"
cmp -s "$out/updater.bin.tmp" "$out/updater.bin" || cp "$out/updater.bin.tmp" "$out/updater.bin"
rm "$out/updater.bin.tmp"
