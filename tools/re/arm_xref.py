#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Raw (untrusted, read only) scan of a fullflash for ARM BL/B instructions whose target is the
given address.  tools/re/arm_xref.py FILE lo hi TARGET..."""
import struct, sys
f, lo, hi = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16)
d = open(f, 'rb').read(); B = 0xA0000000
tg = {int(t, 16) for t in sys.argv[4:]}
for a in range(lo, hi, 4):
    x = struct.unpack('<I', d[a - B:a - B + 4])[0]
    if (x & 0x0E000000) != 0x0A000000: continue
    off = x & 0xFFFFFF
    if off & 0x800000: off -= 1 << 24
    t = a + 8 + off * 4
    if t in tg: print(f'{a:08X} -> {t:08X} {"BL" if x & 0x01000000 else "B"}')
