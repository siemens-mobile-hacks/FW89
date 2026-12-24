#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks colour schemes: .7cscheme files, or the built-in ones without arguments.

  tools/ui/theme_check.py [FILE.7cscheme ...]

Prints unknown tokens and pairs of colours with little contrast. The exit status is 1 when a file
is not a valid scheme or a built-in one is hard to read.
"""
import argparse
import sys
from pathlib import Path

from theme_model import low_contrast, resolve, schemes, user_palettes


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
    sys.exit(bad)


if __name__ == '__main__':
    main()
