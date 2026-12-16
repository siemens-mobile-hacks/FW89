#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Raw ARM scan of a fullflash (untrusted, read only): literal-pool words in [lo,hi] and the ARM/Thumb
instructions that load them.  tools/re/arm_scan.py FILE lo hi"""
import struct, sys
f, lo, hi = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16)
d = open(f, 'rb').read()
B = 0xA0000000
def w(a): return struct.unpack('<I', d[a - B:a - B + 4])[0]
print('words:', ' '.join(f'{a:08X}={w(a):08X}' for a in range(lo, hi, 4)))
# ARM ldr rX,[pc,#imm] : 0xE59FXFFF ; Thumb-2 32-bit ldr rX,[pc,#imm] and tbb/tbh not handled
for a in range(lo - 0x4000, lo, 4):
    x = w(a)
    if (x & 0x0F1F0000) == 0x051F0000 and (x >> 28) in (0, 0xE):
        t = a + 8 + (x & 0xFFF)
        if lo <= t < hi: print(f'  ARM {a:08X} ldr r{(x >> 12) & 15}, [{t:08X}]')
