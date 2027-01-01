#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks colour schemes: .7cscheme files, or the built-in ones without arguments.

  tools/ui/theme_check.py [FILE.7cscheme ...]

Prints unknown tokens and pairs of colours with little contrast. The exit status is 1 when a file
is not a valid scheme, a built-in one is hard to read, or ui/ draws text or an icon in the accent's
fill colour (UI_C_ACCENT_SECONDARY is the one to read).
"""
import argparse
import re
import sys
from pathlib import Path

from theme_model import low_contrast, resolve, schemes, user_palettes


FILL_AS_TEXT = re.compile(r'\b(?:ui_label|ui_icon|\w+_text_color)\([^;]*\bUI_C_ACCENT\b')


def fill_as_text():
    for path in sorted((Path(__file__).resolve().parents[2] / 'ui').rglob('*.c')):
        text = path.read_text()
        for m in FILL_AS_TEXT.finditer(text):
            yield f'{path}:{text.count(chr(10), 0, m.end()) + 1}: UI_C_ACCENT for text or an icon'


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('files', nargs='*', type=Path)
    a = p.parse_args()
    bad = False
    for path in a.files:
        try:
            palettes, unknown = user_palettes(path.read_bytes())
        except (OSError, ValueError, RecursionError) as e:
            print(f'{path}: {e}', file=sys.stderr)
            bad = True
            continue
        for token in unknown:
            print(f'{path}: unknown token {token}')
        for mode, palette in palettes.items():
            for line in low_contrast(palette):
                print(f'{path}: {mode}: {line}')
        print(f'{path}: {", ".join(palettes)}')
    if not a.files:
        for ident, _, variants in schemes():
            for mode, (roots, overrides) in variants.items():
                for line in low_contrast(resolve(roots, overrides)):
                    print(f'{ident}/{mode}: {line}')
                    # FW89's own look was approved as it is (D21).
                    bad |= ident != 'builtin.fw89'
        for line in fill_as_text():
            print(line)
            bad = True
    sys.exit(bad)


if __name__ == '__main__':
    main()
