#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Disassemble a range of a raw fullflash image (read only) with arm-none-eabi-objdump.
#   tools/re/dis.sh FILE LO HI [thumb]
# LO and HI are flash addresses (0xA0xxxxxx). The bytes go to a temporary file, never to
# the repository.
set -euo pipefail
[[ $# -ge 3 ]] || { sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
f=$1; lo=$(( $2 - 0xA0000000 )); hi=$(( $3 - 0xA0000000 )); n=$(( hi - lo ))
chunk=$(mktemp "${TMPDIR:-/tmp}/fw89-re-chunk.XXXXXX.bin")
trap 'rm -f "$chunk"' EXIT
dd if="$f" of="$chunk" bs=1 skip=$lo count=$n status=none
opt="-m arm"
[[ ${4:-} == thumb ]] && opt="-m arm -M force-thumb"
arm-none-eabi-objdump -D -b binary $opt --adjust-vma="$2" "$chunk" | tail -n +8
