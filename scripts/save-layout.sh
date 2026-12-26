#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Records where the images have everything, in sdk/slots.txt and sdk/layout/, so that the next
# version keeps it there and an update rewrites little of a phone's flash (doc/image-layout.md).
# Run on main after a merge; commit what it changes. SAVE_BUILDS: builds at once (default 2).

set -euo pipefail
cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"

python=.venv/bin/python
images=(sgold2-240x320 sgold2-132x176 sgold-132x176)
builds=()
for image in "${images[@]}"; do builds+=("build/$image" "build/$image-debug"); done
jobs=$(($(nproc) / ${SAVE_BUILDS:-2}))

build_all() {
	mkdir -p build
	printf '%s\n' "${images[@]/%/ }" "${images[@]/%/ --debug}" | FW89_INCREMENTAL=1 \
		xargs -P "${SAVE_BUILDS:-2}" -I{} bash -c \
		'set -- {}; log=build/save-layout-$1${2:-}.log
		'"$python"' tools/fw89.py build --board "$@" -j '"$jobs"' > "$log" 2>&1 || { echo "FAIL $*: $log"; exit 1; }'
}

build_all
before=$(cksum sdk/slots.txt)
$python tools/sdk/slots.py assign "${builds[@]/%//sdk/slots/slots.json}"
# The images have to be linked with the slots the file now has.
[ "$before" = "$(cksum sdk/slots.txt)" ] || build_all
$python tools/sdk/layout.py save "${builds[@]}"
git status --short sdk/slots.txt sdk/layout
