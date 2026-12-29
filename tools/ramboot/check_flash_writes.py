#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify flash guards on RAM builds and disposable SGOLD emulator images.

  tools/ramboot/check_flash_writes.py [--sgold-flash|--s66-full|--s66-ram] ELF

--sgold-flash rejects all writers in the diagnostic. --s66-full checks the
stock-boot S66 application and uses its explicit FFS bounds predicate.
--s66-ram checks the S66 RAM-boot application against the same predicate and
requires that hal_cfi_sgold_disk stores nothing: FW89's disk runs hold the
running stock firmware.

A RAM-boot image programs and erases the phone's own FFS volumes and nothing else (doc/ramboot.md,
D38), but for two EEFULL fields, block 5436 +0x12, 2 bytes (D130), and block 5439 +0x34, 16 bytes
(D137): programs only, inside the window hal_cfi_eeprom_window() opens on one record, which
hal_cfi_writable checks first. tools/fw89.py build --ram and os/bare/build.sh run this after the
link.

An image with the NOR driver (hal/src/cfi) must route every flash write through hal_cfi_put,
which checks the address against hal_cfi_writable (the board file's [[stock_ffs]]) before it
lifts the window's write protection for one store. Every flash window is write-protected in the
EBU (hal_boot_ebu_ram), and a store to a write-protected window does not reach the chip, so the
check proves:
- hal_cfi_put calls hal_cfi_writable before its one halfword store, and panics (hal_panic);
  hal_cfi_writable reads the board's table of stock FFS volumes (through fw89_board(), the
  descriptor of the board found at start, D84);
- no source file but the NOR driver's bus (hal/src/cfi/cfi_bus.c, which holds hal_cfi_put) and
  the boot's EBU set-up (EBU_USERS) names an EBU window register (ADDRSEL, BUSCON, BUSAP), so
  nothing else can lift a write protection. The compiler forms those addresses arithmetically,
  so this is checked in the sources FW89 builds from, not in the disassembly.
With the AMD command set (cfi_amd_* and libnor), also:
- hal_cfi_put calls cfi_amd_allowed, the check of each AMD cycle against the program, erase,
  reset and identification sequences, before its store, and cfi_amd_allowed calls
  hal_cfi_writable;
- no cfi_amd_* function stores a halfword (but on its stack), and those that send commands call
  hal_cfi_put: the AMD sequences reach the flash through hal_cfi_put only.
An image without the driver (the bare payload) must hold no flash writer at all.

One more routine may send flash commands: hal_boot_flash_id (hal/src/boot/flash_id.S), the read-only
ID probe that D38 allows. Its disassembly must store nothing but CFI Query (0x98), Read Identifier
(0x90), Read Array (0xFF), and AMD's unlock cycles (0xAA, 0x55) and Reset (0xF0): every store a strh
directly after the mov of one of them into the stored register, the two unlock cycles only as AA,
55, 90 in a row without a branch or condition (AMD's autoselect), no other store, no call, no branch
out of the routine and no other instruction than the probe needs. Any program, erase, lock or
configuration command in it, or anything the check can't prove to be one of these, fails.

And one more: hal_boot_flash_otp (hal/src/boot/flash_otp.S), the IMEI's OTP read that D38 allows,
checked the same way with its own commands: CFI Query (0x98) and Read Array (0xFF) on an Intel/ST
die; on an AMD die the unlock cycles only as AA, 55, 88 (Secured Silicon entry) or AA, 55, 90, 00
(its exit), and 0x88, 0x90 and 0x00 nowhere else.
"""

import re
import subprocess
import sys
from pathlib import Path

# Symbol names (regular expressions, whole name) that must not be in a RAM-boot image.
DENIED = [
    r'hal_boot_ebu',           # the flash-boot EBU set-up, which writes the flash's RCR
    r'flash_set_rcr',
    r'up_progmem\w*',          # NuttX's on-chip flash programming interface
    r'\w*mtd_(?:erase|bwrite|write)_flash\w*',
    r'(?:fw89_)?crashlog_(?:write|save|erase)\w*',
    r'stock_code_\w+',         # stock routines copied from the fullflash (doc/stock-code.md)
]
# The crash writer (D101, D117): flash images only, the SGOLD application (--s66-full) included.
CRASH_WRITER = [
    r'exit(?:log|flash)_\w+',   # the crash writer into EXIT (platform/exitlog.h)
    r'siesexit_\w+',           # its library (third_party/siesexit)
    r'hal_cfi_crash_\w+',      # its SRAM routines (hal/src/cfi/cfi_crash.c)
    r'cfi_exit_\w+',           # and the NOR driver's EXIT allowance
    r'hal_cfi_exit_\w+',       # and its run-time EXIT erase and SGOLD region
]
DENIED_RE = re.compile('|'.join(f'(?:{d})' for d in DENIED + CRASH_WRITER))
DENIED_FLASH_RE = re.compile('|'.join(f'(?:{d})' for d in DENIED))
# The NOR driver and the flash map: allowed only with the guard (GUARD) in the image.
WRITERS = [
    r'hal_cfi_\w+',            # the NOR driver: probe, program, erase, lock (hal/src/cfi)
    r'cfi_\w+',                # its internals and NuttX's CFI MTD driver
    r'flashmap_\w+',           # the data region's reader and writer (platform/flashmap)
]
WRITERS_RE = re.compile('|'.join(f'(?:{d})' for d in WRITERS))
GUARD = ('hal_cfi_put', 'hal_cfi_writable', 'hal_panic')
# The AMD command set's check of each cycle, called by hal_cfi_put, and its sequences.
AMD_GUARD = 'cfi_amd_allowed'
DYB_CLEAR = 'hal_cfi_clear_stock_dyb'
DYB_SCOPE = 'cfi_amd_stock_sector'
DYB_GUARD = 'cfi_amd_dyb_allowed'
# The installer's (flash images only): the sector of the apps area it has open.
APPS_DYB = 'hal_cfi_apps_dyb'
APPS_DYB_SCOPE = 'cfi_amd_apps_sector'
APPS_OPENED = 'cfi_apps_opened'
# The storage's (flash images only): a sector of the region FW89's own disk has.
DISK_DYB = 'hal_cfi_disk_dyb'
DISK_DYB_SCOPE = 'cfi_amd_disk_sector'
DISK_OPENED = 'cfi_disk_opened'
# The crash writer's (flash images only, CRASH_WRITER): a sector of EXIT.
EXIT_DYB = 'cfi_exit_dyb'
AMD_PREFIX = 'cfi_amd_'
AMD_SENDERS = ('cfi_amd_id', 'cfi_amd_protected', 'amd_program_start',
               'amd_erase_start', 'cfi_amd_fail')
LIBNOR_SENDERS = ('intel_program_start', 'intel_program_fill', 'intel_program_abort',
                  'intel_set_lock', 'intel_erase_start', 'intel_blank_check_start',
                  'intel_suspend', 'intel_resume', 'amd_suspend', 'amd_resume')
SENDERS = AMD_SENDERS + LIBNOR_SENDERS
# What hal_cfi_writable allows in a RAM boot: the board file's [[stock_ffs]] (tools/boardgen), in
# the descriptor fw89_board() returns.
STOCK_FFS = 'fw89_board'
S66_FFS = 'hal_cfi_s66_ffs'
# Must be present: proves the image is a RAM-boot build and the check reads the right file.
REQUIRED = ['hal_boot_ebu_ram', 'hal_pmic_wdt_take_over']
ROOT = Path(__file__).resolve().parents[2]
# FW89's own sources; third_party's code knows nothing of the PMB887x's EBU.
SOURCE_DIRS = ('apps', 'hal', 'lib', 'os', 'platform', 'sdk', 'services', 'ui')
# The EBU's window registers by name (bsp pmb8876_regs.h) or address: ADDRSEL, BUSCON, BUSAP.
EBU_WINDOW_RE = re.compile(r'\bEBU_(?:ADDRSEL|BUSCON|BUSAP)\w*'
                           r'|\b0[xX][fF]0{4}(?:0[89a-fA-F]|1[0-3])[0-9a-fA-F]\b')
# The files that may name them: the guarded write, the boot's EBU set-up (it leaves every flash
# window write-protected) and the flash image's boot head, which moves the SDRAM window.
EBU_USERS = {'hal/src/cfi/cfi_bus.c', 'hal/src/boot/ebu.c', 'hal/src/boot/head.S'}

# The read-only ID probe (D38, amended 2026-12-10) and the only commands it may send.
ID_PROBE = 'hal_boot_flash_id'
ID_COMMANDS = {0x98: 'CFI Query', 0x90: 'Read Identifier or AMD Autoselect',
               0xFF: 'Read Array', 0xAA: 'AMD unlock', 0x55: 'AMD unlock', 0xF0: 'AMD Reset'}
# The AMD unlock cycles, allowed only as the start of AA, 55, 90 (autoselect).
UNLOCK_SEQUENCE = (0xAA, 0x55, 0x90)
# The IMEI's OTP read (D38, amended 2026-12-11, the IMEI): its commands and sequences, and the
# commands it may send only inside one of them.
OTP_READ = 'hal_boot_flash_otp'
OTP_COMMANDS = {0x98: 'CFI Query', 0xFF: 'Read Array', 0xAA: 'AMD unlock', 0x55: 'AMD unlock',
                0x88: 'AMD Secured Silicon entry', 0x90: 'AMD Secured Silicon exit',
                0x00: 'AMD Secured Silicon exit'}
OTP_SEQUENCES = ((0xAA, 0x55, 0x88), (0xAA, 0x55, 0x90, 0x00))
OTP_SEQUENCE_ONLY = frozenset({0x88, 0x90, 0x00})
# Named in the errors: the Intel/ST and AMD commands that change the flash or its configuration.
FORBIDDEN_COMMANDS = {
    0x01: 'lock confirm', 0x03: 'read configuration confirm', 0x10: 'word program',
    0x20: 'block erase', 0x28: 'erase', 0x2F: 'lock-down confirm', 0x30: 'erase confirm',
    0x40: 'word program', 0x41: 'word program (0x0200)', 0x50: 'clear status',
    0x60: 'lock or configuration setup', 0x70: 'read status', 0x80: 'AMD erase setup',
    0xA0: 'AMD program', 0xB0: 'suspend', 0xBC: 'blank check',
    0xC0: 'protection register program or AMD PPB entry', 0xD0: 'confirm or unlock',
    0xE0: 'AMD DYB entry', 0x88: 'AMD Secured Silicon entry', 0x25: 'AMD write buffer load',
    0x29: 'AMD write buffer confirm', 0xE8: 'buffered program', 0xE9: 'buffered program (0x0200)',
}
CONDITIONS = ('', 'eq', 'ne', 'cs', 'hs', 'cc', 'lo', 'mi', 'pl', 'vs', 'vc', 'hi', 'ls', 'ge',
              'lt', 'gt', 'le', 'al')
# Every instruction the probe needs; anything else in it fails.
PROBE_MNEMONICS = ('mov', 'add', 'and', 'orr', 'lsl', 'lsr', 'cmp', 'tst', 'ldrh', 'strh', 'b',
                   'bx')
INSN = re.compile(r'^\s*([0-9a-f]+):\s+(?:[0-9a-f]{8}\s+)?([a-z.]+)\s*([^@;<]*)(?:<([^>]*)>)?')


def symbols(elf):
    # Include local file symbols for the SGOLD boot-object check.
    out = subprocess.run(['arm-none-eabi-nm', '-a', '--defined-only', str(elf)], check=True,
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


def command_name(value, allowed=None):
    allowed = ID_COMMANDS if allowed is None else allowed
    if value in allowed:
        return f'0x{value:02X} ({allowed[value]})'
    return f'0x{value:02X} ({FORBIDDEN_COMMANDS.get(value, "not an ID command")})'


def check_probe(text, name=ID_PROBE, allowed=None, sequences=(UNLOCK_SEQUENCE,),
                sequence_only=frozenset()):
    """Errors in the probe routine's objdump disassembly, and the commands it sends: only the
    allowed commands (ID_COMMANDS by default), AMD's unlock cycles only as one of sequences, and
    the sequence_only commands only inside one."""
    allowed = ID_COMMANDS if allowed is None else allowed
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
    stores = []  # (instruction index, value, condition) of the proven command stores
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
            elif value not in allowed:
                errors.append(f'{where}: command {command_name(value, allowed)}')
            else:
                commands.add(value)
                stores.append((i, value, cond))
    errors += check_unlocks(insns, stores, start, name, sequences, sequence_only)
    return errors, commands


def check_unlocks(insns, stores, start, name, sequences=(UNLOCK_SEQUENCE,),
                  sequence_only=frozenset()):
    """AMD's unlock cycles only as one of sequences (AA, 55, 90 for the ID probe): stores in a row,
    unconditional, with no branch between the first and the last; the sequence_only commands
    nowhere but inside such a run."""
    errors, covered = [], set()
    ends = ' or '.join(', '.join(f'0x{v:02X}' for v in seq[2:]) for seq in sequences)
    for n, (i, value, cond) in enumerate(stores):
        where = f'{name}+0x{insns[i][0] - start:x}'
        if value == UNLOCK_SEQUENCE[1] and (n == 0 or stores[n - 1][1] != UNLOCK_SEQUENCE[0]):
            errors.append(f'{where}: 0x55 not right after 0xAA')
        if value != UNLOCK_SEQUENCE[0]:
            continue
        run = None
        for seq in sorted(sequences, key=len, reverse=True):
            cand = stores[n:n + len(seq)]
            if [v for _, v, _ in cand] == list(seq) and not any(c for _, _, c in cand):
                run = cand
                break
        if run is None:
            errors.append(f'{where}: the unlock cycles lead to something but an unconditional '
                          f'{ends}')
            continue
        covered.update(range(n, n + len(run)))
        jumps = [insns[k] for k in range(i, run[-1][0])
                 if (split_mnemonic(insns[k][1]) or ('',))[0] in ('b', 'bx')]
        if jumps:
            errors.append(f'{where}: a branch between the unlock cycles and {ends}')
    for n, (i, value, _) in enumerate(stores):
        if value in sequence_only and n not in covered:
            errors.append(f'{name}+0x{insns[i][0] - start:x}: 0x{value:02X} outside its '
                          f'sequence ({ends})')
    return errors


def check_otp(text):
    """check_probe for the IMEI's OTP read."""
    return check_probe(text, OTP_READ, OTP_COMMANDS, OTP_SEQUENCES, OTP_SEQUENCE_ONLY)


FUNCTION = re.compile(r'^([0-9a-f]+) <([^>]+)>:$')
WORD = re.compile(r'^\s*([0-9a-f]+):\s+\.word\s+(0x[0-9a-f]+)')
NUMBER = re.compile(r'#(-?(?:0x[0-9a-f]+|\d+))')


def functions(text):
    """{name: [lines]} of an objdump -d listing."""
    out, name = {}, None
    for line in text.splitlines():
        m = FUNCTION.match(line)
        if m:
            name = m.group(2)
            out.setdefault(name, [])
        elif name and line.strip():
            out[name].append(line)
    return out


def constants(lines):
    """The 32-bit values a function's code loads: its literal words and its immediates."""
    for line in lines:
        m = WORD.match(line)
        if m:
            yield int(m.group(2), 16)
            continue
        for n in NUMBER.findall(line.split('@')[0]):
            yield int(n, 0) & 0xFFFFFFFF


# objdump omits a zero PC offset and puts Thumb literal destinations in parentheses.
LITERAL_LOAD = re.compile(r'\bldr\w*\s+\w+, \[pc(?:, #-?\d+)?\]\s+@\s*\(?(?:0x)?([0-9a-f]+)')


def literals(lines):
    """{address: value} of a function's literal pool."""
    return {int(m.group(1), 16): int(m.group(2), 16) for m in map(WORD.match, lines) if m}


def references(lines, target):
    """Indexes of the lines that call or load target (name, address): a bl to it, its address
    as an immediate, or the load of a literal holding it (a long call), where the load is."""
    pool = literals(lines)
    out = []
    for i, line in enumerate(lines):
        if WORD.match(line):
            continue
        m = LITERAL_LOAD.search(line)
        if (f'<{target[0]}>' in line or target[1] in set(constants([line]))
                or (m and pool.get(int(m.group(1), 16)) == target[1])):
            out.append(i)
    return out


def halfword_stores(lines):
    """Indexes of a function's halfword stores, but those to its stack."""
    return [i for i, line in enumerate(lines)
            if (m := INSN.match(line)) and m.group(2).startswith('strh')
            and not re.search(r'\[sp', line)]


def check_guard(funcs, addresses):
    """hal_cfi_put: a call of hal_cfi_writable, then one halfword store, and hal_panic."""
    lines = funcs.get('hal_cfi_put', [])
    errors = []
    calls = references(lines, (GUARD[1], addresses[GUARD[1]]))
    stores = [i for i, line in enumerate(lines)
              if (m := INSN.match(line)) and m.group(2).startswith('str')
              and not re.search(r'\[sp', line)]
    if not calls:
        errors.append(f'{GUARD[0]}: does not call {GUARD[1]}')
    halfword = [i for i in stores if INSN.match(lines[i]).group(2).startswith('strh')]
    if len(halfword) != 1:
        errors.append(f'{GUARD[0]}: {len(halfword)} halfword stores, not one')
    elif calls and calls[0] > halfword[0]:
        errors.append(f'{GUARD[0]}: stores before it calls {GUARD[1]}')
    if not references(lines, (GUARD[2], addresses[GUARD[2]])):
        errors.append(f'{GUARD[0]}: does not stop on a refused address ({GUARD[2]})')
    return errors


def check_amd(funcs, addresses, stock=STOCK_FFS):
    """The AMD command set: hal_cfi_put checks each cycle with cfi_amd_allowed before its store,
    which asks hal_cfi_writable; no cfi_amd_* function stores a halfword, and those that send
    commands call hal_cfi_put."""
    errors = []
    put = funcs.get(GUARD[0], [])
    calls = references(put, (AMD_GUARD, addresses.get(AMD_GUARD, -1)))
    stores = halfword_stores(put)
    if not calls:
        errors.append(f'{GUARD[0]}: does not call {AMD_GUARD}')
    elif stores and calls[0] > stores[0]:
        errors.append(f'{GUARD[0]}: stores before it calls {AMD_GUARD}')
    if not references(funcs.get(AMD_GUARD, []), (GUARD[1], addresses.get(GUARD[1], -1))):
        errors.append(f'{AMD_GUARD}: does not call {GUARD[1]}')
    senders = [(DYB_CLEAR, DYB_SCOPE, stock)]
    if APPS_DYB in funcs:
        senders.append((APPS_DYB, APPS_DYB_SCOPE, APPS_OPENED))
    if DISK_DYB in funcs:
        senders.append((DISK_DYB, DISK_DYB_SCOPE, DISK_OPENED))
    calls = [(AMD_GUARD, DYB_GUARD)]
    for sender, scope, region in senders:
        calls += [(sender, scope), (scope, region), (scope, GUARD[1]),
                  (sender, GUARD[0]), (sender, 'cfi_amd_protected')]
    for caller, target in calls:
        if not references(funcs.get(caller, []), (target, addresses.get(target, -1))):
            errors.append(f'{caller}: does not call {target}')
    for sender, scope, _ in senders:
        lines = funcs.get(sender, [])
        checks = references(lines, (scope, addresses.get(scope, -1)))
        writes = references(lines, (GUARD[0], addresses.get(GUARD[0], -1)))
        if checks and writes and checks[0] > writes[0]:
            errors.append(f'{sender}: sends commands before {scope}')
    for name in sorted(n for n in funcs
                       if n.startswith(AMD_PREFIX) or n in SENDERS
                       or n in (DYB_CLEAR, APPS_DYB, DISK_DYB)):
        lines = funcs[name]
        for i in halfword_stores(lines):
            errors.append(f'{name}: stores a halfword ({lines[i].strip()}); only {GUARD[0]} may')
        if name in SENDERS and not references(lines, (GUARD[0], addresses.get(GUARD[0], -1))):
            errors.append(f'{name}: sends commands without {GUARD[0]}')
    missing = [n for n in AMD_SENDERS if n not in funcs]
    if missing:
        errors.append(f'{", ".join(missing)}: missing, the AMD check does not cover the driver')
    return errors


def check_ebu_users(root=ROOT, *, s66_full=False, linked=()):  # s66_full: any S66 image
    """Source files outside EBU_USERS that name an EBU window register."""
    errors = []
    # The SGOLD boot object sets up protected S66 windows. It isn't built for
    # SGOLD2 (arch/pmb887x/Make.defs). Refuse it in a guarded SGOLD2 image
    # even when only its RAM clock routine, rather than the whole boot, survives.
    if not s66_full:
        for symbol in sorted(linked):
            if symbol == 'sgold.c' or symbol.startswith(('hal_s66_', 'hal_sgold_')):
                errors.append(f'{symbol}: SGOLD boot code in a guarded SGOLD2 image')
    for d in SOURCE_DIRS:
        for path in sorted((root / d).rglob('*')):
            if path.suffix not in ('.c', '.h', '.S', '.s', '.cpp') or not path.is_file():
                continue
            rel = path.relative_to(root).as_posix()
            m = EBU_WINDOW_RE.search(path.read_text(errors='replace'))
            if m and rel not in EBU_USERS and rel != 'hal/src/boot/sgold.c':
                errors.append(f'{rel}: names the EBU window register {m[0]}, which only '
                              f'{", ".join(sorted(EBU_USERS))} may')
    return errors


def addresses_of(elf, names):
    # Interworking long calls load the function pointer, including the Thumb bit.
    # nm strips it. Use the exact ELF value so a wrong instruction set still fails.
    out = subprocess.run(['arm-none-eabi-readelf', '-Ws', str(elf)], check=True,
                         capture_output=True, text=True).stdout
    found = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 8 and parts[6] != 'UND' and parts[7] in names:
            found[parts[7]] = int(parts[1], 16)
    return found


def check(elf, *, sgold_flash=False, s66_full=False, s66_ram=False):
    names = set(symbols(elf))
    denied = DENIED_FLASH_RE if s66_full else DENIED_RE
    errors = [f'{name}: flash write or erase code' for name in sorted(names)
              if denied.fullmatch(name)]
    if sgold_flash or s66_full:
        for name in ('hal_sgold_start', 'hal_sgold_detect', 'hal_pmic_wdt_start'):
            if name not in names:
                errors.append(f'{name}: missing, expected SGOLD flash diagnostic')
        if s66_full:
            if not all(g in names for g in GUARD):
                errors.append('expected guarded S66 filesystem writer')
            entry = addresses_of(elf, ('__start', 'fw89_sgold_storage'))
            if entry.get('__start') != 0xA0840100 or 'fw89_sgold_storage' not in entry:
                errors.append('expected S66 stock-boot application')
        else:
            errors += [f'{name}: storage access forbidden in SGOLD diagnostic' for name in names
                       if WRITERS_RE.fullmatch(name) or name.startswith('hal_cfi_')]
    else:
        errors += [f'{name}: missing, not a RAM-boot build' for name in REQUIRED if name not in names]
        if s66_ram and not all(g in names for g in GUARD):
            errors.append('expected guarded S66 filesystem writer')
    writers = sorted(name for name in names if WRITERS_RE.fullmatch(name))
    if writers and not all(g in names for g in GUARD):
        errors += [f'{name}: flash write code without the guard ({", ".join(GUARD)})'
                   for name in writers]
    if GUARD[0] in names:
        listing = subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', str(elf)],
                                 check=True, capture_output=True, text=True).stdout
        funcs = functions(listing)
        bounds = S66_FFS if s66_full or s66_ram else STOCK_FFS
        addresses = addresses_of(elf, GUARD + (bounds, AMD_GUARD, DYB_SCOPE, DYB_GUARD,
                                                 APPS_DYB_SCOPE, APPS_OPENED,
                                                 DISK_DYB_SCOPE, DISK_OPENED,
                                                 'cfi_amd_protected', '_sramfunc', '_eramfunc'))
        errors += check_guard(funcs, {k: addresses.get(k, -1) for k in GUARD})
        if AMD_GUARD in names:
            errors += check_amd(funcs, addresses, bounds)
        if not references(funcs.get(GUARD[1], []), (bounds, addresses.get(bounds, -1))):
            errors.append(f'{GUARD[1]}: does not ask {bounds}() for the stock FFS volumes')
        if s66_ram:
            disk = funcs.get('hal_cfi_sgold_disk')
            if disk is None or any(re.search(r'\tstr', line) for line in disk):
                errors.append('hal_cfi_sgold_disk: must store nothing in a RAM-boot image')
        if s66_full or s66_ram:
            start = addresses.get('_sramfunc', 0)
            end = addresses.get('_eramfunc', 0)
            for name in (GUARD[0], GUARD[1], bounds):
                if not 0x80000 <= start <= addresses.get(name, 0) < end <= 0x98000:
                    errors.append(f'{name}: expected in S66 SRAM .ramfunc')
        errors += check_ebu_users(s66_full=s66_full or s66_ram, linked=names)
    if ID_PROBE in names:
        errors += check_probe(disassemble(elf))[0]
    if OTP_READ in names:
        errors += check_otp(disassemble(elf, OTP_READ))[0]
    return errors


def main():
    sgold_flash = sys.argv[1:2] == ['--sgold-flash']
    s66_full = sys.argv[1:2] == ['--s66-full']
    s66_ram = sys.argv[1:2] == ['--s66-ram']
    if len(sys.argv) != (3 if sgold_flash or s66_full or s66_ram else 2):
        sys.exit(__doc__.splitlines()[2].strip())
    elf = Path(sys.argv[-1])
    errors = check(elf, sgold_flash=sgold_flash, s66_full=s66_full, s66_ram=s66_ram)
    for e in errors:
        print(f'check_flash_writes: {elf.name}: {e}', file=sys.stderr)
    if errors:
        sys.exit(1)
    names = set(symbols(elf))
    probe = ''
    if ID_PROBE in names:
        sent = sorted(check_probe(disassemble(elf))[1])
        probe = f'; {ID_PROBE} sends only {", ".join(command_name(c) for c in sent)}'
    if OTP_READ in names:
        sent = sorted(check_otp(disassemble(elf, OTP_READ))[1])
        probe += (f'; {OTP_READ} only '
                  f'{", ".join(command_name(c, OTP_COMMANDS) for c in sent)}')
    what = (f'every flash write through {GUARD[0]}, checked by {GUARD[1]}' if GUARD[0] in names
            else 'no flash write or erase code')
    if AMD_GUARD in names:
        what += f', AMD cycles by {AMD_GUARD}'
    print(f'check_flash_writes: {elf.name}: {what}{probe}')


if __name__ == '__main__':
    main()
