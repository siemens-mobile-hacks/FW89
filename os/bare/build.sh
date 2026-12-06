#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Builds the bare-metal first-light image of task T1.3 until T2.2's build replaces it.
# Usage: os/bare/build.sh el71|s75
# Output: build/<board>/fw89-bare.elf and build/<board>/fw89-bare.img (header filled in by
# fw89img mkimage); board data from boardgen in build/<board>/gen/.
set -euo pipefail
cd "$(dirname "$0")/../.."

if [ $# -ne 1 ]; then
	echo "usage: $0 el71|s75" >&2
	exit 2
fi
board=$1
out=build/$board
obj=$out/bare
mkdir -p "$obj"

python3 tools/boardgen/boardgen.py --board "$board" --out "$out/gen" >/dev/null

cc=arm-none-eabi-gcc
cflags=(-mcpu=arm926ej-s -marm -mfloat-abi=soft -std=c17 -O2 -g -ffreestanding -fno-common
	-ffunction-sections -fdata-sections -fno-tree-loop-distribute-patterns
	-Wall -Wextra -Werror -MMD)
# Register headers are on the path for hal/ only (architecture section 2, hal/regs/pmb887x.h).
# boardgen's directory comes before the bsp's gen/, which has a board.h of its own.
hal_inc=(-Ihal/include -I"$out/gen" -Ihal/regs -Ithird_party/bsp/lib/gen)
os_inc=(-Ihal/include -I"$out/gen")

hal_src=(hal/src/boot/head.S hal/src/boot/boot.c hal/src/boot/wdt.c hal/src/boot/clock.c
	hal/src/boot/ebu.c hal/src/boot/hwid.c hal/src/stm/stm.c hal/src/usart/usart.c)
os_src=(os/bare/main.c os/bare/os.c)

objs=()
compile() {
	local src=$1
	shift
	local o=$obj/${src//\//_}.o
	"$cc" "${cflags[@]}" "$@" -c "$src" -o "$o"
	objs+=("$o")
}
for s in "${hal_src[@]}"; do
	compile "$s" "${hal_inc[@]}"
done
for s in "${os_src[@]}"; do
	compile "$s" "${os_inc[@]}"
done

"$cc" "${cflags[@]}" -nostdlib -T os/bare/fw89-bare.ld -Wl,--gc-sections \
	-Wl,-Map="$out/fw89-bare.map" "${objs[@]}" -lgcc -o "$out/fw89-bare.elf"

tools/fw89img/fw89img mkimage --flashmap "$out/gen/flashmap.json" --elf "$out/fw89-bare.elf" \
	--out "$out/fw89-bare.img"
