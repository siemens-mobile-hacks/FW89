#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Every image FW89 builds, in one list: tools/fw89.py build, scripts/check.sh, tools/kit.py and
scripts/save-layout.sh take theirs from here (doc/development.md, "Building FW89").

  tools/targets.py PHONE...   the images of these phones, a line each for scripts/check.sh:
                              PHONE <tab> WHAT <tab> NEED <tab> ARGUMENTS of tools/fw89.py build
"""
import sys
from collections import namedtuple

MAIN = ('el71', 'e71', 's75', 's68', 'c81')
SGOLD = ('s66', 's65', 'sp65', 'cx65', 'cx70', 'm65', 'c65', 'c6v', 'c72', 'sl65', 'c75', 'me75', 'cf75', 'cx75',
         'm75', 'sk65')
SGOLD_IMAGE = 'sgold-132x176'
SHARED = {'el71': 'sgold2-240x320', 'e71': 'sgold2-240x320', 's75': 'sgold2-132x176', 's68': 'sgold2-132x176',
          'c81': 'sgold2-132x176'}

# what: its name in check.sh's output; need: the row of check.sh's NEEDED_BY; output: what it
# makes, the same for two phones of one image; sets: the words of "fw89.py build" that include it.
Target = namedtuple('Target', 'phone what need output args sets')
SETS = ('release', 'debug', 'ram', 'bringup')

_MAIN = (
    ('ram-debug', ('--ram', '--debug'), 'ram'),
    ('bare', ('--config', 'bare'), 'bringup'),
    ('nsh', ('--config', 'nsh'), 'bringup'),
    ('release', (), 'release'),
    ('debug', ('--debug',), 'debug'),
    ('ram-bare', ('--config', 'bare', '--ram'), 'bringup'),
)
_SGOLD = (
    ('full', 'sgold-full', SGOLD_IMAGE, (), 'release'),
    ('full-debug', 'sgold-full-debug', SGOLD_IMAGE, ('--debug',), 'debug'),
    ('full-ram', 'sgold-full-ram', SGOLD_IMAGE, ('--ram',), 'ram'),
    ('shell', 'sgold-shell', 's66', (), 'bringup'),
    ('shell-ram', 'sgold-shell', 's66', ('--ram',), 'bringup'),
    ('bare', 'sgold-bare', 's66', ('--config', 'bare'), 'bringup'),
    ('nsh', 'sgold-nsh', 's66', ('--config', 'nsh', '--ram'), 'bringup'),
)


def targets(phones=MAIN + ('s66',)):
    """The images of these phones. The SGOLD phones have one application image: it is listed once,
    under the S66 if it is asked for, else under the first of them."""
    result = []
    sgold = [p for p in phones if p in SGOLD]
    for phone in phones:
        if phone in MAIN:
            for what, args, group in _MAIN:
                shared = what in ('release', 'debug')
                result.append(Target(phone, what, what, (SHARED[phone] if shared else phone, what),
                                     ('--board', phone, *args), (group,)))
        elif phone in SGOLD:
            if phone != ('s66' if 's66' in sgold else sgold[0]):
                continue
            for what, need, board, args, group in _SGOLD:
                if phone == 's66' or board == SGOLD_IMAGE:
                    result.append(Target(phone, what, need, (board, what), ('--board', board, *args), (group,)))
        else:
            raise ValueError(f'no phone {phone}')
    return result


def chosen(sets, phones=MAIN + ('s66',)):
    """The images of these sets ('all': every one), each once."""
    unknown = set(sets) - {*SETS, 'all'}
    if unknown:
        raise ValueError(f'no set {", ".join(sorted(unknown))}; there are {", ".join(SETS)}, all')
    return list({t.output: t for t in reversed(targets(phones))
                 if 'all' in sets or set(sets) & set(t.sets)}.values())[::-1]


if __name__ == '__main__':
    for t in targets(sys.argv[1:]):
        print(t.phone, t.what, t.need, ' '.join(t.args), sep='\t')
