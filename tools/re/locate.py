#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Locate a byte range of one stock (untrusted, read only) in the others and count equal halfwords.
usage: tools/re/locate.py SRCFILE lo hi DSTFILE..."""
import sys
s = open(sys.argv[1], 'rb').read(); lo = int(sys.argv[2], 16); hi = int(sys.argv[3], 16)
fb = s[lo - 0xA0000000:hi - 0xA0000000]
for f in sys.argv[4:]:
    d = open(f, 'rb').read()
    # anchors of 12 bytes, skipping address-like words
    best = None
    for off in range(0, len(fb) - 12, 8):
        c = fb[off:off + 12]
        if c[1::4].count(0xA0) or c.count(0) > 3: continue
        p = d.find(c)
        if p < 0: continue
        cand = p - off
        same = sum(1 for i in range(0, len(fb) - 1, 2) if fb[i:i + 2] == d[cand + i:cand + i + 2])
        if best is None or same > best[1]: best = (cand, same)
    print(f"  {f.split('/')[-1]}: " + (f"@{hex(0xA0000000 + best[0])} {best[1]}/{len(fb) // 2} hw" if best else "not found"))
