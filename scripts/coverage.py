#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reports the line coverage of lib/ from the gcov data of a host-test build.

Run after ctest on a build of test/host (check.sh tier 3 does). Uses gcov's JSON output, so it
needs only gcov (GCC 9 or later) and the standard library.

  scripts/coverage.py [--build build/host] [--uncovered] [--min PERCENT]

--min makes it fail below PERCENT; without it the report is informational (the T4.1 target is
80 %).
"""

import argparse
import json
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TARGET = 80.0


def gcov_json(gcda):
    out = subprocess.run(
        ["gcov", "--json-format", "--stdout", gcda.name],
        cwd=gcda.parent, capture_output=True, check=True).stdout
    # One JSON document per line when gcov gets several files; here it gets one.
    return [json.loads(line) for line in out.decode("utf-8").splitlines() if line.strip()]


def collect(build):
    lines = defaultdict(dict)  # source -> line -> count
    for gcda in sorted(build.rglob("*.gcda")):
        for doc in gcov_json(gcda):
            for f in doc["files"]:
                path = Path(f["file"])
                if not path.is_absolute():
                    path = (Path(doc["current_working_directory"]) / path).resolve()
                try:
                    rel = path.relative_to(REPO)
                except ValueError:
                    continue
                if rel.parts[0] != "lib":
                    continue
                for ln in f["lines"]:
                    n = ln["line_number"]
                    lines[rel][n] = lines[rel].get(n, 0) + ln["count"]
    return lines


def main():
    ap = argparse.ArgumentParser(description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", type=Path, default=REPO / "build" / "host")
    ap.add_argument("--uncovered", action="store_true", help="list the lines never run")
    ap.add_argument("--min", type=float, help="fail below this percentage")
    args = ap.parse_args()

    lines = collect(args.build.resolve())
    if not lines:
        print(f"coverage: no gcov data for lib/ under {args.build}; run ctest first")
        return 1

    per_lib = defaultdict(lambda: [0, 0])
    for rel, counts in sorted(lines.items()):
        run = sum(1 for c in counts.values() if c > 0)
        lib = rel.parts[1]
        per_lib[lib][0] += run
        per_lib[lib][1] += len(counts)
        if args.uncovered:
            missed = sorted(n for n, c in counts.items() if c == 0)
            if missed:
                print(f"  {rel}: {', '.join(map(str, missed))}")

    total_run = sum(v[0] for v in per_lib.values())
    total = sum(v[1] for v in per_lib.values())
    for lib, (run, n) in sorted(per_lib.items()):
        print(f"  lib/{lib:<10} {100.0 * run / n:5.1f} %  ({run}/{n} lines)")
    pct = 100.0 * total_run / total
    print(f"lib/ line coverage: {pct:.1f} % ({total_run}/{total} lines; target {TARGET:.0f} %)")
    if args.min is not None and pct < args.min:
        print(f"coverage: below the required {args.min:.1f} %")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
