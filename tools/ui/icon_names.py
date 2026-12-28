# SPDX-License-Identifier: MIT
"""FW89's icons by name: the lines of assets/icons/phosphor/ICONS (doc/ui/README.md, "Adding an
icon"). An icon's line is its number in apps, so new ones go at the end."""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PHOSPHOR = ROOT / 'assets/icons/phosphor'
LIST = PHOSPHOR / 'ICONS'
WEIGHTS = ('bold', 'fill')
FIRST = {'bold': 0xE000, 'fill': 0xE100}  # the codepoint of icon 0
MAX = FIRST['fill'] - FIRST['bold']
ADD = 'tools/ui/add_icon.py'


def constant(name):
    return 'FW89_ICON_' + re.sub(r'[^A-Z0-9]', '_', name.upper())


def icon_names():
    names = [x.strip() for x in LIST.read_text().splitlines()]
    names = [x for x in names if x and not x.startswith('#')]
    twice = sorted({n for n in names if names.count(n) > 1})
    where = LIST.relative_to(ROOT)
    if twice:
        sys.exit(f'{where}: {", ".join(twice)}: there twice')
    if len(names) > MAX:
        sys.exit(f'{where}: {len(names)} icons; the icon fonts have room for {MAX} '
                 '(tools/ui/icon_names.py FIRST)')
    return names


def svg(name, weight):
    """The icon's drawing; ends with what to do when it is missing."""
    path = PHOSPHOR / weight / f'{name}-{weight}.svg'
    if not path.exists():
        sys.exit(f'{path.relative_to(ROOT)} is missing: run {ADD}, which fetches it')
    return path
