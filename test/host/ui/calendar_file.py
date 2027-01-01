#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A full calendar for test/ui/calendar.walk: calendar_file.py FILE (apps/organizer/events.h)."""

import datetime
import pathlib
import struct
import sys

LIMIT = 64
YEARLY = 4


def record(day, repeat, title):
    number = (day - datetime.date(1900, 1, 1)).days
    return struct.pack("<ihB97shH", number, -1, repeat, title.encode(), -1, 0)


today = datetime.date(2026, 12, 6)
events = [record(today - datetime.timedelta(days=1 + i), 0, f"Past {i}") for i in range(20)]
events.append(record(today - datetime.timedelta(days=400), YEARLY, "Every year"))
events += [record(today + datetime.timedelta(days=i), 0, f"To come {i}") for i in range(LIMIT - 21)]
path = pathlib.Path(sys.argv[1])
path.parent.mkdir(parents=True, exist_ok=True)
path.write_bytes(b"".join(events))
