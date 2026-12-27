#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The TPU programs of the SGOLD stocks' transceiver drivers (doc/hw/gsm-l1-sgold.md, "The drivers'
programs").

    sgold_l1_programs.py FULLFLASH... [-v]

Each stock has two drivers, the PMB6270's and one Hitachi chip's. Their set-up fills a description in RAM
with, among others, the number of dummy bits in front of a burst and the address of 26 programs: all
windows layer 1 has, also those no trace shows. Prints which stocks have the same ones
and, with -v, the events that differ. Reads the user's own fullflashes; nothing of them is kept."""
import argparse
import os
import struct

try:
    import capstone
    from capstone import arm
except ImportError:
    raise SystemExit('needs capstone: pip install capstone')

BASE = 0xA0000000
PROGRAMS, DUMMY = 0x48, 0x5E   # places in the description
COUNT = 26
NORMAL, ACCESS, NEIGHBOURS, SCAN, INTERFERENCE = 6, 7, 11, 12, 20
UNUSED = 0x34                  # a trigger whose group layer 1 never enables
MARK = 0x5555


def word(d, a):
    return struct.unpack_from('<I', d, a - BASE)[0]


def set_ups(d):
    """The set-up functions of the PMB6270's and the Hitachi's driver, or None."""
    i = d.find(struct.pack('<I', 0x10001))
    while i >= 0:
        if i % 4 == 0 and i + 24 <= len(d):
            one, first, two, second, end = struct.unpack_from('<5I', d, i)
            if two == 0x20002 and first & second & 1 and end & 0xFFFF == 0 and \
                    max(first, second) < BASE + len(d) and min(first, second) >= BASE:
                return first - 1, second - 1
        i = d.find(struct.pack('<I', 0x10001), i + 1)
    return None


def description(d, address):
    """What the set-up stores before its first call: {place: value}. Straight code of few instructions."""
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
    md.detail = True
    regs, stored, state = {arm.ARM_REG_R0: MARK}, {}, None
    for x in md.disasm(d[address - BASE:address - BASE + 0x140], address):
        name, ops = x.mnemonic, x.operands
        if name in ('bl', 'blx'):
            break
        value = [o.imm if o.type == arm.ARM_OP_IMM else regs.get(o.reg, 0) if o.type == arm.ARM_OP_REG else 0
                 for o in ops]
        if name == 'ldr' and ops[1].mem.base == arm.ARM_REG_PC:
            regs[ops[0].reg] = word(d, (x.address + 4 & ~3) + ops[1].mem.disp)
        elif name in ('movs', 'mov'):
            regs[ops[0].reg] = value[1]
        elif name == 'mvns':
            regs[ops[0].reg] = ~value[1] & 0xFFFFFFFF
        elif name in ('adds', 'lsls'):
            a, b = value[-2:]
            regs[ops[0].reg] = (a + b if name == 'adds' else a << b) & 0xFFFFFFFF
        elif name in ('str', 'strh', 'strb'):
            m = ops[1].mem
            place = regs.get(m.base, 0) + (regs.get(m.index, 0) if m.index else 0) + m.disp
            state = place if state is None and value[0] == MARK else state
            stored[place] = value[0]
    return {place - state: v for place, v in stored.items()} if state is not None else {}


def drivers(d):
    """{'pmb6270' or 'hitachi': (dummy bits or None, [(flags, [(op, group, tick, triggers)])])}"""
    found = set_ups(d)
    out = {}
    for name, address in zip(('pmb6270', 'hitachi'), found or ()):
        has = description(d, address)
        programs = []
        for at in struct.unpack_from(f'<{COUNT}I', d, has[PROGRAMS] - BASE):
            words, flags, events = struct.unpack_from('<3I', d, at - BASE)
            h = struct.unpack_from(f'<{2 * words}H', d, events - BASE)
            # Three halfwords an event; a last odd one fills the word up.
            programs.append((flags, [('RSCA'[h[i] >> 14], h[i] >> 9 & 31, h[i + 1], (h[i] & 0x1FF) << 16 | h[i + 2])
                                     for i in range(0, len(h) - 2, 3)]))
        # The older ones have another field there, their functions right behind it, and send 15 (hex) from a constant.
        dummy = has[DUMMY] if has[DUMMY + 2] < BASE else None
        out[name] = dummy, programs
    return out


def bank(program):
    """Bank 0's half."""
    events = program[1]
    return events[:len(events) // 2]


def text(e):
    return f'{e[0]}{e[1]}@{e[2]:X} {e[3]:X}'


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('fullflash', nargs='+')
    p.add_argument('-v', action='store_true', help='the events that differ')
    a = p.parse_args()
    all_of = {os.path.basename(f).rsplit('.', 1)[0]: drivers(open(f, 'rb').read()) for f in a.fullflash}
    for chip in 'pmb6270', 'hitachi':
        for name, found in all_of.items():
            if chip not in found:
                print(f'{name}: no {chip} driver found')
        have = {n: f[chip] for n, f in all_of.items() if chip in f}
        dummies = {}
        for name, (dummy, _) in have.items():
            dummies.setdefault(dummy, []).append(name)
        for dummy, names in dummies.items():
            print(f'{chip}: dummy bits {"a constant" if dummy is None else hex(dummy)}: {" ".join(names)}')
        same = 0
        for i in range(COUNT):
            groups = {}
            for name, (_, programs) in have.items():
                groups.setdefault(repr(programs[i]), []).append(name)
            order = sorted(groups.values(), key=len, reverse=True)
            same += len(order) < 2
            for names in order[1:]:
                print(f'{chip}: program {i} differs: {" ".join(names)}')
                if a.v:
                    ref, own = (have[n][1][i][1] for n in (order[0][0], names[0]))
                    print('  only ' + order[0][0] + ':', ', '.join(text(e) for e in ref if e not in own))
                    print('  only ' + names[0] + ':', ', '.join(text(e) for e in own if e not in ref))
        print(f'{chip}: {same} of {COUNT} programs the same in all')


if __name__ == '__main__':
    main()
