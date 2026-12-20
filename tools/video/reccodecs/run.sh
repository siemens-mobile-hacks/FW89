#!/bin/sh
# SPDX-License-Identifier: MIT
# The recording-codec comparison end to end (D140, amendment "recording codecs compared"), in
# WORK (default tmp/reccodecs; a few GB with the qemu build): fetch, build, the 14 sequences,
# about 1100 encoder runs on the ARM926 under qemu-arm (two minutes on 32 cores), and the
# matched-quality summary in WORK/analysis.txt.
#   tools/video/reccodecs/run.sh [WORK]
set -e
T=$(cd "$(dirname "$0")" && pwd)
W=${1:-$T/../../../tmp/reccodecs}
mkdir -p "$W"
"$T/fetch.sh" "$W"
"$T/build.sh" "$W"
python3 -I "$T/gen_seqs.py" "$W/dl/derf" "$W/seq"
rm -f "$W/runs.jsonl"
python3 -I "$T/eval.py" "$W" "$W/runs.jsonl" > "$W/eval.log" 2>&1
python3 -I "$T/analyse.py" "$W/runs.jsonl" | tee "$W/analysis.txt"
