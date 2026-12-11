#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fails if a RAM-boot ELF contains a routine that can program, erase or reconfigure the flash.

  tools/ramboot/check_flash_free.py ELF

RAM-boot images must leave the phone's flash unchanged (doc/ramboot.md, D38). Their build leaves
the NOR driver (hal/src/cfi) and the flash map's writer (platform/flashmap) out; this check reads
the linked symbol table and refuses the image if any of them, or anything else that sends flash
commands, is in it anyway. tools/fw89.py build --ram runs it after the link.

One routine may send flash commands: hal_boot_flash_id (hal/src/boot/flash_id.S), the read-only
ID probe that D38's amendment of 2026-12-10 allows. Its disassembly must store nothing but CFI
Query (0x98), Read Identifier (0x90) and Read Array (0xFF): every store a strh directly after
the mov of one of them into the stored register, no other store, no call, no branch out of the
routine and no other instruction than the probe needs. Any program, erase, lock or
configuration command in it, or anything the check can't prove to be one of the three, fails.
"""

import re
import subprocess
import sys
from pathlib import Path

# Symbol names (regular expressions, whole name) that must not be in a RAM-boot image.
DENIED = [
    r'hal_cfi_\w+',            # the NOR driver: probe, program, erase, lock (hal/src/cfi)
    r'cfi_\w+',                # its internals and NuttX's CFI MTD driver
    r'flashmap_\w+',           # the data region's reader and writer (platform/flashmap)
    r'hal_boot_ebu',           # the flash-boot EBU set-up, which writes the flash's RCR
    r'flash_set_rcr',
    r'up_progmem\w*',          # NuttX's on-chip flash programming interface
    r'\w*mtd_(?:erase|bwrite|write)_flash\w*',
    r'(?:fw89_)?crashlog_(?:write|save|erase)\w*',
    r'stock_code_\w+',         # stock routines copied from the fullflash (doc/stock-code.md)
]
DENIED_RE = re.compile('|'.join(f'(?:{d})' for d in DENIED))
# Must be present: proves the image is a RAM-boot build and the check reads the right file.
REQUIRED = ['hal_boot_ebu_ram', 'hal_pmic_wdt_take_over']

# The read-only ID probe (D38, amended 2026-12-10) and the only commands it may send.
ID_PROBE = 'hal_boot_flash_id'
ID_COMMANDS = {0x98: 'CFI Query', 0x90: 'Read Identifier', 0xFF: 'Read Array'}
# Named in the errors: the Intel/ST and AMD commands that change the flash or its configuration.
FORBIDDEN_COMMANDS = {
    0x01: 'lock confirm', 0x03: 'read configuration confirm', 0x10: 'word program',
    0x20: 'block erase', 0x28: 'erase', 0x2F: 'lock-down confirm', 0x30: 'erase confirm',
    0x40: 'word program', 0x41: 'word program (0x0200)', 0x50: 'clear status',
    0x60: 'lock or configuration setup', 0x70: 'read status', 0x80: 'AMD erase setup',
    0xA0: 'AMD program', 0xAA: 'AMD unlock', 0x55: 'AMD unlock', 0xB0: 'suspend',
    0xBC: 'blank check', 0xC0: 'protection register program', 0xD0: 'confirm or unlock',
    0xE8: 'buffered program', 0xE9: 'buffered program (0x0200)', 0xF0: 'AMD reset',
}
CONDITIONS = ('', 'eq', 'ne', 'cs', 'hs', 'cc', 'lo', 'mi', 'pl', 'vs', 'vc', 'hi', 'ls', 'ge',
              'lt', 'gt', 'le', 'al')
# Every instruction the probe needs; anything else in it fails.
PROBE_MNEMONICS = ('mov', 'add', 'and', 'orr', 'lsl', 'cmp', 'tst', 'ldrh', 'strh', 'b', 'bx')
INSN = re.compile(r'^\s*([0-9a-f]+):\s+(?:[0-9a-f]{8}\s+)?([a-z.]+)\s*([^@;<]*)(?:<([^>]*)>)?')


def symbols(elf):
    out = subprocess.run(['arm-none-eabi-nm', '--defined-only', str(elf)], check=True,
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            yield parts[2]


def disassemble(elf, name=ID_PROBE):
    return subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn',
                           f'--disassemble={name}', str(elf)],
                          check=True, capture_output=True, text=True).stdout


def split_mnemonic(mnemonic):
    """('strh', 'eq') for strheq; None for anything outside PROBE_MNEMONICS."""
    for base in sorted(PROBE_MNEMONICS, key=len, reverse=True):
        rest = mnemonic[len(base):]
        if mnemonic.startswith(base) and rest in CONDITIONS:
            return base, rest
        if base not in ('b', 'bx', 'ldrh', 'strh', 'cmp', 'tst') and mnemonic.startswith(base) \
                and rest.startswith('s') and rest[1:] in CONDITIONS:
            return base, rest[1:]
    return None


def immediate(text):
    m = re.fullmatch(r'#(-?(?:0x[0-9a-fA-F]+|\d+))', text.strip())
    return int(m.group(1), 0) if m else None


def command_name(value):
    if value in ID_COMMANDS:
        return f'0x{value:02X} ({ID_COMMANDS[value]})'
    return f'0x{value:02X} ({FORBIDDEN_COMMANDS.get(value, "not an ID command")})'


def check_probe(text, name=ID_PROBE):
    """Errors in the probe routine's objdump disassembly, and the commands it sends."""
    insns = []
    for line in text.splitlines():
        m = INSN.match(line)
        if m:
            ops = [o.strip() for o in re.split(r',(?![^\[{]*[\]}])', m.group(3)) if o.strip()]
            insns.append((int(m.group(1), 16), m.group(2), ops))
    if not insns:
        return [f'{name}: no code found'], set()
    start, end = insns[0][0], insns[-1][0] + 4
    errors, commands = [], set()
    for i, (addr, mnemonic, ops) in enumerate(insns):
        where = f'{name}+0x{addr - start:x}: {mnemonic} {", ".join(ops)}'
        parsed = split_mnemonic(mnemonic)
        if parsed is None:
            errors.append(f'{where}: not an instruction of the ID probe')
            continue
        base, cond = parsed
        if ops and ops[0] == 'pc' and base != 'bx':
            errors.append(f'{where}: writes pc')
        if base == 'b':
            target = int(ops[0].split()[0], 16) if ops else -1
            if not start <= target < end:
                errors.append(f'{where}: branches out of the routine')
        elif base == 'bx' and ops != ['lr']:
            errors.append(f'{where}: only bx lr may leave the routine')
        elif base == 'strh':
            prev = insns[i - 1] if i else None
            prev_parsed = split_mnemonic(prev[1]) if prev else None
            value = immediate(prev[2][1]) if prev and len(prev[2]) == 2 else None
            if (prev_parsed is None or prev_parsed[0] != 'mov' or prev[2][0] != ops[0]
                    or prev_parsed[1] not in ('', cond) or value is None):
                errors.append(f'{where}: stores a value not set by the mov before it')
            elif value not in ID_COMMANDS:
                errors.append(f'{where}: command {command_name(value)}')
            else:
                commands.add(value)
    return errors, commands


def check(elf):
    names = set(symbols(elf))
    errors = [f'{name}: flash write or erase code' for name in sorted(names)
              if DENIED_RE.fullmatch(name)]
    errors += [f'{name}: missing, not a RAM-boot build' for name in REQUIRED if name not in names]
    if ID_PROBE in names:
        errors += check_probe(disassemble(elf))[0]
    return errors


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__.splitlines()[2].strip())
    elf = Path(sys.argv[1])
    errors = check(elf)
    for e in errors:
        print(f'check_flash_free: {elf.name}: {e}', file=sys.stderr)
    if errors:
        sys.exit(1)
    probe = ''
    if ID_PROBE in set(symbols(elf)):
        sent = sorted(check_probe(disassemble(elf))[1])
        probe = f'; {ID_PROBE} sends only {", ".join(command_name(c) for c in sent)}'
    print(f'check_flash_free: {elf.name}: no flash write or erase code{probe}')


if __name__ == '__main__':
    main()
