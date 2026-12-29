#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The reduced mode of the SGOLD stocks' panels while the light is off, and the registers the stocks
send again every few seconds (doc/hw/sgold-small-panels.md, "The panel's reduced mode" and "The
periodic register list"): when they come, and what is sent. And the words of a switch-off.

    tools/re/stock_panel_rest.py [--check] FULLFLASH...           from the stock's code
    tools/re/stock_panel_rest.py --run [--keys 20:end] FULLFLASH...  from its run

One JSON object per file. From the code: the wait after the light went off (the literal the timer
module's code starts its timer with, none: at once), the period of the display driver's refresh timer,
and for each panel of the type table the words of its mode function for the modes 1 and 0 and of its
refresh function in both, followed instruction by instruction from the panel's start on, with calls
skipped. --check compares them with FW89's (WORDS, REFRESH, tools/boardgen/r65_stock.py
R65_PANEL_REST_TICKS, R65_PANEL_REFRESH_TICKS).

--run boots a copy of each dump in pmb887x-emu ($PMB887X_EMU) with DIF, PMIC and KEYPAD traced, waits
for the timeout and 30 s more and presses a key. Prints the words of that time that no transfer before
had, with the seconds since the light went off, and the words and the light after the key (ms). --keys:
keys to press first (guest second:key), for a stock that starts in a dialog: only the main screen
reduces the panel. A burst of more than 200 words is a frame, of which only the start counts.
"""
import argparse
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools/re'), str(ROOT / 'tools/boardgen')]
import r65_stock  # noqa: E402
import stock_display  # noqa: E402
import stock_light  # noqa: E402

# What FW89 sends (hal/src/dif/sgold_display.c), and the ticks before the select is released and
# between the two parts of the LR38826's mode 0. A panel's contrast is 0, as the tracer has it.
_CODE36 = [0x25, 0, 0x11, 0x20, 0x38, 0x13, 0x36, 0, 0x3A, 5, 0xB4, 3, 8, 0xB, 0xE,
           0xB5, 3, 8, 0xB, 0xE, 0xBA, 7, 0xD, 0x11, 0x29]
_CODE37 = [0xD1, 0x94, 0x20, 0xF, 0x82, 0, 0xCA, 0, 0x27, 0, 0xA9, 0xFB, 1, 0x81, 0, 5, 0xA7, 0xBC, 2,
           1, 0, 0xBB, 2, 0xF1, 0xC0, 0, 0, 0xF7, 0x28, 0xE, 5, 0xF2, 0xC, 0x16, 0xAF, 0xA7]
_CODE39 = [0x2C, 2, 1, 0x20, 0xF, 0x26, 1, 0x26, 9, 0x26, 0xB, 0x26, 0xF, 0x28, 2, 0x2E, 0x45, 0, 0x53,
           0, 0x10, 0x22, 0x40, 0, 0x22, 0x22, 0x24, 0x22, 0x2A, 0, 0x2B, 0x80, 0x34, 0x10, 0x36, 1,
           0x53, 0, 0x55, 0, 0x51]
WORDS = {
    0x2C: ([0xEF90, 0x4A40, 0x7F7F, 0xEE04, 0x4306],
           [0xEF90, 0x4A04, 0x7F3F, 0xEE04, 0x4306, 0xEF00, 0x7E8C, 0x8200, 0x7E8D]),
    0x2D: ([0x74, 0, 0x02, 0x76, 4, 0, 0x74, 0, 0x0B, 0x76, 0, 3, 0x74, 0, 0x07, 0x76, 0, 0x37,
            0x74, 0, 0x14, 0x76, 0xAF, 0],
           [0x74, 0, 0x02, 0x76, 4, 0, 0x74, 0, 0x0B, 0x76, 0, 0, 0x74, 0, 0x07, 0x76, 0, 0x37,
            0x74, 0, 0x14, 0x76, 0xAF, 0]),
    0x2A: ([0x26, 0], [0x13, 0x38, 0x26, 1]),
    0x36: ([0x39], _CODE36),
    0x37: ([0x95], _CODE37),
    0x39: ([0x20, 1, 0x20, 0, 0x22, 3, 0x26, 0, 0x50, 0x2D], _CODE39),
}
# The refresh in the modes 0 and 1. Code 32's isn't compared: the stock starts the panel again.
_CURVES = [0x0003, 0x070B, 0x0F13, 0x171B, 0x1F23, 0x272B, 0x2F33, 0x373B]
_CODE28 = [0x8000, 0x0682, 0x0101, 0x0082, 0x8100, 0x0117, 0, 0, 0x009D, 0x0E03, 0, 0x041A, 0x0500,
           0x512E, 0, 0x00A0, *_CURVES, 0x303F, 0xC000, 0x0307, 0x0B0F, 0x1317, 0x1B1F, 0x2327, 0x2B2F,
           0x3337, 0x3B50, 0x3FE0, *_CURVES, 0x703F]
_CODE29 = [0x2C00, 0x0201, 0x1030, 0x2001, 0x2201, 0x2405, 0x260F, 0x2800, 0x2A00, 0x3001, 0x3201, 0x3482,
           0x4000, 0x5500, 0x5100]
_CODE2A = [0x10, 0xB0, 0xCA, 0, 0xD, 0x98, 0x82, 0xB, 0, 0x80, 0xB1, 0, 0x20, 0x10, 1, 0, 0x10, 0x10, 0x10,
           0x10, 0x20, 0x40, 0x82, 8, 0x44, 0x21, 0x12, 0x24, 0x92, 0x95, 0x2A, 0x95, 0x6A, 0xDB, 0xBF,
           0xFF, 0, 0, 0, 0, 0, 0, 0, 0x3A, 5, 0x11, 0x29]
_CODE2D = [word for index, high, low in (
    (0, 0, 1), (4, 0, 0), (0xC, 0, 1), (3, 0, 0xC), (0xE, 0x2D, 0x1F), (0xD, 4, 0x14), (1, 2, 0x15),
    (0xF, 0, 0), (0x11, 0, 0), (6, 0, 0), (5, 0, 0x30), (0x15, 0, 0), (0x16, 0x83, 0), (0x17, 0xAF, 0),
    (0x20, 0, 0), (0x30, 0, 0), (0x31, 4, 0), (0x32, 2, 7), (0x33, 7, 0), (0x34, 0, 5), (0x35, 7, 3),
    (0x36, 7, 7), (0x37, 0, 7), (0x3A, 0x12, 0), (0x3B, 0, 9)) for word in (0x74, 0, index, 0x76, high, low)]
_STEPS = [0, 2, 4, 6, 8, 0xA, 0xC, 0xF]
_CODE2F = [0x3A, 5, 0x26, 1, 0x2A, 1, 0x82, 0x2B, 1, 0x82, 0x36, 0x10, 0x35, 1, 0x25, 0, 0xB6, 4, 0x6A, 0x22,
           0xB7, 0x11, 2, 0x15, 0xBA, 0x3C, 2, 0xBB, 0xDC, 0xB1, 3, 0xBC, 0x10, 5, 0x40, 0x22, 0xBE, 0x81,
           0xC0, 0, 0xC1, 0x21, 0xC2, 0, 0xB3, 4, 0x2A, 0x29, 0x25, 0x53, 0x66, 0x6B, 0xDB, 0xDE, 0xFD,
           0x5E, 0xB7, 0x2A, 0x25, 0x91, 0x90, 0, 0xB4, *[0xAA] * 16, 0, 0x2D, *_STEPS, *_STEPS, 0, 5, 0xA,
           0xF, 0x11, 0x29, 0x38, 0x13]
_CODE31 = [0, 0, 1, 0x10, 0x1F, 0x92, 0x11, 0, 0x14] * 2 + [
    0x28, 0, 6, 2, 0, 0, 0x12, 4, 0xB, 3, 0x68, 0x30, 1, 0x31, 0xAF, 7, 0, 0x33, 0x44, 0x83, 0, 0x45, 0xAF, 0,
    0x2C, 0x30, 0, 0x2D, 0x31, 0xF]
_CODE3D = [0x21, 0, 0, 0x44, 0x83, 0, 0x45, 0xAF, 0, 0x22]
REFRESH = {
    0x28: (_CODE28, _CODE28), 0x29: (_CODE29, _CODE29), 0x2A: (_CODE2A, []), 0x2D: (_CODE2D, []),
    0x2F: (_CODE2F, _CODE2F), 0x31: (_CODE31, _CODE31), 0x36: (_CODE36, [0x39]),
    0x37: (_CODE37, [0xD1, 0x95, *_CODE37[2:]]), 0x39: (_CODE39, [0x2D, *_CODE39[1:]]),
    0x3D: (_CODE3D, _CODE3D),
}

# The switch-off. The 132x176 panels' words are in test/emu/sgold_click_off.py and the driver only.
OFF = {
    0x28: [0x1501, 0x1B03], 0x29: [0x2D00, 0x2600, 0x0200], 0x2A: [0x28, 0x10], 0x2F: [0x28, 0x10],
    0x36: [0x28, 0x10], 0x37: [0xAE, 0x95, 0xD3], 0x39: WORDS[0x39][0], 0x3C: [0x28, 0xC8, 0, 0, 0x10],
    0x3D: [7, 0, 0, 0x10, 0x1F, 0x93],
}

BASE = 0xA0000000
# A record of the type table: the panel's start, its refresh and its mode function.
RECORD, SLOTS, OFF_SLOT = 56, (2, 3, 9), 4
# The CX75's and M75's table: number, code, then the functions.
SIRIUS_RECORD, SIRIUS_CODES = 60, (0x30, 0x31, 0x32)
# The event handler of the timer's module: event 0x101 (the light is off) or 0x100.
MODULE = re.compile(rb'\x01\x1c.\x4a\xff\x39\x02\x39\x10\x3a\x00\x29', re.S)

WORD = re.compile(rb'\[\s*([\d.]+)\] \[DIF\] WRITE\[\d\] F1B00020: ([0-9A-F]+)')
LIGHT = re.compile(rb'\[\s*([\d.]+)\] \[PMIC\] WRITE\[\d+\] (07|12): ([0-9A-F]{2})')
KEYPAD = re.compile(rb'\[\s*([\d.]+)\] \[KEYPAD\]')
VBOOST_EN = 0x04
GAP, FRAME = 0.0015, 200
START_S = 5  # the light's switch is written at the start too


def parse(lines):
    """[(time, words)] of the DIF's bursts, [(time, register, value)] of the light, the keypad's times."""
    bursts, light, keys, last = [], [], [], -1.0
    for line in lines:
        if m := WORD.match(line):
            t = float(m[1])
            if t - last > GAP or not bursts:
                bursts.append((t, []))
            bursts[-1][1].append(int(m[2], 16))
            last = t
        elif m := LIGHT.match(line):
            light.append((float(m[1]), int(m[2], 16), int(m[3], 16)))
        elif m := KEYPAD.match(line):
            keys.append(float(m[1]))
    return bursts, light, keys


def wait_ticks(data):
    """The timer's ticks, 0 for a stock whose module starts none; None: no module."""
    hits = [m.start() for m in MODULE.finditer(data)]
    if len(hits) != 1:
        return None
    small = set()
    for at in range(hits[0] - 0xE0, hits[0] + 0x40, 2):
        op = int.from_bytes(data[at:at + 2], 'little')
        if op >> 11 == 9:  # ldr rd, [pc, #imm]
            lit = (at + 4 & ~3) + (op & 0xFF) * 4
            value = int.from_bytes(data[lit:lit + 4], 'little')
            if 0 < value < 0x10000:
                small.add(value)
    return max(small, default=0)


class Tracer:
    """Follows one ARM function: calls are recorded with r0 and skipped (they return 0) but for those
    to an address in enter; RAM starts as 0 and stays between calls of trace()."""

    def __init__(self, data, enter=()):
        import capstone
        from capstone import arm
        self.data, self.mem, self.arm, self.enter = data, {}, arm, enter
        self.md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_ARM)
        self.md.detail = True
        self.reg = {getattr(arm, f'ARM_REG_R{k}'): k for k in range(13)}
        self.reg.update({arm.ARM_REG_SP: 13, arm.ARM_REG_LR: 14, arm.ARM_REG_PC: 15})

    def load(self, at, size):
        off = at - BASE
        if 0 <= off < len(self.data):
            return int.from_bytes(self.data[off:off + size], 'little')
        return self.mem.get(at, 0)

    def trace(self, pc, r0, limit=400000):
        arm, mask, end = self.arm, 0xFFFFFFFF, 0xDEAD0000
        r = [0] * 16
        r[0], r[13], r[14] = r0, 0x1000, end
        flags, calls = {'n': 0, 'z': 0, 'c': 0, 'v': 0}, []

        def value(op):
            if op.type == arm.ARM_OP_IMM:
                return op.imm & mask
            v, n = r[self.reg[op.reg]], op.shift.value
            shift = {arm.ARM_SFT_LSL: v << n, arm.ARM_SFT_LSR: v >> n,
                     arm.ARM_SFT_ASR: (v - (v >> 31 << 32)) >> n}
            return shift.get(op.shift.type, v) & mask

        def compare(a, b):
            total = a + (~b & mask) + 1
            res = total & mask
            flags.update(n=res >> 31, z=int(res == 0), c=int(total > mask),
                         v=((a ^ b) & (a ^ res)) >> 31)

        def holds(cc):
            n, z, c, v = (flags[k] for k in 'nzcv')
            return {arm.ARM_CC_EQ: z, arm.ARM_CC_NE: not z, arm.ARM_CC_HS: c, arm.ARM_CC_LO: not c,
                    arm.ARM_CC_HI: c and not z, arm.ARM_CC_LS: not c or z, arm.ARM_CC_GE: n == v,
                    arm.ARM_CC_LT: n != v, arm.ARM_CC_GT: not z and n == v,
                    arm.ARM_CC_LE: z or n != v}.get(cc, True)

        for _ in range(limit):
            if pc == end:
                return calls
            i = next(self.md.disasm(self.data[pc - BASE:pc - BASE + 4], pc, 1))
            r[15] = pc + 8
            name, ops, here = i.insn_name(), i.operands, pc
            pc += 4
            if not holds(i.cc):
                continue
            if name in ('bl', 'blx'):
                if value(ops[0]) in self.enter:
                    r[14], pc = pc, value(ops[0])
                    continue
                calls.append((value(ops[0]), r[0]))
                r[0] = 0
            elif name in ('b', 'bx'):
                pc = value(ops[0])
            elif name in ('push', 'pop', 'ldm'):
                regs = [self.reg[o.reg] for o in (ops[1:] if name == 'ldm' else ops)]
                base = self.reg[ops[0].reg] if name == 'ldm' else 13
                start = r[base] - 4 * len(regs) if name == 'push' else r[base]
                for k, n in enumerate(regs):
                    if name == 'push':
                        self.mem[start + 4 * k] = r[n]
                    else:
                        r[n] = self.load(start + 4 * k, 4)
                if name != 'ldm':
                    r[13] = start if name == 'push' else start + 4 * len(regs)
                if 15 in regs and name != 'push':
                    pc = r[15]
            elif name in ('ldr', 'ldrb', 'ldrh', 'str', 'strb', 'strh'):
                mem, size = ops[1].mem, {'b': 1, 'h': 2}.get(name[3:], 4)
                at = r[self.reg[mem.base]] + mem.disp
                if mem.index:
                    at += r[self.reg[mem.index]] << ops[1].shift.value
                at &= mask
                if name[0] == 'l':
                    r[self.reg[ops[0].reg]] = self.load(at, size)
                else:
                    self.mem[at] = r[self.reg[ops[0].reg]] & (1 << 8 * size) - 1
            elif name == 'mul':
                r[self.reg[ops[0].reg]] = value(ops[1]) * value(ops[2]) & mask
            elif name in ('lsl', 'lsr'):
                a, n = value(ops[1]), value(ops[2]) if len(ops) == 3 else 0
                r[self.reg[ops[0].reg]] = (a << n if name == 'lsl' else a >> n) & mask
            elif name in ('cmp', 'tst'):
                a, b = value(ops[0]), value(ops[1])
                compare(a & b if name == 'tst' else a, 0 if name == 'tst' else b)
            elif name in ('mov', 'add', 'sub', 'orr', 'and', 'bic', 'mvn'):
                a, b = value(ops[-2]) if len(ops) > 2 else 0, value(ops[-1])
                if len(ops) == 4 or (len(ops) == 3 and ops[1].type == arm.ARM_OP_IMM):
                    # an immediate in its encoded form: value, rotation
                    a = value(ops[1]) if len(ops) == 4 else 0
                    v, n = value(ops[-2]), value(ops[-1])
                    b = (v >> n | v << 32 - n) & mask if n else v
                res = {'mov': b, 'mvn': ~b, 'add': a + b, 'sub': a - b, 'orr': a | b, 'and': a & b,
                       'bic': a & ~b}[name] & mask
                r[self.reg[ops[0].reg]] = res
                if self.reg[ops[0].reg] == 15:
                    pc = res  # a switch's table of branches
                if i.update_flags:
                    compare(res, 0)
            else:
                raise ValueError(f'{here:08X}: {i.mnemonic} {i.op_str}')
        raise ValueError('no end')


def panel_words(data, start, refresh, mode, off=None):
    """What a panel is sent, from its start on, a list of words each: for mode 1, for mode 0 after
    it, by the refresh in mode 0 and by the refresh in mode 1. Words are the arguments of the
    functions called with many different ones: one sends all, or one commands and one parameters. A
    code 32's refresh starts the panel again (the words after its start count). With off, the switch-off's
    too."""
    tracer = Tracer(data, (refresh,))
    tracer.trace(start, 0)
    again, reduced, again_reduced, full = (
        tracer.trace(function, arg) for function, arg in ((refresh, 0), (mode, 1), (refresh, 0), (mode, 0)))
    last = tracer.trace(off, 0) if off else []
    args = {}
    for target, arg in again + again_reduced + reduced + full + last:
        args.setdefault(target, set()).add(arg & 0xFFFF)
    most = max(args, key=lambda t: len(args[t]), default=None)
    sends = {t for t in args if len(args[t]) >= (3 if t == most else 6)}
    if last and last[-1][1] & 0xFFFF:
        sends.add(last[-1][0])  # the last command of 37 and 39 has a function of its own
    return [[arg & 0xFFFF for target, arg in run if target in sends]
            for run in (reduced, full, again, again_reduced, last)[:5 if off else 4]]


def refresh_ticks(data):
    """The period of the display driver's refresh timer: an ARM function that calls something under a
    condition, aligns its literal with the paging blocks and starts itself again."""
    found, at = set(), -1
    while (at := data.find(b'\x00\x20\xa0\xe1', at + 1)) >= 0:  # mov r2, r0
        if at % 4 or at < 0x60:
            continue
        ops = struct.unpack_from('<19I', data, at - 0x40)
        if ops[14] & 0xFF7FF000 != 0xE51F0000 or ops[15] >> 24 not in (0xEB, 0xFA, 0xFB):
            continue
        own = _literal(data, at + 8)
        if own is None or not at - 0x60 < own - BASE < at:
            continue
        calls = data[own - BASE + 3:at:4]
        ticks = _literal(data, at - 8)
        if (0x0B in calls or 0x1B in calls) and ticks and ticks < 0x10000:
            found.add(ticks)
    return found.pop() if len(found) == 1 else None


def _literal(data, at):
    """The word an ldr rd, [pc, #imm] at this offset loads, None for another instruction."""
    op = int.from_bytes(data[at:at + 4], 'little')
    if op & 0x0F7F0000 != 0x051F0000:
        return None
    lit = at + 8 + (op & 0xFFF if op >> 23 & 1 else -(op & 0xFFF))
    return int.from_bytes(data[lit:lit + 4], 'little') if 0 <= lit < len(data) else None


def panel_table(data):
    """[(code, width, offset of the record)] of the main display's type table."""
    for table in stock_display.tables(data)[:1]:
        at = int(table['address'], 16) - BASE
        return [(p['code'], p['width'], at + RECORD * i) for i, p in enumerate(table['types'])]
    first = b''.join(struct.pack('<2I', i, code).ljust(SIRIUS_RECORD, b'.')
                     for i, code in enumerate(SIRIUS_CODES))
    found = re.search(b''.join(b'....' if k % SIRIUS_RECORD >= 8 else re.escape(first[k:k + 4])
                               for k in range(0, len(first), 4)), data, re.S)
    if not found:
        return []
    at = found.start()
    return [(code, 132, at + SIRIUS_RECORD * i) for i, code in enumerate(SIRIUS_CODES)]


def scan(path):
    data = Path(path).read_bytes()
    panels, refresh, off = {}, {}, {}
    for code, width, at in panel_table(data):
        # The first stocks (S66, S65, SP65) have another panel by the numbers 27 to 2A, on the 2C's driver.
        if code in panels or (width != 130 and 0x27 <= code <= 0x2A):
            continue
        start, again, mode = (struct.unpack_from('<I', data, at + 4 * k)[0] for k in SLOTS)
        if code in SIRIUS_CODES:
            reduced, full, *refresh[code] = panel_words(data, start, again, mode)
        else:
            reduced, full, *refresh[code], off[code] = panel_words(
                data, start, again, mode, struct.unpack_from('<I', data, at + 4 * OFF_SLOT)[0])
        panels[code] = [reduced, full]
    return {'file': Path(path).name, 'phone': stock_light.phone_of(path), 'ticks': wait_ticks(data),
            'refresh_ticks': refresh_ticks(data), 'panels': panels, 'refresh': refresh, 'off': off}


def check(result):
    problems = []
    want = r65_stock.R65_PANEL_REST_TICKS.get(result['phone'])
    if result['ticks'] != want:
        problems.append(f'{result["file"]}: {result["ticks"]} ticks, FW89 {want}')
    want = r65_stock.R65_PANEL_REFRESH_TICKS.get(result['phone'])
    if result['refresh_ticks'] != want:
        problems.append(f'{result["file"]}: refresh every {result["refresh_ticks"]} ticks, FW89 {want}')
    for code, modes in result['panels'].items():
        if code in WORDS and tuple(modes) != WORDS[code]:
            problems.append(f'{result["file"]}: panel {code:02X} sends other words')
        if code != 0x32 and tuple(result['refresh'][code]) != REFRESH.get(code, ([], [])):
            problems.append(f'{result["file"]}: panel {code:02X} gets another list')
    for code, words in result['off'].items():
        if code in OFF and words != OFF[code]:
            problems.append(f'{result["file"]}: panel {code:02X} is switched off with {words}')
    return problems


def head(words):
    return tuple(words[:12]) if len(words) > FRAME else tuple(words)


def report(bursts, light, keys):
    """The new words between light-off and the key, and the order at the key."""
    off = [t for t, r, v in light if r == 7 and not v & VBOOST_EN and t > START_S]
    if not off:
        return None
    off = off[0]
    key_at = next((t for t in keys if t > off), float('inf'))
    seen = {head(w) for t, w in bursts if t < off}
    out = []
    for t, w in bursts:
        if off <= t < key_at and head(w) not in seen:
            seen.add(head(w))
            out.append([round(t - off, 2), ' '.join(f'{x:X}' for x in head(w))])
    woke = [[round((t - key_at) * 1000, 1), ' '.join(f'{x:X}' for x in head(w))]
            for t, w in bursts if t >= key_at][:6]
    lit = [[round((t - key_at) * 1000, 1), f'{r:02X}={v:02X}'] for t, r, v in light if t >= key_at][:3]
    return {'off_at': round(off, 2), 'new_words': out, 'key_words_ms': woke, 'key_light_ms': lit}


def run(path, phone, keys, seconds):
    name = f'{ROOT.name}-panel-rest-{phone}'
    emu = [sys.executable, str(ROOT / 'tools/emu/emu.py')]

    def call(*args):
        return subprocess.run(emu + list(args), check=True, cwd=ROOT, stdout=subprocess.DEVNULL)
    trace = ROOT / 'build/run' / name / 'trace.log'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='panel-rest-') as d:
        flash = Path(d) / 'flash.bin'
        shutil.copyfile(path, flash)
        call('start', name, '--device', f'siemens-{stock_light.DEVICE.get(phone, phone)}', '--flash',
             str(flash), '--sim', 'virtual', '--trace-io', 'DIF,PMIC,KEYPAD', '--trace-time')
        try:
            at = 0
            for when, key in keys:
                call('wait', name, '--seconds', str(when - at))
                call('key', name, f'{key}:100')
                at = when
            call('wait', name, '--seconds', str(seconds - at))
            call('key', name, '5:200')
            call('wait', name, '--seconds', '3')
        finally:
            subprocess.run(emu + ['stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
        with open(trace, 'rb') as f:
            events = parse(f)
        shutil.rmtree(trace.parent, ignore_errors=True)
    return report(*events)


def shown(result):
    """scan()'s result with the words in hexadecimal."""
    return {**result, **{key: {f'{code:02X}': [' '.join(f'{w:X}' for w in words) for words in lists]
                               for code, lists in result[key].items()} for key in ('panels', 'refresh')},
            'off': {f'{code:02X}': ' '.join(f'{w:X}' for w in words) for code, words in result['off'].items()}}


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--run', action='store_true')
    parser.add_argument('--keys', default='', help='guest second:key,... before the light goes off')
    parser.add_argument('--seconds', type=float, default=80, help='when the last key comes')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    keys = [(float(k.split(':')[0]), k.split(':')[1]) for k in args.keys.split(',') if k]
    problems = []
    for path in args.fullflash:
        if args.run:
            phone = stock_light.phone_of(path)
            print(json.dumps({'file': Path(path).name, 'phone': phone,
                              'rest': run(path, phone, keys, args.seconds)}), flush=True)
            continue
        result = scan(path)
        print(json.dumps(shown(result)), flush=True)
        problems += check(result)
    for p in problems if args.check else ():
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems and args.check else 0


if __name__ == '__main__':
    sys.exit(main())
