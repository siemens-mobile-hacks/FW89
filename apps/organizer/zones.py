#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compile a compact transition table from the build host's IANA tzdata."""
from datetime import datetime, timezone
from pathlib import Path
import sys
from zoneinfo import ZoneInfo

CITIES = {
    "utc": "Etc/UTC", "moscow": "Europe/Moscow", "london": "Europe/London",
    "berlin": "Europe/Berlin", "new_york": "America/New_York", "tokyo": "Asia/Tokyo",
    "los_angeles": "America/Los_Angeles", "toronto": "America/Toronto",
    "mexico_city": "America/Mexico_City", "sao_paulo": "America/Sao_Paulo",
    "paris": "Europe/Paris", "istanbul": "Europe/Istanbul",
    "cairo": "Africa/Cairo", "johannesburg": "Africa/Johannesburg",
    "dubai": "Asia/Dubai", "delhi": "Asia/Kolkata", "kathmandu": "Asia/Kathmandu",
    "bangkok": "Asia/Bangkok", "beijing": "Asia/Shanghai", "seoul": "Asia/Seoul",
    "sydney": "Australia/Sydney", "auckland": "Pacific/Auckland",
}


def transitions(zone):
    start = int(datetime(1970, 1, 1, tzinfo=timezone.utc).timestamp())
    stop = int(datetime(2101, 1, 1, tzinfo=timezone.utc).timestamp())

    def offset(epoch):
        return int(datetime.fromtimestamp(epoch, zone).utcoffset().total_seconds() // 60)

    before = offset(start)
    yield start, before
    for epoch in range(start + 86400, stop, 86400):
        after = offset(epoch)
        if after == before:
            continue
        lo, hi = epoch - 86400, epoch
        while hi - lo > 1:
            mid = (hi + lo) // 2
            if offset(mid) == before:
                lo = mid
            else:
                hi = mid
        yield hi, after
        before = after


with Path(sys.argv[1]).open("w") as out:
    print("/* SPDX-License-Identifier: MIT */", file=out)
    # Minutes since 1970 need 27 bits through 2100. Five bits select the UTC offset.
    offsets = []
    for city, name in CITIES.items():
        print(f"static const uint32_t tz_{city}[] = {{", file=out)
        for when, minutes in transitions(ZoneInfo(name)):
            if minutes not in offsets:
                offsets.append(minutes)
            assert len(offsets) <= 32 and when % 60 == 0 and when // 60 < 1 << 27
            print(f"    {(when // 60 << 5) | offsets.index(minutes)}u,", file=out)
        print("};", file=out)
    print("static const int16_t offsets[] = {" + ",".join(map(str, offsets)) + "};", file=out)
    print("static const struct city cities[] = {", file=out)
    for city in CITIES:
        print(f'    {{"world.{city}", tz_{city}, sizeof(tz_{city}) / sizeof(*tz_{city})}},', file=out)
    print("};", file=out)
