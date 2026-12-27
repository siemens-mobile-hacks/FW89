#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The reduced mode of the SGOLD stocks' panels while the light is off (doc/hw/sgold-small-panels.md,
"The panel's reduced mode"): when it comes, and what is sent.

    tools/re/stock_panel_rest.py [--check] FULLFLASH...           from the stock's code
    tools/re/stock_panel_rest.py --run [--keys 20:end] FULLFLASH...  from its run

One JSON object per file. From the code: the wait after the light went off (the literal the timer
module's code starts its timer with, none: at once), and for each panel of the type table the words of
its mode function for the modes 1 and 0, followed instruction by instruction with calls skipped. --check
compares both with FW89's (WORDS, tools/boardgen/r65_stock.py R65_PANEL_REST_TICKS). The CX75's and
M75's stocks have another panel table; only the wait is read there.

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
# between the two parts of the LR38826's mode 0.
WORDS = {
    0x2C: ([0xEF90, 0x4A40, 0x7F7F, 0xEE04, 0x4306],
           [0xEF90, 0x4A04, 0x7F3F, 0xEE04, 0x4306, 0xEF00, 0x7E8C, 0x8200, 0x7E8D]),
    0x2D: ([0x74, 0, 0x02, 0x76, 4, 0, 0x74, 0, 0x0B, 0x76, 0, 3, 0x74, 0, 0x07, 0x76, 0, 0x37,
            0x74, 0, 0x14, 0x76, 0xAF, 0],
           [0x74, 0, 0x02, 0x76, 4, 0, 0x74, 0, 0x0B, 0x76, 0, 0, 0x74, 0, 0x07, 0x76, 0, 0x37,
            0x74, 0, 0x14, 0x76, 0xAF, 0]),
    0x2A: ([0x26, 0], [0x13, 0x38, 0x26, 1]),
    # 0x25's parameter is the contrast, 0 as the tracer's memory has it.
    0x36: ([0x39], [0x25, 0, 0x11, 0x20, 0x38, 0x13, 0x36, 0, 0x3A, 5, 0xB4, 3, 8, 0xB, 0xE,
                    0xB5, 3, 8, 0xB, 0xE, 0xBA, 7, 0xD, 0x11, 0x29]),
}
BASE = 0xA0000000
RECORD, MODE_SLOT = 56, 9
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
    """Follows one ARM function: calls are recorded with r0 and skipped (they return 0), RAM starts
    as 0 and stays between calls of trace()."""

    def __init__(self, data):
        import capstone
        from capstone import arm
        self.data, self.mem, self.arm = data, {}, arm
        self.md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_ARM)
        self.md.detail = True
        self.reg = {getattr(arm, f'ARM_REG_R{k}'): k for k in range(13)}
        self.reg.update({arm.ARM_REG_SP: 13, arm.ARM_REG_LR: 14, arm.ARM_REG_PC: 15})

    def load(self, at, size):
        off = at - BASE
        if 0 <= off < len(self.data):
            return int.from_bytes(self.data[off:off + size], 'little')
        return self.mem.get(at, 0)

    def trace(self, pc, r0, limit=6000):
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
                if i.update_flags:
                    compare(res, 0)
            else:
                raise ValueError(f'{here:08X}: {i.mnemonic} {i.op_str}')
        raise ValueError('no end')


def mode_words(data, function):
    """The words of the modes 1 and 0, one after the other: the arguments of the function that is
    called with the most different ones."""
    tracer = Tracer(data)
    # The state's second byte says that the panel is set up; mode 0 of some returns without it.
    state = {tracer.load(a, 4) for a in _literals(data, function)}
    tracer.mem.update({s + 1: 1 for s in state if s >> 24 == 0xA8})
    modes = [tracer.trace(function, mode) for mode in (1, 0)]
    args = {}
    for target, arg in modes[0] + modes[1]:
        args.setdefault(target, set()).add(arg & 0xFFFF)
    send = max(args, key=lambda t: len(args[t]))
    return [[arg & 0xFFFF for target, arg in mode if target == send] for mode in modes]


def _literals(data, function):
    for at in range(function - BASE, function - BASE + 0x40, 4):
        op = int.from_bytes(data[at:at + 4], 'little')
        if op & 0x0F7F0000 == 0x051F0000:  # ldr rd, [pc, #+-imm]
            yield BASE + at + 8 + (op & 0xFFF if op >> 23 & 1 else -(op & 0xFFF))


def scan(path):
    data = Path(path).read_bytes()
    panels = {}
    for table in stock_display.tables(data)[:1]:
        at = int(table['address'], 16) - BASE
        for i, panel in enumerate(table['types']):
            # The first stocks (S66, S65, SP65) have another panel by the number 2A, on the 2C's driver.
            if panel['code'] == 0x2A and panel['width'] != 130:
                continue
            if panel['code'] in WORDS and panel['code'] not in panels:
                slot = at + RECORD * i + 4 * MODE_SLOT
                panels[panel['code']] = mode_words(data, int.from_bytes(data[slot:slot + 4], 'little'))
    return {'file': Path(path).name, 'phone': stock_light.phone_of(path), 'ticks': wait_ticks(data),
            'panels': panels}


def check(result):
    problems = []
    want = r65_stock.R65_PANEL_REST_TICKS.get(result['phone'])
    if result['ticks'] != want:
        problems.append(f'{result["file"]}: {result["ticks"]} ticks, FW89 {want}')
    for code, modes in result['panels'].items():
        if tuple(modes) != WORDS[code]:
            problems.append(f'{result["file"]}: panel {code:02X} sends other words')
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
    return {**result, 'panels': {f'{code:02X}': [' '.join(f'{w:X}' for w in mode) for mode in modes]
                                 for code, modes in result['panels'].items()}}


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
