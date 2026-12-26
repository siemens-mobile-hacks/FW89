#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes zones_table.c: the offset and the summer time rule of each region of lib/zones, from the build
host's IANA tzdata. The rule is the one a TZif file ends with (RFC 9636, "Footer"): what holds from
now on, not what held in the past.

  zones.py OUT
"""
import re
import sys
import zoneinfo
from pathlib import Path

# A region's place in this list is its number in the settings: add at the end, never move or remove.
# The ids have their names in assets/strings, [world].
REGIONS = """
utc Etc/UTC
moscow Europe/Moscow
london Europe/London
berlin Europe/Berlin
new_york America/New_York
tokyo Asia/Tokyo
los_angeles America/Los_Angeles
toronto America/Toronto
mexico_city America/Mexico_City
sao_paulo America/Sao_Paulo
paris Europe/Paris
istanbul Europe/Istanbul
cairo Africa/Cairo
johannesburg Africa/Johannesburg
dubai Asia/Dubai
delhi Asia/Kolkata
kathmandu Asia/Kathmandu
bangkok Asia/Bangkok
beijing Asia/Shanghai
seoul Asia/Seoul
sydney Australia/Sydney
auckland Pacific/Auckland
pago_pago Pacific/Pago_Pago
honolulu Pacific/Honolulu
marquesas Pacific/Marquesas
anchorage America/Anchorage
denver America/Denver
phoenix America/Phoenix
chicago America/Chicago
bogota America/Bogota
caracas America/Caracas
santiago America/Santiago
halifax America/Halifax
st_johns America/St_Johns
buenos_aires America/Argentina/Buenos_Aires
nuuk America/Nuuk
noronha America/Noronha
azores Atlantic/Azores
praia Atlantic/Cape_Verde
lisbon Europe/Lisbon
madrid Europe/Madrid
rome Europe/Rome
warsaw Europe/Warsaw
lagos Africa/Lagos
kyiv Europe/Kyiv
athens Europe/Athens
helsinki Europe/Helsinki
kaliningrad Europe/Kaliningrad
beirut Asia/Beirut
jerusalem Asia/Jerusalem
minsk Europe/Minsk
riyadh Asia/Riyadh
nairobi Africa/Nairobi
tehran Asia/Tehran
samara Europe/Samara
tbilisi Asia/Tbilisi
baku Asia/Baku
kabul Asia/Kabul
yekaterinburg Asia/Yekaterinburg
almaty Asia/Almaty
tashkent Asia/Tashkent
karachi Asia/Karachi
omsk Asia/Omsk
dhaka Asia/Dhaka
yangon Asia/Yangon
novosibirsk Asia/Novosibirsk
krasnoyarsk Asia/Krasnoyarsk
irkutsk Asia/Irkutsk
singapore Asia/Singapore
perth Australia/Perth
yakutsk Asia/Yakutsk
darwin Australia/Darwin
adelaide Australia/Adelaide
vladivostok Asia/Vladivostok
brisbane Australia/Brisbane
lord_howe Australia/Lord_Howe
magadan Asia/Magadan
noumea Pacific/Noumea
kamchatka Asia/Kamchatka
fiji Pacific/Fiji
chatham Pacific/Chatham
tongatapu Pacific/Tongatapu
kiritimati Pacific/Kiritimati
"""

NAME = r'(?:<[^>]+>|[A-Za-z]+)'
CHANGE = r'M(\d+)\.(\d)\.(\d)(?:/([-+\d:]+))?'
FOOTER = re.compile(rf'{NAME}([-+\d:]+)(?:{NAME}([-+\d:]+)?,{CHANGE},{CHANGE})?')


def minutes(text):
    sign = -1 if text.startswith('-') else 1
    hours, _, rest = text.lstrip('+-').partition(':')
    minute, _, second = rest.partition(':')
    if int(second or 0):
        raise ValueError(f'{text}: not whole minutes')
    return sign * (int(hours) * 60 + int(minute or 0))


def footer(name):
    for folder in zoneinfo.TZPATH:
        path = Path(folder) / name
        if path.is_file():
            return path.read_bytes().rsplit(b'\n', 2)[-2].decode()
    from importlib import resources  # the tzdata package, where the system has no zone files
    return (resources.files('tzdata.zoneinfo') / name).read_bytes().rsplit(b'\n', 2)[-2].decode()


def region(name):
    """(offset, summer offset, start, end), the changes as (month, week, weekday, minute)."""
    text = footer(name)
    m = FOOTER.fullmatch(text)
    if not m:
        raise ValueError(f'{name}: {text!r} is not a rule lib/zones knows')
    std = -minutes(m[1])
    if not m[3]:
        return std, std, (0, 0, 0, 0), (0, 0, 0, 0)
    ends = [(int(m[i]), int(m[i + 1]), int(m[i + 2]), minutes(m[i + 3] or '2')) for i in (3, 7)]
    return std, -minutes(m[2]) if m[2] else std + 60, *ends


def main():
    rows = [line.split() for line in REGIONS.split('\n') if line]
    out = ['/* SPDX-License-Identifier: MIT */', '#include "table.h"', '',
           'const struct zone zones_table[] = {']
    for zone, name in rows:
        std, summer, start, end = region(name)
        ends = ', '.join('{%d, %d, %d, %d}' % e for e in (start, end))
        out.append(f'\t{{"{zone}", {std}, {summer}, {ends}}},')
    Path(sys.argv[1]).write_text('\n'.join(out + ['};', f'const unsigned zones_table_count = {len(rows)};', '']))


if __name__ == '__main__':
    main()
