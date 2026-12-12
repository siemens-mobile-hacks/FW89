#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""For each interpreter template entry in an ELF: the lines the emulator's memory model
(target/arm/tcg/translate.c arm9e_set_fetch_cycles) counts for a TB starting there (up to its
first "jump" by arm9e_is_jump, or the 1 KiB page end), against the lines to the template's own
first indirect jump (ldr pc / mov pc / ldm pc)."""
import subprocess
import sys

elf = sys.argv[1]
out = subprocess.run(['arm-none-eabi-nm', '-n', elf], capture_output=True, text=True).stdout
syms = []
for line in out.splitlines():
    p = line.split()
    if len(p) == 3 and p[2].startswith('bc_impl_') and p[2].endswith('_internal'):
        syms.append((int(p[0], 16), p[2][8:-9]))
lo = min(a for a, _ in syms)
hi = max(a for a, _ in syms) + 4096
data = subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', '--only-section=.text', elf,
                       '/dev/stdout'], capture_output=True).stdout
text_start = int(subprocess.run(['arm-none-eabi-objdump', '-h', elf], capture_output=True,
                                text=True).stdout.split('.text')[1].split()[2], 16)


def word(a):
    o = a - text_start
    return int.from_bytes(data[o:o + 4], 'little')


def model_jump(i):
    return (i & 0xff000000) == 0xea000000 or (i & 0xfffffff0) == 0xe12fff10 or \
        i == 0xe1a0f00e or (i & 0xffff8000) == 0xe8bd8000


def real_jump(i):
    if model_jump(i):
        return True
    if (i >> 28) != 0xe:
        return False
    if (i & 0x0c10f000) == 0x0410f000:  # ldr pc, [...]
        return True
    if (i & 0x0e108000) == 0x08108000:  # ldm ..., {pc}
        return True
    if (i & 0x0c00f000) == 0x0000f000 and ((i >> 21) & 0xf) not in (8, 9, 10, 11):  # dp to pc
        return True
    return False


rows = []
for a, name in syms:
    page_end = (a | 0x3ff) + 1
    pc = a
    while pc < page_end:
        i = word(pc)
        pc += 4
        if model_jump(i):
            break
    model = (pc - 1) // 32 - a // 32 + 1
    pc = a
    while pc < page_end:
        i = word(pc)
        pc += 4
        if real_jump(i):
            break
    real = (pc - 1) // 32 - a // 32 + 1
    rows.append((model, real, name))
for model, real, name in sorted(rows, reverse=True)[:int(sys.argv[2]) if len(sys.argv) > 2 else 30]:
    print(f'{model:3d} {real:3d} {name}')
print('mean model', sum(r[0] for r in rows) / len(rows), 'mean real', sum(r[1] for r in rows) / len(rows))
