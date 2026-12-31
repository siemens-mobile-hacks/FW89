#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The icons that FW89 draws at the hero size, read from the sources (doc/ui/README.md, "Adding an
icon"). The image has only these that large; the icons package has the others.

  tools/ui/large_icons.py --list          prints them, with the places that use them
  tools/ui/large_icons.py --out FILE      writes them for the font tools, one "name weight" a line;
                                          the file stays as it is when nothing changed
  tools/ui/large_icons.py --check         fails when a use can't be read

A use is a call in ui/ or apps/ of a function below that takes an icon. Its icon may be a constant, a
choice between some (?:), and either with FW89_ICON_FILL. Any other one is named in
assets/icons/large.toml.
"""

import argparse
import re
import sys
import tomllib
from pathlib import Path

from icon_names import ADD, FIRST, LIST, ROOT, WEIGHTS, constant, icon_names

CHOSEN = ROOT / 'assets/icons/large.toml'
# Function: the argument with the icon, and the one with its size (None: always large).
CALLS = {'fw89_screen_set_empty_message': (1, None), 'ui_empty_build': (1, None), 'fw89_panel_add_icon': (3, 4),
         'ui_icon': (1, 2), 'ui_icon_own': (1, 2)}
SMALLER = re.compile(r'(?:FW89_ICON_SIZE|UI_IS)_(?!(?:HERO|LARGE)\b)\w+')


class Unread(Exception):
    pass


def plain(text):
    """The source without comments, and with empty strings; every line keeps its number."""
    def sub(m):
        t = m.group(0)
        return '\n' * t.count('\n') + ('""' if t[0] == '"' else '0' if t[0] == "'" else ' ')
    return re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'', sub, text,
                  flags=re.S)


def split(text, seps):
    """TEXT cut at the separators that are in no brackets: [(the separator before it, part)]."""
    out, depth, at, before = [], 0, 0, ''
    for i, ch in enumerate(text):
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
        elif ch in seps and depth == 0:
            out.append((before, text[at:i]))
            at, before = i + 1, ch
    return out + [(before, text[at:])]


def arguments(text, start):
    """The arguments of the call whose bracket opens at START."""
    depth = 0
    for i in range(start, len(text)):
        depth += {'(': 1, ')': -1}.get(text[i], 0)
        if depth == 0:
            return [' '.join(p.split()) for _, p in split(text[start + 1:i], ',')]
    return []


def choices(expr):
    """The values EXPR can have: itself, or those of a ?: choice."""
    expr = expr.strip()
    while expr.startswith('(') and split(expr, '?|&+-*/<>=, ') == [('', expr)]:
        expr = expr[1:-1].strip()
    question = split(expr, '?')
    if len(question) == 1:
        return [expr]
    rest = expr[len(question[0][1]) + 1:]
    depth, at = 0, 0
    for sep, part in split(rest, '?:'):
        depth += {'?': 1, ':': -1}.get(sep, 0)
        if depth < 0:
            break
        at += len(part) + bool(sep)
    return choices(rest[:at]) + choices(rest[at + 1:])


def values(expr, names):
    """What an icon's expression can be: {(name or None, filled)}."""
    out = set()
    for one in choices(expr):
        either = [p for _, p in split(one, '|')]
        if len(either) > 1:
            got = {(None, False)}
            for p in either:
                got = {(a or b, f or g) for a, f in got for b, g in values(p, names)}
        elif one in names:
            got = {(names[one], False)}
        elif one in ('0', 'FW89_ICON_NONE', 'FW89_ICON_FILL'):
            got = {(None, one == 'FW89_ICON_FILL')}
        else:
            raise Unread
        out |= got
    return out


def is_smaller(size):
    return all(SMALLER.fullmatch(c) for c in choices(size))


def sources():
    return sorted(p for d in ('ui', 'apps') for p in (ROOT / d).rglob('*.c'))


def scan():
    """({(name, weight): [place]}, [message])."""
    names = {constant(n): n for n in icon_names()}
    chosen = tomllib.loads(CHOSEN.read_text())['use']
    known = set(names.values())
    used, bad, left = {}, [], set(chosen)
    call = re.compile(r'(?<![\w.>])(' + '|'.join(CALLS) + r')\s*\(')
    for path in sources():
        text = plain(path.read_text())
        rel = path.relative_to(ROOT).as_posix()
        uses = [(m.start(), arguments(text, m.end() - 1), *CALLS[m.group(1)])
                for m in call.finditer(text)]
        # An element drawn large may get another icon later.
        if any(icon == 3 and len(args) > 4 and not is_smaller(args[4])
               for _, args, icon, _ in uses):
            uses += [(m.start(), arguments(text, m.end() - 1), 2, None)
                     for m in re.finditer(r'\bfw89_element_set_icon\s*\(', text)]
        for start, args, icon, size in uses:
            # A definition or a declaration has types.
            if len(args) <= icon or re.search(r'\bfw89_screen \*|\blv_obj_t \*', args[0]):
                continue
            if size is not None and is_smaller(args[size]):
                continue
            place = f'{rel}:{text.count(chr(10), 0, start) + 1}'
            key = f'{rel}: {args[icon]}'
            try:
                icons = {(n, WEIGHTS[f]) for n, f in values(args[icon], names) if n}
            except Unread:
                new = [c for c in re.findall(r'\bFW89_ICON_\w+', args[icon])
                       if c not in names and c not in ('FW89_ICON_FILL', 'FW89_ICON_NONE')]
                if new:
                    bad.append(f'{place}: {", ".join(new)}: not an icon of FW89 yet: run {ADD} with '
                               'its name')
                    continue
                if key not in chosen:
                    bad.append(f'{place}: which icon "{args[icon]}" is can\'t be read from the source. Add '
                               f'it to [use] in {CHOSEN.relative_to(ROOT)}:\n'
                               f'    "{key}" = ["the-icon"]    # every one it can be; '
                               '"the-icon fill" for the filled one')
                    continue
                left.discard(key)
                icons = set()
                for entry in chosen[key]:
                    name, _, weight = entry.partition(' ')
                    if name not in known or weight not in ('', *WEIGHTS):
                        bad.append(f'{CHOSEN.relative_to(ROOT)}: "{key}": "{entry}" isn\'t an icon of '
                                   f'{LIST.relative_to(ROOT)}, with " fill" or nothing after it')
                        continue
                    icons.add((name, weight or 'bold'))
            for i in icons:
                used.setdefault(i, []).append(place)
    bad += [f'{CHOSEN.relative_to(ROOT)}: "{key}": no source has this use now; remove the line'
            for key in sorted(left)]
    return used, bad


def used_or_exit():
    used, bad = scan()
    if bad:
        sys.exit('\n'.join(f'large_icons: {b}' for b in bad))
    return used


def codepoints(path):
    """The icon font's codepoints of an --out file, sorted."""
    names = icon_names()
    return sorted(FIRST[w] + names.index(n) for n, w in
                  (line.split() for line in path.read_text().splitlines()))


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    what = p.add_mutually_exclusive_group(required=True)
    what.add_argument('--list', action='store_true')
    what.add_argument('--check', action='store_true')
    what.add_argument('--out', type=Path)
    a = p.parse_args()
    used = used_or_exit()
    if a.list:
        for (name, weight), places in sorted(used.items()):
            print(f'{name + " " + weight:28} {", ".join(places)}')
    if a.out:
        text = ''.join(f'{n} {w}\n' for n, w in sorted(used))
        if not a.out.exists() or a.out.read_text() != text:
            a.out.parent.mkdir(parents=True, exist_ok=True)
            a.out.write_text(text)


if __name__ == '__main__':
    main()
