#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes an assembler file that carries the given files and a table of them, `SYMBOL[]` of
{name, data, size} ended by a NULL name: ram_samples for services/init/src/ram_samples.c (RAM-boot
builds with --samples), ram_java_lib for src/ram_java.c (every RAM-boot build with Java;
doc/ramboot.md)."""
import argparse
from pathlib import Path


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--out', required=True, type=Path)
    p.add_argument('--symbol', default='ram_samples')
    p.add_argument('files', nargs='+', type=Path)
    a = p.parse_args()
    s = a.symbol
    lines = [f'\t.section .rodata.{s}, "a"', '\t.balign 4']
    for i, f in enumerate(a.files):
        path = str(f.resolve()).replace('\\', '\\\\').replace('"', '\\"')
        lines += [f'{s}_{i}:', f'\t.incbin "{path}"', f'{s}_{i}_end:',
                  f'{s}_name_{i}:', f'\t.asciz "{f.name}"', '\t.balign 4']
    lines += [f'\t.global {s}', f'{s}:']
    for i in range(len(a.files)):
        lines += [f'\t.word {s}_name_{i}, {s}_{i}, {s}_{i}_end - {s}_{i}']
    lines += ['\t.word 0, 0, 0', '\t.section .note.GNU-stack, "", %progbits', '']
    a.out.write_text('\n'.join(lines))


if __name__ == '__main__':
    main()
