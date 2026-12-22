#!/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
if [[ ${1:-} == history ]]; then
    phone=${2:-"$here/dmesg.log"}
    if [[ ! -f "$phone" ]]; then
        echo "Use bash run.sh history /path/to/phone/dmesg.log" >&2
        exit 1
    fi
    if [[ -n ${3:-} ]]; then
        python3 "$here/check-history.py" "$phone" < "$3"
    else
        journalctl _TRANSPORT=kernel --no-pager -o short-iso | python3 "$here/check-history.py" "$phone"
    fi
else
    exec python3 "$here/s75_usb.py" "$@"
fi
