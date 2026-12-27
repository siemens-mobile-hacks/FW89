#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The SGOLD stocks' deep-sleep routine, step by step, and FW89's beside it.

  tools/re/stock_sgold_sleep.py FULLFLASH...          each stock against the steps of doc/hw/sgold-sleep.md
  tools/re/stock_sgold_sleep.py --elf ELF             FW89's routine (hal/src/sccu/sccu_sgold.c) against them
  tools/re/stock_sgold_sleep.py --steps GROUP         the steps themselves

The routine is executed, not matched: a small ARM interpreter runs it out of the dump (or the ELF)
against models of the registers it touches, and every register write, cache step and wait is noted in
order, for each way a sleep can go: slept in full, woken early, given up because the CPU's clock didn't
stop. Polls count once. So other code with the same effect passes and any other write, value or order
doesn't. The dumps are only read. Exit code 1: a difference.
"""

import argparse
import itertools
import re
import struct
import subprocess
import sys
from pathlib import Path

CGU, SCCU, EBU, TPU, GPIO = 0xF4500000, 0xF4600000, 0xF0000000, 0xF6400000, 0xF4300000
NAMES = {CGU + 0xA0: 'CGU_OSC', CGU + 0xA8: 'CGU_CON1', CGU + 0xAC: 'CGU_CON2', CGU + 0xB0: 'CGU_STAT',
         CGU + 0xCC: 'CGU_SRC', SCCU + 0x14: 'TDMINI', SCCU + 0x18: 'TDMOUT', SCCU + 0x1C: 'SLPCTRL',
         SCCU + 0x2C: 'SCCTRL', SCCU + 0x40: 'CLKSTA', SCCU + 0xA0: 'WAKE_SRC', EBU + 0x40: 'SDRMREF0',
         TPU + 0xF8: 'TPU_SRC0'}
ADDR = {v: k for k, v in NAMES.items()}
SRE, SRR, CLRR = 0x1000, 0x2000, 0x4000
WAYS = ('full', 'late', 'early', 'abandoned')
# The phones of each order (doc/hw/sgold-sleep.md); the strap picks the second routine on B and C.
GROUPS = {'A': ('S66', 'SP65', 'CX65', 'C6V', 'SL65', 'SK65'), 'B': ('S65', 'CX70', 'C65', 'M65'),
          'C': ('C72', 'C75', 'CF75', 'CX75', 'M75', 'ME75')}
ONE_ROUTINE = ('CX75v13',)  # an older version than the group's others
FRAMES = 0x50
# What the registers hold when the S66 calls it, camped (its trace), and other values, by which a
# constant shows that happens to equal the trace's.
START = {'CGU_OSC': 0x00030101, 'CGU_CON1': 0x00220002, 'CGU_CON2': 0x1000E177, 'CGU_SRC': 0x1041,
         'SLPCTRL': 0x20, 'SDRMREF0': 0xA19, 'WAKE_SRC': 0x103F, 'TPU_SRC0': 0x1077, 'SCCTRL': 0}
OTHER = {'CGU_OSC': 0x01070101, 'CGU_CON1': 0x10220032, 'CGU_CON2': 0x3100F2E4, 'CGU_SRC': 0x3055,
         'SLPCTRL': 0x30, 'SDRMREF0': 0x233, 'WAKE_SRC': 0x1022, 'TPU_SRC0': 0x1011}
# 208 MHz from the PLL's second phase, which only group C's routines know. FW89 doesn't sleep then.
FAST = {'CGU_OSC': 0x00030505, 'CGU_CON1': 0x00420002, 'CGU_CON2': 0x1000E077}


class Stop(Exception):
    pass


class Devices:
    """The registers of the sleep, as far as the routine can see them."""

    def __init__(self, way, start=None):
        self.way, self.log = way, []
        self.reg = {ADDR[k]: v for k, v in {**START, **(start or {})}.items()}
        self.gsm = self.cpu = True
        self.waits, self.stops = 0, 0

    def read(self, at):
        name = NAMES.get(at)
        if name is None:
            raise Stop(f'reads {at:08x}')
        if name == 'CLKSTA':
            return self.gsm << 1 | self.cpu
        if name == 'CGU_STAT':
            return 0x2000 if self.reg[ADDR['CGU_OSC']] & 1 else 0
        if name == 'TDMOUT':
            return self.reg.get(ADDR['TDMINI'], 0)
        return self.reg.get(at, 0)

    def write(self, at, value):
        name = NAMES.get(at)
        if name is None:
            raise Stop(f'writes {at:08x}')
        self.log.append(f'{name}={value:08x}')
        if name == 'SLPCTRL':
            if value & 2:
                self.gsm = False
            if value & 8:
                self.gsm = True
            value &= ~0xA
        elif name == 'SCCTRL':
            if value & 1 and self.way != 'abandoned':
                self.cpu = False
            if value & 2:
                self.cpu = True
            value = 0
        elif name == 'SDRMREF0':
            state = 0x800 if value & 0x1000 else 0x200 if value & 0x400 else 0
            value = value & ~0xA00 | state
        elif name.endswith('SRC') or name == 'TPU_SRC0':
            if value & CLRR:
                value &= ~(SRR | CLRR)
        self.reg[at] = value

    def interrupt(self):
        self.log.append('wait for interrupt')
        self.stops += 1
        if self.stops > 3:
            raise Stop('waits for interrupts for ever')
        if self.way == 'early':
            return
        # The SCCU's pre-wake-up, then the frame's interrupt; 'late': the frame's is there already.
        if self.stops == 1:
            self.reg[ADDR['WAKE_SRC']] |= SRR if self.way == 'full' else 0
        if self.stops == 2 or self.way == 'late':
            self.reg[ADDR['TPU_SRC0']] |= SRR
            self.gsm = True


class Arm:
    """The part of ARMv5 that these routines use."""

    def __init__(self, fetch, devices):
        self.fetch, self.dev = fetch, devices
        self.r = [0] * 16
        self.n = self.z = self.c = self.v = False
        self.ram = {}
        self.sctlr, self.psr = 0x5107D, 0xD3
        self.steps = 0

    def cond(self, c):
        n, z, cy, v = self.n, self.z, self.c, self.v
        t = (z, cy, n, v, cy and not z, n == v, n == v and not z, True)[c >> 1]
        return not t if c & 1 and c != 15 else t

    def load(self, at, size=4):
        at &= 0xFFFFFFFF
        if at >= 0xF0000000:
            return self.dev.read(at)
        if at in self.ram:
            return self.ram[at]
        code = self.fetch(at & ~3)
        if code is None:
            raise Stop(f'loads {at:08x}')
        return code if size == 4 else code >> 8 * (at & 3) & 0xFF

    def store(self, at, value):
        at &= 0xFFFFFFFF
        if at >= 0xF0000000:
            self.dev.write(at, value)
        else:
            self.ram[at] = value

    def shifted(self, op, pc):
        rm = self.r[op & 15] if op & 15 != 15 else pc + 8
        kind, by = op >> 5 & 3, self.r[op >> 8 & 15] & 0xFF if op & 0x10 else op >> 7 & 31
        if not op & 0x10 and not by:
            if kind:
                raise Stop(f'shift at {pc:08x}')
            return rm, self.c
        if by > 32:
            raise Stop(f'shift at {pc:08x}')
        if not by:
            return rm, self.c
        if kind == 0:
            return rm << by & 0xFFFFFFFF, bool(rm >> 32 - by & 1)
        if kind == 1:
            return rm >> by, bool(rm >> by - 1 & 1)
        if kind == 3:
            return (rm >> by | rm << 32 - by) & 0xFFFFFFFF, bool(rm >> by - 1 & 1)
        signed = rm - (1 << 32) if rm >> 31 else rm
        return signed >> by & 0xFFFFFFFF, bool(signed >> by - 1 & 1)

    def data(self, op, pc):
        if op >> 25 & 1:
            by = (op >> 8 & 15) * 2
            b = ((op & 0xFF) >> by | (op & 0xFF) << 32 - by) & 0xFFFFFFFF
            carry = bool(b >> 31) if by else self.c
        else:
            b, carry = self.shifted(op, pc)
        code, s, rn, rd = op >> 21 & 15, op >> 20 & 1, op >> 16 & 15, op >> 12 & 15
        a = pc + 8 if rn == 15 else self.r[rn]
        v = self.v
        if code in (2, 3, 4, 5, 6, 10, 11):
            if code == 3:
                a, b = b, a
            if code in (2, 3, 10, 6):
                b, add = b ^ 0xFFFFFFFF, self.c if code == 6 else 1
            else:
                add = self.c if code == 5 else 0
            total = a + b + add
            out, carry = total & 0xFFFFFFFF, total > 0xFFFFFFFF
            v = bool((a ^ out) & (b ^ out) & 0x80000000)
        else:
            out = {0: a & b, 1: a ^ b, 8: a & b, 9: a ^ b, 12: a | b, 13: b, 14: a & ~b,
                   15: ~b}.get(code)
            if out is None:
                raise Stop(f'operation {code} at {pc:08x}')
            out &= 0xFFFFFFFF
        if s:
            self.n, self.z, self.c, self.v = bool(out >> 31), out == 0, carry, v
        if code & 12 == 8:
            return None
        if rd == 15:
            return out
        self.r[rd] = out
        return None

    def cp15(self, op):
        rd, crn, crm, op2 = op >> 12 & 15, op >> 16 & 15, op & 15, op >> 5 & 7
        note = self.dev.log.append
        if op >> 20 & 1:
            if (crn, crm, op2) in ((7, 10, 3), (7, 14, 3)):
                note('D-cache cleaned' + (' and invalidated' if crm == 14 else ''))
                if rd == 15:
                    self.n, self.z, self.c, self.v = False, True, False, False
                else:
                    self.r[rd] = 1 << 30
            elif (crn, crm, op2) == (1, 0, 0):
                self.r[rd] = self.sctlr
            else:
                raise Stop(f'reads cp15 c{crn}, c{crm}, {op2}')
        elif (crn, crm, op2) == (1, 0, 0):
            if (self.r[rd] ^ self.sctlr) & 4:
                note('D-cache ' + ('on' if self.r[rd] & 4 else 'off'))
            self.sctlr = self.r[rd]
        elif (crn, crm, op2) == (7, 0, 4):
            self.dev.interrupt()
        elif (crn, crm, op2) == (7, 6, 0):
            note('D-cache invalidated')
        elif (crn, crm, op2) == (7, 10, 4):
            note('drained')
        else:
            raise Stop(f'writes cp15 c{crn}, c{crm}, {op2}')

    def run(self, at, args):
        self.r[:len(args)] = args
        self.r[13], self.r[14] = 0x90000, 0xDEAD0000
        while at != 0xDEAD0000:
            self.steps += 1
            if self.steps > 2_000_000:
                raise Stop(f'no end at {at:08x}')
            op = self.fetch(at)
            if op is None:
                raise Stop(f'runs into {at:08x}')
            at = self.step(op, at)
        return self.r[0]

    def step(self, op, pc):
        if not self.cond(op >> 28):
            return pc + 4
        if op & 0x0FFFFFF0 in (0x012FFF10, 0x012FFF30):
            to = self.r[op & 15]
            if op & 0x20:
                self.r[14] = pc + 4
            if to & 1:
                raise Stop('Thumb')
            return to
        if op & 0x0FFF0FFF == 0x010F0000:
            self.r[op >> 12 & 15] = self.psr | self.n << 31 | self.z << 30 | self.c << 29 | self.v << 28
            return pc + 4
        if op & 0x0FFFFFF0 == 0x0121F000:
            self.psr = self.r[op & 15] & 0xFF
            return pc + 4
        if op & 0x0E000000 == 0x0A000000:
            if op >> 24 & 1:
                self.r[14] = pc + 4
            off = op & 0xFFFFFF
            return pc + 8 + 4 * (off - (1 << 24) if off >> 23 else off) & 0xFFFFFFFF
        if op & 0x0F000F10 == 0x0E000F10:
            self.cp15(op)
            return pc + 4
        if op & 0x0E000000 == 0x08000000:
            return self.block(op, pc)
        if op & 0x0C000000 == 0x04000000:
            return self.single(op, pc)
        if op & 0x0C000000 == 0 and not (op & 0x02000090 == 0x90):
            to = self.data(op, pc)
            return pc + 4 if to is None else to
        raise Stop(f'{op:08x} at {pc:08x}')

    def block(self, op, pc):
        rn, regs = op >> 16 & 15, [i for i in range(16) if op >> i & 1]
        base = self.r[rn]
        up, before = op >> 23 & 1, op >> 24 & 1
        low = base + (4 if before else 0) if up else base - 4 * len(regs) + (0 if before else 4)
        to = pc + 4
        for i, reg in enumerate(regs):
            if op >> 20 & 1:
                value = self.load(low + 4 * i)
                if reg == 15:
                    to = value
                else:
                    self.r[reg] = value
            else:
                self.store(low + 4 * i, self.r[reg])
        if op >> 21 & 1:
            self.r[rn] = base + (4 if up else -4) * len(regs)
        return to

    def single(self, op, pc):
        rn, rd = op >> 16 & 15, op >> 12 & 15
        off = self.shifted(op, pc)[0] if op >> 25 & 1 else op & 0xFFF
        base = pc + 8 if rn == 15 else self.r[rn]
        moved = base + (off if op >> 23 & 1 else -off)
        at = moved if op >> 24 & 1 else base
        if op >> 20 & 1:
            value = self.load(at, 1 if op >> 22 & 1 else 4)
        else:
            self.store(at, self.r[rd])
        if not op >> 24 & 1 or op >> 21 & 1:
            self.r[rn] = moved & 0xFFFFFFFF
        if op >> 20 & 1:
            if rd == 15:
                return value
            self.r[rd] = value
        return pc + 4


def expected(group, second, way, start=None):
    """The steps of doc/hw/sgold-sleep.md facts 7 and 9 to 13, as Devices writes them."""
    s = {**START, **(start or {})}
    log = []
    held = dict(s)

    def put(name, value):
        log.append(f'{name}={value & 0xFFFFFFFF:08x}')
        held[name] = value

    def sdram(bit, state):
        base = s['SDRMREF0'] & ~0xA00
        log.append(f'SDRMREF0={(sdram_state[0] | base | bit):08x}')
        sdram_state[0] = 0
        log.append(f'SDRMREF0={base | state:08x}')

    sdram_state = [s['SDRMREF0'] & 0xA00]  # the last command's, until the next
    fail = way == 'abandoned'
    log += ['D-cache cleaned and invalidated', 'D-cache off', 'D-cache cleaned and invalidated', 'drained']
    con1, con2, osc = s['CGU_CON1'], s['CGU_CON2'], s['CGU_OSC']
    put('CGU_CON1', con1 & ~0x03700003)
    put('CGU_CON2', con2 & ~0x30000300 | 7)
    put('TDMINI', FRAMES - 1)
    put('SLPCTRL', s['SLPCTRL'] | 2)
    put('CGU_CON1', held['CGU_CON1'] & ~0x30000)
    sdram(0x1000, 0x800)
    put('CGU_SRC', s['CGU_SRC'] & ~SRE)
    put('CGU_SRC', s['CGU_SRC'] & ~SRE | CLRR)
    put('SCCTRL', 1)
    low = [('CGU_CON1', con1), ('CGU_CON2', con2)]
    if group != 'A':
        low.reverse()

    def clocks():
        for name, value in low:
            put(name, value)

    def stop():
        put('SLPCTRL', s['SLPCTRL'] | 8)

    def sdram_out():
        sdram(0x400, 0x200)

    def cache_on():
        log.extend(['D-cache invalidated', 'D-cache on'])

    def lock_watch():
        value = s['CGU_SRC'] & ~(SRE | SRR)
        put('CGU_SRC', value | SRE)
        put('CGU_SRC', value | SRE | CLRR)

    if fail:
        put('SCCTRL', 2)
        if group == 'C':
            clocks()
            sdram_out()
        else:
            sdram_out()
            clocks()
        cache_on()
        lock_watch()
        stop()
        return log
    put('CGU_OSC', osc & ~0x1F1F)
    if second:
        put('CGU_CON1', 0x01110001)
    log.extend(['drained', 'wait for interrupt'])
    put('SCCTRL', 2)
    if second:
        put('CGU_CON1', 0)
    put('CGU_OSC', osc & ~0x1F1F | 1)
    put('CGU_OSC', osc & ~0x1F1F | 0x101)
    put('CGU_OSC', osc)
    put('CGU_CON1', held['CGU_CON1'] | 0x20000)
    if group != 'C':
        sdram_out()
        cache_on()
    if way == 'full':
        put('WAKE_SRC', s['WAKE_SRC'] | SRR | CLRR)
        if group == 'C' and osc & 0x400:
            put('CGU_CON1', held['CGU_CON1'] | 0x400000)
            put('CGU_CON2', held['CGU_CON2'] | 0x1370)
        log.extend(['drained', 'wait for interrupt'])
    if way == 'early':
        stop()
    clocks()
    if group == 'C':
        sdram_out()
        cache_on()
    lock_watch()
    return log


def walk(fetch, at, args, way, start=None):
    dev = Devices(way, start)
    cpu = Arm(fetch, dev)
    cpu.run(at, args)
    return dev.log


def compare(got, want):
    """The first difference as text, or None."""
    for i in range(max(len(got), len(want))):
        a, b = (x[i] if i < len(x) else 'nothing' for x in (got, want))
        if a != b:
            return f'step {i + 1}: {a} instead of {b}, after {want[i - 1] if i else "the start"}'
    return None


# --- the stocks ---------------------------------------------------------------------------------

def routines(data):
    """File offsets of the routine's copies, and what maps their TCM addresses back into the file."""
    found = []
    for m in re.finditer(rb'(?:\xf8\x43|\xf0\x47)\x2d\xe9[\x00-\xff]{2}\xa0\xe1(?:[\x00-\xff]{3}\xeb){3}[\x00-\xff]{4}'
                         rb'\xa8[\x50\x60]\x99\xe5\xa8\x00\x99\xe5\xdc\x07\xc0\xe3', data):
        if m.start() % 4 == 0:
            found.append(m.start())
    # The wait's jump to TCM 1400 and back: mov pc, r2; drain; ldr r1, =1400; add r2, pc, #0.
    wait = [m.start() for m in re.finditer(rb'\x02\xf0\xa0\xe1\x9a\x0f\x07\xee', data) if m.start() % 4 == 0]
    return found, [w - 0x1400 for w in wait]


def stock(data, start=None):
    """{'first': {way: steps}, 'second': ...}; second only where the stock has one."""
    found, deltas = routines(data)
    if not found or len(found) > 2 or len(deltas) != 1:
        raise Stop(f'{len(found)} routines, {len(deltas)} waits')
    delta = deltas[0]

    def fetch(at):
        off = at + delta if at < 0x8000 else at - 0xA0000000
        return struct.unpack_from('<I', data, off)[0] if 0 <= off < len(data) - 3 else None

    return {name: {way: walk(fetch, off - delta, [FRAMES], way, start) for way in WAYS}
            for name, off in zip(('first', 'second'), found)}


def group_of(path):
    name = re.split(r'v\d', Path(path).stem)[0].upper()
    return next((g for g, phones in GROUPS.items() if name in phones), None)


def check_stock(path):
    group = group_of(path)
    if group is None:
        return [f'{path}: no phone in the name']
    errors = []
    for start in (START, OTHER, FAST):
        try:
            got = stock(Path(path).read_bytes(), start)
        except Stop as e:
            return [str(e)]
        for name, ways in got.items():
            for way, steps in ways.items():
                diff = compare(steps, expected(group, name == 'second', way, start))
                if diff:
                    errors.append(f'{name} routine, {way}: {diff}')
    if (len(got) == 2) != (group != 'A') and Path(path).stem not in ONE_ROUTINE:
        errors.append(f'{len(got)} routines')
    return errors


# --- FW89 -----------------------------------------------------------------------------------------

FLAG_ORDER = {'A': 0, 'B': 4, 'C': 8}
FLAG_SECOND = 16


def elf_code(elf):
    """fetch() over the ELF's sections in the file, and the routine's address."""
    text = subprocess.run(['arm-none-eabi-nm', elf], check=True, capture_output=True, text=True).stdout
    at = {f[2]: int(f[0], 16) for f in map(str.split, text.splitlines()) if len(f) == 3}
    if 'sgold_sleep_routine' not in at:
        raise Stop('no sgold_sleep_routine')
    data = Path(elf).read_bytes()
    shoff, shentsize, shnum = struct.unpack_from('<I', data, 0x20)[0], *struct.unpack_from('<HH', data, 0x2E)
    parts = []
    for i in range(shnum):
        _, kind, flags, addr, off, size = struct.unpack_from('<6I', data, shoff + i * shentsize)
        if kind == 1 and flags & 2:
            parts.append((addr, off, size))

    def fetch(a):
        for addr, off, size in parts:
            if addr <= a <= addr + size - 4:
                return struct.unpack_from('<I', data, off + a - addr)[0]
        return None

    return fetch, at['sgold_sleep_routine']


def check_elf(elf):
    try:
        fetch, at = elf_code(elf)
    except Stop as e:
        return [str(e)]
    errors = []
    for group in GROUPS:
        for second in (False, True) if group != 'A' else (False,):
            flags = FLAG_ORDER[group] | (FLAG_SECOND if second else 0)
            for way, start in itertools.product(WAYS, (START, OTHER)):
                try:
                    diff = compare(walk(fetch, at, [FRAMES, flags], way, start),
                                   expected(group, second, way, start))
                except Stop as e:
                    diff = str(e)
                if diff:
                    errors.append(f'group {group}, {"second" if second else "first"} routine, {way}: {diff}')
    return errors


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('fullflash', nargs='*')
    ap.add_argument('--elf')
    ap.add_argument('--steps', choices=GROUPS)
    args = ap.parse_args()
    if not (args.fullflash or args.elf or args.steps):
        ap.error('a fullflash, --elf or --steps')
    failed = False
    if args.steps:
        for second in (False, True) if args.steps != 'A' else (False,):
            for way in WAYS:
                print(f'{"second" if second else "first"} routine, {way}:')
                print('\n'.join('  ' + s for s in expected(args.steps, second, way)))
    for path, check in [(p, check_stock) for p in args.fullflash] + ([(args.elf, check_elf)] if args.elf else []):
        errors = check(path)
        failed |= bool(errors)
        label = f'{Path(path).stem} (group {group_of(path)})' if check is check_stock else 'FW89'
        print(f'{label}: ' + ('the same steps' if not errors else '\n  '.join(['DIFFERENT', *errors])))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
