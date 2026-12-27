#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How an SGOLD stock restarts itself, read from its own run (facts only:
doc/hw/sgold-s66-power.md, "Restart").

    tools/re/stock_restart.py FULLFLASH...           one JSON object per file
    tools/re/stock_restart.py --check FULLFLASH...   also compare with the sequence FW89 follows
    tools/re/stock_restart.py --code [--fw89 ELF...] FULLFLASH...

The stock restarts when it is switched off with a charger in: its mode manager takes every
start-up level down as for a switch-off and then resets into the charging mode instead of asking
the PMIC for its switch-off. The tool boots a copy of each dump in pmb887x-emu ($PMB887X_EMU,
through tools/emu/emu.py), puts the charger in, holds End, and reports the writes from End to the
reset: the PMIC's, the last level of each GPIO that changed, and the reset's own steps.

--check fails when those steps aren't TAIL below in that order, PM_WADOG isn't low with its last
edge at least 450 ms old, or the stock asks the PMIC to switch off. A stock that never restarted
is reported and fails too. test/emu/sgold_restart.py compares FW89's own restart with the same
TAIL.

--code needs no emulator: it executes the stock's own reset routine in Unicorn (GPL-2.0, optional and
not part of FW89, as in charge_compare.py; without it the tool exits 77) from eight states: the
watchdog's pin low or high, its last edge fresh or old, one flash die or two. Left out is only its
copy of the last crash record from RAM to RAM. Its writes to every
register, in order, and what it switches off in CP15 must be the same for every fullflash, and TAIL.
With --fw89 the hal_scu_reset() of each ELF (the image's nuttx.elf, the updater's updater.elf) runs
from the same states, at 104 and at 208 MHz, and must make the same writes. One difference is
allowed: from 208 MHz FW89 first puts the AHB back on the PLL, as the stocks have it.
"""
import argparse
import gc
import importlib.util
import itertools
import json
from pathlib import Path
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stock_light  # noqa: E402

ROOT = stock_light.ROOT
CHARGER = '/machine/peripheral/PMIC'
WRITE = re.compile(r'\[\s*([\d.]+)\] \[(\w+)\]\s+WRITE\[\d+\] ([0-9A-F]+): ([0-9A-F]+)')

PM_WADOG, DATA = 0xF4300118, 1 << 9
WADOG_MIN = 0.6 - 1e-6  # A140C8F0
RF_CLK = 0xF430010C
RST_CON = 0xF4400014
# Everything the reset writes from the flash bus's clock pin on (S66v34 0008775C, A082DCCC,
# A0838574), without the SCU watchdog's password accesses.
TAIL = [
    (RF_CLK, 0x100), (RF_CLK, 0x500),
    (0xF00000C0, 0x80520600), (0xF0000100, 0x88F21000),  # EBU_BUSCON0, BUSAP0
    (RF_CLK, 0x2100), (RF_CLK, 0x100),
    (0xF45000A0, 0x01070001), (0xF45000A4, 0x22000012),  # CGU_OSC, CON0
    (0xF45000A8, 0), (0xF45000AC, 0),  # CGU_CON1, CON2
    (0xF4400078, 0), (RST_CON, 0),  # SCU_BOOT_FLAG, RST_CON
]
# CS2, only where the stock found a second die: after CS0, with CS0's values.
CS2 = [(0xF00000D0, 0x80520600), (0xF0000110, 0x88F21000)]
WDTCON0 = 0xF4400024


def writes_of(text):
    """The writes of a trace: [(seconds, block, address, value)]."""
    return [(float(m[1]), m[2], int(m[3], 16), int(m[4], 16)) for m in WRITE.finditer(text)]


def until_reset(writes):
    for i, w in enumerate(writes):
        if w[2] == RST_CON:
            return writes[:i + 1]
    return None


def tail_of(writes):
    """The reset's own writes: from the last park of RF_CLK."""
    first = [i for i, w in enumerate(writes) if w[2:] == TAIL[0]]
    # RF_CLK = 0x100 is the park's first and last write.
    if len(first) < 2:
        return []
    return [w[2:] for w in writes[first[-2]:] if w[2] != WDTCON0]


def problems_of(writes):
    """What of a restart (writes up to SCU_RST_CON) isn't the stock's sequence."""
    out = []
    tail = tail_of(writes)
    want = TAIL[:4] + CS2 + TAIL[4:]
    if tail not in (TAIL, want):
        out.append('steps ' + ' '.join(f'{a:08X}={v:X}' for a, v in tail))
    wadog = [(w[0], w[3]) for w in writes if w[2] == PM_WADOG]
    edges = [t for (t, v), (_, p) in zip(wadog[1:], wadog) if (v ^ p) & DATA]
    if not wadog or wadog[-1][1] & DATA:
        out.append('PM_WADOG not low')
    elif edges and writes[-1][0] - edges[-1] < WADOG_MIN:
        out.append(f'PM_WADOG {writes[-1][0] - edges[-1]:.3f} s old')
    if any(w[1] == 'PMIC' and w[2] == 0x0E and w[3] & 4 for w in writes):
        out.append('PMIC switch-off asked for')
    return out


def describe(writes, since):
    """The restart's facts from `since` (seconds) on."""
    late = [w for w in writes if w[0] >= since]
    pins, before = {}, {}
    for t, block, a, v in writes:
        if block == 'GPIO' and 0xF4300020 <= a < 0xF4300300:
            (pins if t >= since else before)[(a - 0xF4300020) // 4] = v
    return {
        'seconds': round(writes[-1][0] - since, 3),
        'pmic': [f'{w[2]:02X}={w[3]:02X}' for w in late if w[1] == 'PMIC'],
        'pins': {n: f'{before.get(n, 0):X}->{v:X}' for n, v in sorted(pins.items())
                 if before.get(n) != v},
        'cs2': tail_of(writes)[4:6] == CS2,
    }


# system_reset (S66v34 A126F594) up to its first call but one: the record read, changed and written.
SYSTEM_RESET = struct.pack('<4I', 0xE92D4038, 0xE1A04000, 0xE1A0000D, 0xE1A05001)
RESET_REST = struct.pack('<4I', 0xE5DD0001, 0xE5CD0000, 0xE5CD4001, 0xE3A00001)
FLASH, RET, STM = 0xA0000000, 0xBFFF0000, 0xF4B00010
VIC_CON, WADOG_AGE = range(0xF2800030, 0xF28002C0, 4), {'fresh': 100000, 'old': 700000}
AHB = 0xF45000A8  # CGU_CON1
ADDRSEL2 = 0xF0000090
RECORD = 0x80000
STATES = [dict(zip(('pin', 'edge', 'dies'), s))
          for s in itertools.product((0, 1), WADOG_AGE, (1, 2))]


class Machine:
    """A reset routine on a CPU with registers that only remember what is written."""

    def __init__(self, state, load, fast=False):
        import unicorn as uc
        from unicorn import arm_const as arm
        self.arm, self.now = arm, 0x01010101 + WADOG_AGE[state['edge']]
        self.writes, self.cp15, self.vic, self.dtcm = [], set(), 0, 1
        self.edge = (0x01010101 / 1e6, 'REG', PM_WADOG, 0xD00 | state['pin'] * DATA)
        u = self.u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_ARM | uc.UC_MODE_ARM926)
        for at, size in ((0, 0x100000), (FLASH, 0x4000000), (0xA8000000, 0x1000000), (RET, 0x1000),
                         (0xF0000000, 0x8000000)):
            u.mem_map(at, size)
        # 01 everywhere: the stocks' watchdog is running, its last edge at 01010101.
        u.mem_write(0, b'\1' * 0x100000)
        u.mem_write(0xA8000000, b'\1' * 0x1000000)
        self.put(PM_WADOG, 0xD00 | state['pin'] * DATA)
        self.put(ADDRSEL2, 0xA2000020 | (state['dies'] == 2))
        self.put(AHB, 0x00420002 if fast else 0x00220002)
        self.put(WDTCON0, 0xED6800F3)
        load(self)
        u.reg_write(arm.UC_ARM_REG_CPSR, 0x13)
        u.reg_write(arm.UC_ARM_REG_SP, 0xA8F00000)
        u.reg_write(arm.UC_ARM_REG_LR, RET)
        u.hook_add(uc.UC_HOOK_MEM_READ, self.read, begin=STM, end=STM + 3)
        u.hook_add(uc.UC_HOOK_MEM_WRITE, self.write, begin=0xF0000000, end=0xF7FFFFFF)
        u.hook_add(uc.UC_HOOK_CODE, self.code)

    def put(self, at, *words):
        self.u.mem_write(at, struct.pack(f'<{len(words)}I', *words))

    def read(self, _u, _access, _at, _size, _value, _user):
        self.now += 250
        self.put(STM, self.now)

    def write(self, u, _access, at, _size, value, _user):
        if at in VIC_CON:
            self.vic += value == 0
            return
        self.writes.append((self.now / 1e6, 'REG', at, value & 0xFFFFFFFF))
        if at == RST_CON:
            u.emu_stop()

    def code(self, u, pc, size, _user):
        if size != 4:
            return
        word, = struct.unpack('<I', u.mem_read(pc, 4))
        if word & 0x0F000F10 != 0x0E000F10:  # MCR and MRC of p15
            return
        reads, reg = word >> 20 & 1, self.arm.UC_ARM_REG_R0 + (word >> 12 & 15)
        if word >> 16 & 15 == 1 and not reads:
            value = u.reg_read(reg)
            self.cp15 = {c for c in self.cp15 if c[0] != 'SCTLR'}
            self.cp15 |= {('SCTLR', n) for n in (0, 2, 12) if not value >> n & 1}
        elif word & 0x000F00EF == 0x00090001:  # the DTCM's region, which Unicorn hasn't
            if reads:
                u.reg_write(reg, self.dtcm)
            else:
                self.dtcm = u.reg_read(reg)
                self.cp15.add(('DTCM', self.dtcm & 1))
            u.reg_write(self.arm.UC_ARM_REG_PC, pc + 4)

    def run(self, at, *args):
        for n, v in enumerate(args):
            self.u.reg_write(self.arm.UC_ARM_REG_R0 + n, v)
        self.u.emu_start(at, RET, count=3000000)
        if not self.writes or self.writes[-1][2] != RST_CON:
            pc = self.u.reg_read(self.arm.UC_ARM_REG_PC)
            raise RuntimeError(f'{at:08X} never reset, at {pc:08X}')
        return self

    def result(self):
        """The writes from the last PM_WADOG level on, and what else is compared."""
        return {'writes': [w[2:] for w in self.writes if w[2] != WDTCON0], 'vic': self.vic,
                'cp15': sorted(self.cp15),
                'waited': round(self.writes[-1][0] - 0x01010101 / 1e6, 2)}


def word(data, at):
    return struct.unpack_from('<I', data, at - FLASH)[0]


def system_reset(data):
    at = [i for i in range(0, len(data) - 0x24, 4) if data[i:i + 16] == SYSTEM_RESET
          and data[i + 20:i + 36] == RESET_REST]
    if len(at) != 1:
        raise RuntimeError(f'{len(at)} reset routines')
    return FLASH + at[0]


def called(data, at):
    offset = word(data, at) & 0xFFFFFF
    return at + 8 + 4 * (offset - (offset >> 23 << 24))


def calls(data, at):
    """What a short function calls."""
    return [called(data, a) for a in range(at, at + 48, 4) if word(data, a) >> 24 == 0xEB]


def stock_reset(data, state):
    """The stock's restart into its normal mode (0x12)."""
    at = system_reset(data)
    # The first call after the record copies the crash record's bookkeeping in RAM: left out.
    crash_record = called(data, at + 0x34) + 4
    # The part that runs from SRAM: its copy in flash has BUSCON's and BUSAP's values as literals.
    values = struct.pack('<2I', *(v for _, v in TAIL[2:4]))
    pool = next(m.start() for m in re.finditer(re.escape(values), data) if m.start() % 4 == 0)
    start = next(i for i in range(pool - 4, 0, -4) if word(data, FLASH + i) >> 12 == 0xE59F0 and
                 word(data, FLASH + i + 4) == 0xE3A01F40)
    # Where it runs: the hand-over's second call (the flash bus) goes there through a veneer.
    bus = calls(data, called(data, at + 0x38))[1]
    veneer = next(c for c in calls(data, bus) if word(data, c) == 0xE51FF004)
    sram = word(data, veneer + 4)

    def load(m):
        import unicorn as uc
        m.u.mem_write(FLASH, data)
        m.u.mem_write(sram, data[start:start + 0x80])
        m.u.hook_add(uc.UC_HOOK_CODE, lambda u, pc, *_: u.reg_write(m.arm.UC_ARM_REG_PC, pc + 4),
                     begin=crash_record, end=crash_record)
        for i in range(start, start + 0x40, 4):
            insn, = struct.unpack_from('<I', data, i)
            if insn & 0xFFFFF000 == 0xE5D33000:  # ldrb r3, [r3, #n]: the second die's type
                ldr, = struct.unpack_from('<I', data, i - 4)
                base, = struct.unpack_from('<I', data, i - 4 + 8 + (ldr & 0xFFF))
                m.u.mem_write(base + (insn & 0xFFF), bytes([5 * (state['dies'] == 2)]))
    m = Machine(state, load).run(at, 0x12, 0)
    return m, bytes(m.u.mem_read(RECORD, 7))


def elf_of(path):
    """({symbol: address}, [(address, bytes)]) of an ELF."""
    data = Path(path).read_bytes()
    phoff, shoff = struct.unpack_from('<2I', data, 28)
    phnum, _, shnum = struct.unpack_from('<3H', data, 44)
    loads = []
    for i in range(phnum):
        kind, off, va, _, size, *_ = struct.unpack_from('<8I', data, phoff + 32 * i)
        if kind == 1 and size:
            loads.append((va, data[off:off + size]))
    sections = [struct.unpack_from('<10I', data, shoff + 40 * i) for i in range(shnum)]
    symbols = {}
    for s in sections:
        if s[1] == 2:
            names = sections[s[6]][4]
            for i in range(s[4], s[4] + s[5], 16):
                name, value = struct.unpack_from('<2I', data, i)
                end = data.index(0, names + name)
                symbols[data[names + name:end].decode()] = value
    return symbols, loads


def fw89_reset(elf, state, fast):
    symbols, loads = elf

    def load(m):
        for va, content in loads:
            m.u.mem_write(va, content)
        m.put(symbols['wadog_last_us'], 0x01010101)
        m.put(symbols['hal_stm_offset_lo'], 0)
    return Machine(state, load, fast).run(symbols['hal_scu_reset']).result()


def code(paths, elfs):
    """Runs every reset; returns the differences."""
    problems, first = [], None
    for path in paths:
        data, seen = Path(path).read_bytes(), []
        phone = stock_light.phone_of(path)
        for state in STATES:
            m, record = stock_reset(data, state)
            got = m.result()
            tail = tail_of(m.writes)
            want = TAIL[:4] + CS2 + TAIL[4:] if state['dies'] == 2 else TAIL
            if tail != want:
                problems.append(f'{phone} {state}: ' + ' '.join(f'{a:08X}={v:X}' for a, v in tail))
            problems += [f'{phone} {state}: {p}'
                         for p in problems_of([m.edge, *m.writes])]
            seen.append(got)
            del m
            gc.collect()  # its hooks refer to it: 100 MB each
        first = first or seen
        if seen != first:
            problems.append(f"{phone}: not as {stock_light.phone_of(paths[0])}'s")
        print(json.dumps({'file': str(path), 'phone': phone, 'system_reset': f'{system_reset(data):08X}',
                          'record': record.hex(' '), 'vic': seen[0]['vic'], 'cp15': seen[0]['cp15'],
                          'waited': [s['waited'] for s in seen]}), flush=True)
    for path in elfs:
        elf = elf_of(path)
        for fast, (state, want) in itertools.product((False, True), zip(STATES, first)):
            got = fw89_reset(elf, state, fast)
            if fast and (AHB, 0x00220002) in got['writes']:
                got['writes'].remove((AHB, 0x00220002))
            elif fast:
                problems.append(f'{path}: 208 MHz not left before the PLL')
            problems += [f'{path} {state} {"208" if fast else "104"} MHz: {k} {got[k]}, the stock {want[k]}'
                         for k in want if got[k] != want[k]]
        print(json.dumps({'elf': str(path), 'states': 2 * len(STATES)}), flush=True)
    return problems


def alive(pid_file):
    try:
        os.kill(int(pid_file.read_text()), 0)
        return True
    except (OSError, ValueError):
        return False


def run(path, phone, boot_s, wait_s, blocks, keep=None, sim='virtual'):
    """Returns (seconds of the End press, the writes up to the reset or None)."""
    name = f'{ROOT.name}-stock-restart-{phone}-{os.getpid()}'
    emu = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    quiet = {'cwd': ROOT, 'stdout': subprocess.DEVNULL, 'stderr': subprocess.DEVNULL}
    device = f'siemens-{phone}'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='stock-restart-') as d:
        flash = Path(d) / 'flash.bin'
        shutil.copyfile(path, flash)
        subprocess.run(emu + ['start', name, '--device', device, '--flash', str(flash), '--rw',
                              '--sim', sim, '--trace-io', blocks, '--trace-time'], check=True,
                       cwd=ROOT, stdout=subprocess.DEVNULL)
        run_dir = ROOT / 'build/run' / name
        trace = run_dir / 'trace.log'
        since, done = 0.0, None
        try:
            subprocess.run(emu + ['wait', name, '--seconds', str(boot_s)], check=True, **quiet)
            subprocess.run(emu + ['mon', name, f'qom-set {CHARGER} charger true'], check=True,
                           **quiet)
            subprocess.run(emu + ['wait', name, '--seconds', '5'], **quiet)
            for _ in range(4):
                # A screensaver or a question takes the first key.
                subprocess.run(emu + ['key', name, 'f4:200'], **quiet)
                seen = writes_of(trace.read_text(errors='replace'))
                since = seen[-1][0] if seen else 0.0
                subprocess.run(emu + ['key', name, 'f4:5000'], **quiet)
                deadline = time.monotonic() + wait_s
                while time.monotonic() < deadline and alive(run_dir / 'pid') and not done:
                    time.sleep(3)
                    done = until_reset(writes_of(trace.read_text(errors='replace')))
                if done or not alive(run_dir / 'pid'):
                    break
            if keep:
                subprocess.run(emu + ['wait', name, '--seconds', '8'], **quiet)
                subprocess.run(emu + ['shot', name, str(Path(keep) / f'{phone}.png')], **quiet)
        finally:
            subprocess.run(emu + ['stop', name], **quiet)
        done = done or until_reset(writes_of(trace.read_text(errors='replace')))
        if keep:
            late = [line for line in trace.read_text(errors='replace').splitlines()
                    if (m := WRITE.match(line)) and float(m[1]) >= since]
            (Path(keep) / f'{phone}.log').write_text('\n'.join(late) + '\n')
        shutil.rmtree(run_dir, ignore_errors=True)
        return since, done


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--code', action='store_true', help="execute the reset routines only")
    parser.add_argument('--fw89', action='append', default=[], metavar='ELF')
    parser.add_argument('--boot-seconds', type=float, default=25,
                        help='phone seconds from the start to the charger (default 25)')
    parser.add_argument('--wait', type=float, default=60,
                        help='host seconds to wait for the reset after each hold')
    parser.add_argument('--sim', default='virtual', help="emu.py's; none for the SP65")
    parser.add_argument('--blocks', default='PMIC,GPIO,SCU,CGU,EBU')
    parser.add_argument('--keep', help='folder for the writes from End on and a picture after '
                        'the reset')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    if args.code:
        if not importlib.util.find_spec('unicorn'):
            print('Unicorn is not installed (optional, not part of FW89): nothing was compared')
            return 77
        problems = code(args.fullflash, args.fw89)
        for p in problems:
            print('MISMATCH', p, file=sys.stderr)
        return 1 if problems else 0
    failed = 0
    for path in args.fullflash:
        phone = stock_light.phone_of(path)
        result = {'file': str(path), 'phone': phone}
        if phone:
            since, writes = run(path, phone, args.boot_seconds, args.wait, args.blocks, args.keep,
                                args.sim)
            if writes:
                result.update(describe(writes, since))
                result['problems'] = problems_of(writes)
            else:
                result['problems'] = ['no restart seen']
        else:
            result['problems'] = ['phone not recognised']
        print(json.dumps(result), flush=True)
        failed += bool(result['problems'])
    return 1 if args.check and failed else 0


if __name__ == '__main__':
    sys.exit(main())
