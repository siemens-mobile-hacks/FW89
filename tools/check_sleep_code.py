#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify that the code that runs while SDRAM refreshes itself uses no data memory.

  tools/check_sleep_code.py ELF

wait_6m5() (hal/src/boot/clock.c) and sleep_routine() (hal/src/sccu/sccu.c) run from SRAM with SDRAM
in self-refresh. A load from SRAM isn't safe there either: SRAM is mapped write-back like SDRAM, so
the line such a load brings into the D-cache can push out a changed one of SDRAM, and that write
finds SDRAM asleep (doc/sleep.md, "The SCCU sleep"). The emulator shows none of this, so the linked
code is checked: from the drain of the write buffer to the last device access, every load and store
must go to a device register, through a base the code itself makes from constants. The routines and the
page tables that map them (g_l1, g_l2) must be linked into SRAM, as a TLB miss reads the tables; the
device registers are sections of g_l1 (split() in os/nuttx/arch/pmb887x/pmb887x_mmu.c keeps them so).
The SGOLD's sgold_sleep_routine() (hal/src/sccu/sccu_sgold.c) runs from a copy in the ITCM: the same holds
for it, and no branch may leave it.
"""

import re
import subprocess
import sys

ROUTINES = ('wait_6m5', 'sleep_routine')
COPIED = ('sgold_sleep_routine',)
DEVICES = 0xF0000000
SRAM = range(0x80000, 0x98000)
TABLES = ('g_l1', 'g_l2')
COND = r'(?:eq|ne|cs|cc|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)'


def check(listing):
    """Errors in one routine's `objdump -d --no-show-raw-insn` listing."""
    code, words = [], {}
    for line in listing.splitlines():
        m = re.match(r'\s*([0-9a-f]+):\s+(\S+)\s*(.*?)\s*(?:[@;].*)?$', line)
        if not m:
            continue
        if m[2] == '.word':
            words[int(m[1], 16)] = int(m[3], 16)
        else:
            code.append((int(m[1], 16), m[2], m[3]))
    known, accesses, drained = {}, [], False
    for addr, op, args in code:
        if op == 'mcr' and re.search(r'cr7, cr10, \{4\}', args):
            drained = True
        reg = args.split(',')[0]
        memory = re.match(r'(ldr|str|ldm|stm|push|pop|ldc|stc|swp)', op)
        if memory:
            base = re.search(r'\[(\w+)(?:, #(-?\d+))?', args)
            value = None
            if base and base[1] == 'pc':
                value = addr + 8 + int(base[2] or 0)
            elif base and base[1] in known:
                value = known[base[1]] + int(base[2] or 0)
            if drained:
                accesses.append((addr, op, args, value is not None and value >= DEVICES))
            if op.startswith('ldr'):
                known.pop(reg, None)
                if op == 'ldr' and value in words:
                    known[reg] = words[value]
            continue
        imm = re.fullmatch(r'(\w+), #(-?\d+)', args)
        three = re.fullmatch(r'(\w+), (\w+), #(-?\d+)', args)
        if op == 'mov' and imm:
            known[reg] = int(imm[2]) & 0xFFFFFFFF
        elif op in ('orr', 'bic', 'add') and three and three[2] in known:
            a, b = known[three[2]], int(three[3]) & 0xFFFFFFFF
            known[reg] = a | b if op == 'orr' else a & ~b if op == 'bic' else (a + b) & 0xFFFFFFFF
        elif not re.match(rf'(?:tst|cmp|teq|cmn|b|bl|bx|mcr|nop|msr){COND}?$', op):
            known.pop(reg, None)
    last = max((i for i, a in enumerate(accesses) if a[3]), default=-1)
    if last < 0:
        return ['no device access after a drain of the write buffer']
    return [f'{addr:x}: {op} {args}: not a device register, with SDRAM asleep'
            for addr, op, args, ok in accesses[:last] if not ok]


def check_branches(listing):
    """Errors in a copied routine's listing: branches that leave it."""
    code = [(int(m[1], 16), m[2], m[3]) for m in re.finditer(r'^\s*([0-9a-f]+):\s+(\S+)[ \t]*([^\n]*)', listing, re.M)]
    inside = range(code[0][0], code[-1][0] + 1) if code else range(0)
    return [f'{addr:x}: {op} {args}: leaves the copied code' for addr, op, args in code
            if re.fullmatch(rf'(?:b|bl|blx){COND}?', op) and (m := re.match(r'([0-9a-f]+) <', args))
            and int(m[1], 16) not in inside]


def check_places(symbols):
    """Errors in `nm` output: what the code needs while SDRAM is asleep but isn't in SRAM."""
    at = {}
    for line in symbols.splitlines():
        f = line.split()
        if len(f) == 3 and f[2] in ROUTINES + COPIED + TABLES:
            at.setdefault(f[2], []).append(int(f[0], 16))
    if not any(name in at for name in ROUTINES + COPIED):
        return []
    # A static of another file may share a table's name.
    errors = [f'{name}: not in SRAM' for name in TABLES if not any(a in SRAM for a in at.get(name, []))]
    return errors + [f'{name}: at {a:#x}, not in SRAM' for name in ROUTINES for a in at.get(name, [])
                     if a not in SRAM]


def main():
    elf = sys.argv[1]
    failed = False
    symbols = subprocess.run(['arm-none-eabi-nm', elf], check=True, capture_output=True, text=True).stdout
    for e in check_places(symbols):
        print(f'check_sleep_code: {e}', file=sys.stderr)
        failed = True
    for name in ROUTINES + COPIED:
        listing = subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', f'--disassemble={name}',
                                  elf], check=True, capture_output=True, text=True).stdout
        if f'<{name}>:' not in listing:
            continue  # an image without this sleep
        for e in check(listing) + (check_branches(listing) if name in COPIED else []):
            print(f'check_sleep_code: {name}: {e}', file=sys.stderr)
            failed = True
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
