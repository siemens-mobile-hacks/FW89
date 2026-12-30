#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Records where the images have everything, in sdk/slots.txt and sdk/layout/, so that the next
# version keeps it there and an update rewrites little of a phone's flash (doc/image-layout.md).
# Run on main after a merge; commit what it changes. SAVE_BUILDS: builds at once (default 2).

set -euo pipefail
cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"

python=.venv/bin/python
images=(sgold2-240x320 sgold2-132x176 sgold)
builds=()
for image in "${images[@]}"; do builds+=("build/$image"); done

build_all() {
	"$python" tools/fw89.py build firmware --parallel "${SAVE_BUILDS:-2}"
}

if [[ -n "${FW89_LAYOUT_DIR:-}" ]]; then
	echo "save-layout: unset FW89_LAYOUT_DIR to use the repository layouts" >&2
	exit 1
fi
build_all
before=$(cksum sdk/slots.txt)
$python tools/sdk/slots.py assign "${builds[@]/%//sdk/slots/slots.json}"
# The images have to be linked with the slots the file now has.
[ "$before" = "$(cksum sdk/slots.txt)" ] || build_all
$python tools/sdk/layout.py save "${builds[@]}"
$python tools/sdk/update_cost.py --save "${builds[@]}"
git status --short sdk/slots.txt sdk/layout
