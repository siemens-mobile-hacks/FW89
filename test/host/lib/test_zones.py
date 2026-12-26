#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""lib/zones' changes up to 2060 (test_zones.c) against Python's zoneinfo: test_zones.py TEST"""
import subprocess
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path
from zoneinfo import ZoneInfo

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'lib/zones'))
import zones  # noqa: E402

EPOCH = datetime(1970, 1, 1, tzinfo=timezone.utc)


def offset(zone, minute):
    return int((EPOCH + timedelta(minutes=minute)).astimezone(zone).utcoffset().total_seconds() // 60)


def main():
    names = dict(line.split() for line in zones.REGIONS.split('\n') if line)
    changes = {}
    for line in subprocess.run([sys.argv[1]], check=True, capture_output=True,
                               text=True).stdout.splitlines():
        name, *numbers = line.split()
        changes.setdefault(name, []).append([int(n) for n in numbers])
    failures = 0
    for name, tz in names.items():
        zone, rows = ZoneInfo(tz), changes[name]
        for minute, before, after in rows[1:]:
            if (before, after) != (offset(zone, minute - 1), offset(zone, minute)):
                print(f'{name}: {EPOCH + timedelta(minutes=minute)}: {before} to {after}')
                failures += 1
        # Between the changes nothing may move: every sixth hour, the offset of the last change.
        i = 0
        for minute in range(rows[0][0], rows[0][0] + 34 * 366 * 1440, 360):
            while i + 1 < len(rows) and rows[i + 1][0] <= minute:
                i += 1
            if offset(zone, minute) != rows[i][2]:
                print(f'{name}: {EPOCH + timedelta(minutes=minute)}: {rows[i][2]}, not '
                      f'{offset(zone, minute)}')
                failures += 1
                break
    sys.exit(f'{failures} differences' if failures else 0)


if __name__ == '__main__':
    main()
