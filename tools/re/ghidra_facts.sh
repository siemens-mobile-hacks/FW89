#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Read-only queries against an existing Ghidra project with its own headless Ghidra
# (no analysis, read-only; the project is never saved or modified).
#   tools/re/ghidra_facts.sh PROJECT_DIR PROJECT_NAME PROGRAM [FACTS_ARGS...]
# PROJECT_DIR holds NAME.gpr; PROGRAM is the bare program name (-process). FACTS_ARGS are the
# commands of tools/re/ghidra/Facts.java: funcs REGEX | decomp ADDR... | code ADDR... |
# disasm ADDR N | bytes ADDR N | xrefs ADDR | find HEX [START END]; several commands in one run
# are separated by --. Output: stdout, at most $FW89_RE_MAXLINES lines (default 3000).
# Ghidra's installation: $GHIDRA_DIR (default /workspace/ghidra-load/ghidra_12.1.3_DEV).
# Its HOME, temp files and the log go to $FW89_RE_STATE (default: a new directory under
# $TMPDIR), so nothing is written to the project directories or the user's Ghidra settings.
set -euo pipefail
[[ $# -ge 3 ]] || { sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
dir=$1; name=$2; prog=$3; shift 3
here=$(cd "$(dirname "$0")" && pwd)
state=${FW89_RE_STATE:-$(mktemp -d "${TMPDIR:-/tmp}/fw89-re-ghidra.XXXXXX")}
export HOME="$state/home" TMPDIR="$state"
export JAVA_TOOL_OPTIONS="-Duser.home=$HOME -Djava.io.tmpdir=$state"
export GHIDRA_MAXMEM=${GHIDRA_MAXMEM:-1500M}
mkdir -p "$HOME" "$state/logs"
log=$state/logs/$(basename "$dir")-$(date +%s).log
"${GHIDRA_DIR:-/workspace/ghidra-load/ghidra_12.1.3_DEV}/support/analyzeHeadless" "$dir" "$name" \
	-noanalysis -process "$prog" -readOnly \
	-scriptPath "$here/ghidra" -postScript Facts.java "$@" >"$log" 2>&1 || {
	grep -E "ERROR|Exception|locked|Lock" "$log" | head -20 >&2
	echo "headless Ghidra failed; see $log" >&2
	exit 1
}
# A println() of several lines carries the prefix on its first line only.
awk '/^INFO  Facts.java> / { on = 1 }
	on && /^ *\(GhidraScript\)[[:space:]]*$/ { next }
	on { sub(/^INFO  Facts.java> /, ""); sub(/ +\(GhidraScript\)[[:space:]]*$/, ""); sub(/[[:space:]]*$/, "")
		print; if (++n >= max) exit }' max="${FW89_RE_MAXLINES:-3000}" "$log"
echo "# log: $log" >&2
