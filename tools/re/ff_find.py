#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Search raw fullflashes (untrusted data, read only) for 32-bit little-endian word sequences.
usage: tools/re/ff_find.py FILE:BASEADDR ... -- w1 w2 ...
Words may be '0x..', decimal, or '?' (wildcard)."""
import sys, struct

args = sys.argv[1:]
files, words = [], []
i = 0
while i < len(args) and args[i] != '--':
    f, _, b = args[i].partition(':')
    files.append((f, int(b, 0)))
    i += 1
for w in args[i + 1:]:
    words.append(None if w == '?' else int(w, 0))
anchor = next((k for k, w in enumerate(words) if w is not None), None)
if anchor is None:
    sys.exit('ff_find: give at least one word that is not ?')
for f, base in files:
    data = open(f, 'rb').read()
    pats = [struct.pack('<I', w) if w is not None else None for w in words]
    pat = b''.join(p if p is not None else b'\x00\x00\x00\x00' for p in pats)
    mask = b''.join(b'\xff\xff\xff\xff' if p is not None else b'\x00\x00\x00\x00' for p in pats)
    hits, off = [], 4 * anchor
    big = int.from_bytes(mask, 'little')
    while True:
        off = data.find(pats[anchor], off)
        if off < 0:
            break
        start = off - 4 * anchor
        chunk = data[start:start + len(pat)]
        if len(chunk) == len(pat) and (int.from_bytes(chunk, 'little') & big) == (int.from_bytes(pat, 'little') & big):
            hits.append(base + start)
        off += 4
    print(f"{f.split('/')[-1]}: {len(hits)} hits: " + ' '.join(hex(h) for h in hits[:40]))
