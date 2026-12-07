#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes an assembler file that carries the given files and a table of them for
services/init/src/ram_samples.c: `ram_samples[]` of {name, data, size}, ended by a NULL name.
Used by RAM-boot builds with --samples (doc/ramboot.md)."""
import argparse
from pathlib import Path


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--out', required=True, type=Path)
    p.add_argument('files', nargs='+', type=Path)
    a = p.parse_args()
    lines = ['\t.section .rodata.ram_samples, "a"', '\t.balign 4']
    for i, f in enumerate(a.files):
        path = str(f.resolve()).replace('\\', '\\\\').replace('"', '\\"')
        lines += [f'sample_{i}:', f'\t.incbin "{path}"', f'sample_{i}_end:',
                  f'name_{i}:', f'\t.asciz "{f.name}"', '\t.balign 4']
    lines += ['\t.global ram_samples', 'ram_samples:']
    for i in range(len(a.files)):
        lines += [f'\t.word name_{i}, sample_{i}, sample_{i}_end - sample_{i}']
    lines += ['\t.word 0, 0, 0', '\t.section .note.GNU-stack, "", %progbits', '']
    a.out.write_text('\n'.join(lines))


if __name__ == '__main__':
    main()
