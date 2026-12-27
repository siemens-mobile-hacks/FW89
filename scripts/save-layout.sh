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

build_all() {
	"$python" tools/fw89.py build release debug --parallel "${SAVE_BUILDS:-2}"
}

build_all
before=$(cksum sdk/slots.txt)
$python tools/sdk/slots.py assign "${builds[@]/%//sdk/slots/slots.json}"
# The images have to be linked with the slots the file now has.
[ "$before" = "$(cksum sdk/slots.txt)" ] || build_all
$python tools/sdk/layout.py save "${builds[@]}"
git status --short sdk/slots.txt sdk/layout
