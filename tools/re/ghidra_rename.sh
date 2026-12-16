#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Name identified stock functions in an existing Ghidra project and save it (AGENTS.md): the
# project's own headless Ghidra, no analysis.
#   tools/re/ghidra_rename.sh PROJECT_DIR PROJECT_NAME PROGRAM ADDR NAME [ADDR NAME...]
# PROGRAM is the bare program name. Check first that nobody else has the project open (a
# *.lock file next to the .gpr, `pgrep -af analyzeHeadless`); the es89 project is served by the
# GhidraMCP server on port 8080, whose rename_function and save_program tools are used for it.
set -euo pipefail
[[ $# -ge 5 && $(( $# % 2 )) -eq 1 ]] || { sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
dir=$1; name=$2; prog=$3; shift 3
if ls "$dir"/*.lock "$dir"/*.lck >/dev/null 2>&1; then
	echo "$dir is locked: another Ghidra has it open" >&2
	exit 1
fi
here=$(cd "$(dirname "$0")" && pwd)
state=${FW89_RE_STATE:-$(mktemp -d "${TMPDIR:-/tmp}/fw89-re-ghidra.XXXXXX")}
export HOME="$state/home" TMPDIR="$state"
export JAVA_TOOL_OPTIONS="-Duser.home=$HOME -Djava.io.tmpdir=$state"
export GHIDRA_MAXMEM=${GHIDRA_MAXMEM:-1500M}
mkdir -p "$HOME" "$state/logs"
log=$state/logs/$(basename "$dir")-rename-$(date +%s).log
"${GHIDRA_DIR:-/workspace/ghidra-load/ghidra_12.1.3_DEV}/support/analyzeHeadless" "$dir" "$name" \
	-noanalysis -process "$prog" -scriptPath "$here/ghidra" -postScript Rename.java "$@" >"$log" 2>&1 || {
	grep -E "ERROR|Exception|locked|Lock" "$log" | head -20 >&2
	echo "headless Ghidra failed; see $log" >&2
	exit 1
}
grep -E "Rename.java> |Save succeeded" "$log" | sed -E 's/^INFO  Rename.java> //; s/ +\(GhidraScript\)[[:space:]]*$//'
