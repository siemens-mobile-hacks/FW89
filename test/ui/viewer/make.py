#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes the viewer's sample files (test/ui/viewer.walk, test/emu/viewer_test.py) into a folder:
the committed ones next to this script by default. All are made here, from nothing but this
script, so they can be committed: a UTF-8 text with Cyrillic, tabs and long lines, the same
Russian text in Windows-1251, UTF-16LE with its BOM, and binary data."""
import argparse
import os

RU = [
    "Съешь же ещё этих мягких французских булок, да выпей чаю.",
    "Широкая электрификация южных губерний даст мощный толчок подъёму сельского хозяйства.",
    "№ 5: «ёлка» — это тоже текст в Windows-1251.",
]

EN = [
    "FW89 text viewer",
    "",
    "This file is UTF-8. Lines wrap at the screen's width, at a space when there is one,",
    "and long words are cut: Pneumonoultramicroscopicsilicovolcanoconiosis.",
    "\tA tab goes to the next stop of four spaces.",
    "Кириллица: " + RU[0],
]


def readme() -> bytes:
    lines = list(EN)
    for i in range(1, 61):
        lines.append(f"Line {i:02d}: the quick brown fox jumps over the lazy dog.")
    lines.append("The end.")
    return ("\n".join(lines) + "\n").encode("utf-8")


def cp1251() -> bytes:
    return ("\r\n".join(RU + [""] + [f"Строка {i}" for i in range(1, 21)]) + "\r\n").encode("cp1251")


def utf16() -> bytes:
    text = "UTF-16LE with a BOM\nПривет, мир\n日本語のテキスト\n"
    return b"\xff\xfe" + text.encode("utf-16-le")


def binary() -> bytes:
    out = bytearray(b"FW89\x00\x01\x02\x03viewer sample\x00")
    out += bytes(range(256))
    seed = 89
    for _ in range(700):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        out.append(seed >> 16 & 0xFF)
    return bytes(out)


FILES = {
    "readme.txt": readme,
    "cp1251.txt": cp1251,
    "utf16.txt": utf16,
    "data.dat": binary,
}


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", default=os.path.dirname(os.path.abspath(__file__)))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    for name, make in FILES.items():
        with open(os.path.join(args.out, name), "wb") as f:
            f.write(make())


if __name__ == "__main__":
    main()
