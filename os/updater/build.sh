#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Builds the updater (doc/updates.md) for an image: OUT/updater.elf, OUT/updater.bin and OUT/updater.z,
# what the image carries: the size (little-endian, 32 bits) and the program as raw deflate.
# Usage: os/updater/build.sh GEN OUT [sgold]
# GEN is the image's boardgen output. tools/fw89.py runs this before the image, which contains the
# result.
set -euo pipefail
cd "$(dirname "$0")/../.."
[ $# -eq 2 ] || [ "${3-}" = sgold ] || { echo "usage: $0 GEN OUT [sgold]" >&2; exit 2; }
gen=$1
out=$2
chip=${3-sgold2}
obj=$out/obj
rm -rf "$obj"
mkdir -p "$obj"

cc=arm-none-eabi-gcc
cflags=(-mcpu=arm926ej-s -marm -mfloat-abi=soft -std=c17 -Os -g -ffreestanding -fno-common
	-ffunction-sections -fdata-sections -fno-tree-loop-distribute-patterns
	-Wall -Wextra -Werror -DFW89_UPDATER=1
	"-ffile-prefix-map=$PWD=." "-ffile-prefix-map=$(realpath "$out")=updater")
sdram_end=0xA9000000
table=0x00080000
if [ "$chip" = sgold ]; then
	sdram_end=0xA8800000
	table=0xA87F8000
	# As os/nuttx/boards/pmb887x/scripts/Make.defs has them for the image.
	cflags+=(-DFW89_DIAG_132=1 -DFW89_SGOLD_ONLY=1 -DFW89_SGOLD_FULL=1)
fi
miniz=(-DMINIZ_NO_STDIO -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_DEFLATE_APIS -DMINIZ_NO_ZLIB_APIS
	-DMINIZ_NO_TIME -DMINIZ_NO_MALLOC -DNDEBUG)
python3 tools/prepare_libnor.py "$gen"
hal_inc=(-Ihal/include -I"$gen" -Ihal/regs -Ithird_party/bsp/lib/gen)
platform_inc=(-Ihal/include -Iplatform/include -I"$gen")

objs=()
compile() {
	local o=$obj/${1//\//_}.o
	"$cc" "${cflags[@]}" "${@:2}" -c "$1" -o "$o"
	objs+=("$o")
}
compile os/updater/start.S
hal=(boot/wdt.c board/board_match.c stm/stm.c usart/usart.c vic/vic.c)
cfi=()
platform=(sd/sd.c sd/sd_regs.c)
if [ "$chip" = sgold ]; then
	hal+=(boot/{ebu.c,flash_id.S,flash_otp.S} dif/{sgold_display,sgold_bridge,sgold_pixels}.c dma/dma.c \
	      gpio/{gpio,clk32}.c i2c/sgold_light.c mmci/s1d13716_mmc.c)
	cfi+=(-DCFI_S66)
	platform+=(display/{display_sgold,ssd1286}.c power/updater_runs.c)
else
	hal+=(boot/{ebu.c,flash_id.S,flash_otp.S} dif/dif.c dma/dma.c i2c/i2c.c light/light.c gpio/gpio.c
		mmci/mmci.c pmic/{pmic,pmic_type}.c)
	platform+=(display/{display,panel_detect,jbt6k71,pd161971a,ssd1286,l2f50333t,s75_panels}.c)
fi
for s in "${hal[@]}"; do
	compile "hal/src/$s" "${hal_inc[@]}"
done
# The updater is one contiguous SRAM image. Use Thumb for the NOR state
# machines to fit the SRAM budget. The bus uses ARM CPSR instructions.
for s in hal/src/cfi/{cfi,cfi_amd}.c; do
	compile "$s" "${hal_inc[@]}" "${cfi[@]}" -mthumb
done
compile hal/src/cfi/cfi_bus.c "${hal_inc[@]}" "${cfi[@]}"
compile "$gen/board.c" "${hal_inc[@]}"
# newlib has no EMEDIUMTYPE; the value is NuttX's.
platform_inc+=(-DEMEDIUMTYPE=124)
for s in "${platform[@]}"; do
	compile "platform/$s" "${platform_inc[@]}"
done
compile os/bare/os.c -Ihal/include -I"$gen"
compile os/bare/vectors.S
compile os/updater/mem.c -Ihal/include -I"$gen"
compile "os/updater/$chip.c" "${platform_inc[@]}" -Ihal/src/boot
compile os/updater/main.c "${platform_inc[@]}" -Ihal/src/boot -Ilib/upd89/include -isystem third_party/miniz \
	"${miniz[@]}"
compile lib/upd89/src/upd89.c -Ilib/upd89/include
# Speed matters more than size where the update is unpacked.
compile third_party/miniz/miniz.c "${miniz[@]}" -O2 -w

"$cc" "${cflags[@]}" -nostdlib -T os/updater/updater.ld -Wl,--defsym,SDRAM_END="$sdram_end" \
	-Wl,--defsym,TABLE="$table" -Wl,--gc-sections \
	-Wl,-Map="$out/updater.map" "${objs[@]}" -lgcc -o "$out/updater.elf"
python3 tools/check_updater.py "$out/updater.elf" "$sdram_end"
arm-none-eabi-objcopy -O binary -j .text "$out/updater.elf" "$out/updater.bin.tmp"
cmp -s "$out/updater.bin.tmp" "$out/updater.bin" || cp "$out/updater.bin.tmp" "$out/updater.bin"
rm "$out/updater.bin.tmp"
python3 - "$out/updater.bin" "$out/updater.z" <<'PY'
import struct, sys, zlib
from pathlib import Path
program, out = Path(sys.argv[1]).read_bytes(), Path(sys.argv[2])
z = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
data = struct.pack('<I', len(program)) + z.compress(program) + z.flush()
if not out.is_file() or out.read_bytes() != data:
    out.write_bytes(data)
PY
