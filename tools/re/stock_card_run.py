#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What an SGOLD stock writes to its display bridge's card controller, read from its own code (facts
only: doc/hw/sgold-s66-card.md, "What the stocks do").

    tools/re/stock_card_run.py FULLFLASH...           the accesses of every scenario
    tools/re/stock_card_run.py --check FULLFLASH...   also compare them with SEQUENCES, FW89's test
    tools/re/stock_card_run.py --write FULLFLASH...   write SEQUENCES from the dumps

Runs the stock's bridge wake and sleep and its card driver, protocol and interrupt handler in unicorn
(pip install unicorn) on a model of the bridge and of an MMC. The routines' addresses are in STOCKS,
one row per firmware version. The RTOS, the DMA and the DIF are stubs.

SEQUENCES has one section per phone and scenario: W register value, R 6004 or 6106 (the reads the
stock decides by), T a sleep in ticks, F a block through the FIFO. The host test platform.test_sd_s66
compares FW89's driver with the same file.
"""
import argparse
from pathlib import Path
import re
import struct
import sys

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_INTR, UC_MODE_ARM, Uc
from unicorn.arm_const import (UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0,
                               UC_ARM_REG_SP)

ROOT = Path(__file__).resolve().parents[2]
SEQUENCES = ROOT / 'test/host/platform/sgold_card.seq'
FIELDS = ('sleep irq_on irq_off wr rd dma_mode hisr state dma_read dma_write post awake '
          'cinit power dispatch irq dma_done callbacks init read write data wake_up asleep').split()
# The mobile type's routine, for the two stocks whose wake tests it, and the type of their phone.
MOBILE_TYPE = {'S65v58': (0xA1253580, 6), 'SP65': (0xA124C530, 3)}
STOCKS = {
    'S66v34': ((0xA11C32AC, 0xEBFFFFDA), (
        0xA082AF1C, 0xA096E710, 0xA096E72C, 0xA096E7B0, 0xA096E8D4, 0xA0970130,
        0xA10BDD74, 0xA10BE1DC, 0xA11D2FE0, 0xA11D33F4, 0xA12E4C40, 0xA12E5044,
        0xA1395AE4, 0xA1395A90, 0xA1396370, 0xA1396444, 0xA1396530, 0xA11C3BEC,
        0xA11C3294, 0xA11C35FC, 0xA11C39EC, 0xA847B00C, 0xA12E522C, 0xA12E54FC),
        (0xA152AAB4, 0xA152ACE0, 0xA152AE80, 0xA14B6F50, 0xA14B6F64, 0xA14F9228)),
    'S65v58': ((0xA1257250, 0xEBFFFFDA), (
        0xA082AD68, 0xA129F9AC, 0xA129F9C8, 0xA129FA4C, 0xA129FB70, 0xA12A13CC,
        0xA129EBEC, 0xA129F054, 0xA129D9A8, 0xA129DDBC, 0xA125444C, 0xA1254850,
        0xA12A3DF4, 0xA12A3DA0, 0xA12A4680, 0xA12A4754, 0xA12A4840, 0xA1257B90,
        0xA1257238, 0xA12575A0, 0xA1257990, 0xA86CBC00, 0xA1254A38, 0xA1254D40),
        (0xA122F654, 0xA122F880, 0xA122FA20, 0xA12A7890, 0xA12A78A4, 0xA1669A98)),
    'SP65': ((0xA1250200, 0xEBFFFFDA), (
        0xA082AD68, 0xA1299EF8, 0xA1299F14, 0xA1299F98, 0xA129A0BC, 0xA129B918,
        0xA1299138, 0xA12995A0, 0xA1297EF4, 0xA1298308, 0xA124D3FC, 0xA124D800,
        0xA129E340, 0xA129E2EC, 0xA129EBCC, 0xA129ECA0, 0xA129ED8C, 0xA1250B40,
        0xA12501E8, 0xA1250550, 0xA1250940, 0xA86797C0, 0xA124D9E8, 0xA124DCF0),
        (0xA122A308, 0xA122A534, 0xA122A6D4, 0xA12A1DDC, 0xA12A1DF0, 0xA165DA0C)),
    'CX75v13': ((0xA0A8B258, 0xEBFFFFDA), (
        0xA020D930, 0xA0ABC71C, 0xA0ABC738, 0xA0ABC7BC, 0xA0ABC8E0, 0xA0ABE1D0,
        0xA0ABB910, 0xA0ABBD7C, 0xA0ABA6DC, 0xA0ABAAF0, 0xA0A88910, 0xA0A88CF0,
        0xA0AC0BD4, 0xA0AC0B80, 0xA0AC1460, 0xA0AC1534, 0xA0AC1620, 0xA0A8BBAC,
        0xA0A8B240, 0xA0A8B5A8, 0xA0A8B998, 0xA8517618, 0xA0A88DFC, 0xA0A890D0),
        (0xA07CB844, 0xA07CBA70, 0xA07CBC10, 0xA0AC4D44, 0xA0AC4D58, 0xA0EF11AC)),
    'CX75v25': ((0xA0A8D564, 0xEBFFFFDA), (
        0xA020D9D4, 0xA0ABE95C, 0xA0ABE978, 0xA0ABE9FC, 0xA0ABEB20, 0xA0AC0410,
        0xA0ABDB50, 0xA0ABDFBC, 0xA0ABC91C, 0xA0ABCD30, 0xA0A8AC18, 0xA0A8AFF8,
        0xA0AC2F74, 0xA0AC2F20, 0xA0AC39F0, 0xA0AC3AD0, 0xA0AC3BE4, 0xA0A8DED4,
        0xA0A8D54C, 0xA0A8D8B4, 0xA0A8DCB4, 0xA851761C, 0xA0A8B104, 0xA0A8B3D8),
        (0xA07CCF58, 0xA07CD184, 0xA07CD324, 0xA0AC7328, 0xA0AC733C, 0xA0821BE0,
        0xA0EF3898)),
    'M75v12': ((0xA0A88D48, 0xEBFFFFDA), (
        0xA020D930, 0xA0ABA614, 0xA0ABA630, 0xA0ABA6B4, 0xA0ABA7D8, 0xA0ABC0C8,
        0xA0AB9808, 0xA0AB9C74, 0xA0AB85D4, 0xA0AB89E8, 0xA0A86400, 0xA0A867E0,
        0xA0ABEACC, 0xA0ABEA78, 0xA0ABF358, 0xA0ABF42C, 0xA0ABF518, 0xA0A8969C,
        0xA0A88D30, 0xA0A89098, 0xA0A89488, 0xA8517564, 0xA0A868EC, 0xA0A86BC0),
        (0xA07C9AB0, 0xA07C9CDC, 0xA07C9E7C, 0xA0AC2C3C, 0xA0AC2C50, 0xA0EEDB60)),
    'M75v25': ((0xA0A8C720, 0xEBFFFFDA), (
        0xA020D9D4, 0xA0ABE008, 0xA0ABE024, 0xA0ABE0A8, 0xA0ABE1CC, 0xA0ABFABC,
        0xA0ABD1FC, 0xA0ABD668, 0xA0ABBFC8, 0xA0ABC3DC, 0xA0A89DD4, 0xA0A8A1B4,
        0xA0AC2620, 0xA0AC25CC, 0xA0AC309C, 0xA0AC317C, 0xA0AC3290, 0xA0A8D090,
        0xA0A8C708, 0xA0A8CA70, 0xA0A8CE70, 0xA8517574, 0xA0A8A2C0, 0xA0A8A594),
        (0xA07CC3E4, 0xA07CC610, 0xA07CC7B0, 0xA0AC69D4, 0xA0AC69E8, 0xA082106C,
        0xA0EF1B54)),
}
RETURN, WAIT, SIGNAL, CHANGED = 0xF0000000, 0xF0000100, 0xF0000200, 0xF0000300
STATES = {'idle': 0, 'ready': 1, 'ident': 2, 'stby': 3, 'tran': 4, 'data': 5, 'rcv': 6}
CSD = bytes.fromhex('4826002a0ff983fff7ffffff92400001')
SECTOR = 0x1000


class Card:
    def __init__(self, host):
        self.host, self.state, self.tries, self.dead = host, 'idle', 0, ()

    def r1(self, index):
        self.host.response[10:16] = [index, *(STATES[self.state] << 9 | 0x100).to_bytes(4, 'big'), 1]

    def command(self, index):
        if index in self.dead:
            return False
        if index == 0:
            self.state = 'idle'
        elif index == 1:
            self.tries += 1
            ready = self.tries >= 3
            self.host.response[10:16] = [0x3F, 0x80 if ready else 0, 0xFF, 0x80, 0, 0xFF]
            self.state = 'ready' if ready else 'idle'
        elif index in (2, 9):
            self.host.response[:] = list(CSD)
            self.state = 'ident' if index == 2 else self.state
        else:
            self.r1(index)
            self.multi = index in (18, 25)
            self.state = {3: 'stby', 7: 'tran', 17: 'data', 18: 'data', 24: 'rcv', 25: 'rcv',
                          12: 'tran'}.get(index, self.state)
        return True

    def block(self):
        if not self.multi:
            self.state = 'tran'


class Stock:
    def __init__(self, name, data):
        self.name, self.data = name, data
        self.at = dict(zip(FIELDS, STOCKS[name][1]))
        self.regs = {0x6106: 0x20, 0x6100: 0x31, 0x6102: 0x41, 0x0A02: 0x80, 0x0000: 0x706A,
                     0x0012: 1, 0x0014: 0x1211 if name[0] in 'CM' else 0x1600}
        self.card, self.response, self.present = Card(self), [0] * 16, True
        self.fifo, self.jobs, self.events, self.log = 0, [], [], []
        self.tick, self.signalled, self.faults = 0, False, {}
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        uc.mem_map(0xA0000000, 0x4000000)
        uc.mem_write(0xA0000000, data)
        for base, size in ((0xA8000000, 0x2000000), (0x80000, 0x40000), (RETURN, 0x1000)):
            uc.mem_map(base, size)
        self.sp, self.stops = 0xA9F00000, {}
        a = self.at
        for address, action in (
                (a['sleep'], self.nu_sleep), (a['irq_on'], lambda r: 1), (a['irq_off'], lambda r: 1),
                (a['wr'], self.write), (a['rd'], self.read), (a['dma_mode'], lambda r: 2),
                (a['state'], lambda r: 4), (a['awake'], lambda r: 2),
                (a['hisr'], lambda r: self.jobs.append(a['dma_done'])),
                (a['post'], lambda r: self.jobs.append(a['dispatch'])),
                (a['dma_read'], self.dma), (a['dma_write'], self.dma),
                (SIGNAL, self.signal), (CHANGED, lambda r: 0)):
            self.stop(address, action)
        for address in STOCKS[name][2]:
            self.stop(address, lambda r: 1)
        for address in (RETURN, WAIT):
            uc.hook_add(UC_HOOK_CODE, self.halt, begin=address, end=address)
        uc.hook_add(UC_HOOK_INTR, lambda *_: None)
        if name in MOBILE_TYPE:
            address, kind = MOBILE_TYPE[name]
            self.stop(address, lambda r: kind)

    @staticmethod
    def halt(uc, *_):
        uc.emu_stop()

    def stop(self, address, action):
        self.stops[address] = action
        self.uc.hook_add(UC_HOOK_CODE, self.halt, begin=address, end=address)

    def word(self, address):
        return struct.unpack_from('<I', self.data, address - 0xA0000000)[0]

    def call(self, address, *args):
        uc = self.uc
        saved = uc.context_save()
        self.sp -= 0x4000
        for i in range(4):
            uc.reg_write(UC_ARM_REG_R0 + i, args[i] if i < len(args) else 0)
        uc.reg_write(UC_ARM_REG_SP, self.sp)
        uc.reg_write(UC_ARM_REG_LR, RETURN)
        pc = address
        while True:
            thumb = uc.reg_read(UC_ARM_REG_CPSR) >> 5 & 1
            uc.emu_start(pc | thumb, 0xFFFFFFFF, count=5000000)
            pc = uc.reg_read(UC_ARM_REG_PC)
            if pc == RETURN:
                break
            if pc == WAIT:
                result = self.wait()
            elif pc in self.stops:
                result = self.stops[pc]([uc.reg_read(UC_ARM_REG_R0 + i) for i in range(4)])
            else:
                raise RuntimeError(f'{self.name}: ran away at {pc:X}')
            link = uc.reg_read(UC_ARM_REG_LR)
            uc.reg_write(UC_ARM_REG_R0, int(result or 0) & 0xFFFFFFFF)
            flags = uc.reg_read(UC_ARM_REG_CPSR)
            uc.reg_write(UC_ARM_REG_CPSR, flags | 0x20 if link & 1 else flags & ~0x20)
            pc = link & ~1
        result = uc.reg_read(UC_ARM_REG_R0)
        self.sp += 0x4000
        uc.context_restore(saved)
        return result

    # The RTOS.
    def nu_sleep(self, r):
        self.log.append(f'T {r[0]}')
        self.advance(r[0])

    def signal(self, r):
        self.signalled = True

    def advance(self, ticks):
        end = self.tick + ticks
        while self.events and min(self.events, key=lambda e: e[0])[0] <= end:
            event = min(self.events, key=lambda e: e[0])
            self.events.remove(event)
            self.tick = max(self.tick, event[0])
            event[1]()
        self.tick = end

    def wait(self):
        start = self.tick
        while True:
            if self.signalled:
                self.signalled = False
                return 1
            if self.jobs:
                self.call(self.jobs.pop(0))
            elif self.pending() and self.regs[0x0A02] & 0x80:
                self.call(self.at['irq'])
            elif self.tick - start >= 216:
                return 0
            else:
                due = min([e[0] for e in self.events], default=start + 216)
                self.advance(max(0, min(due, start + 216) - self.tick))

    # The bridge.
    def pending(self):
        return self.regs.get(0x6008, 0) & self.regs.get(0x600A, 0)

    def read(self, r):
        register = r[0] & 0xFFFF
        if 0x6120 <= register <= 0x613E:
            return self.response[(register - 0x6120) // 2]
        if register == 0x0A00:
            return 0x80 if self.pending() else 0
        if register == 0x6104:
            self.regs[register] = self.regs.get(register, 0) & ~0x83
        if register in (0x6004, 0x6106):
            self.log.append(f'R {register:04X}')
        if register == 0x6004:
            return 0x18 | (not self.present)
        return self.regs.get(register, 0)

    def write(self, r):
        register, value = r[0] & 0xFFFF, r[1] & 0xFFFF
        self.log.append(f'W {register:04X} {value:04X}')
        if register == 0x600C:
            self.regs[0x6008] = self.regs.get(0x6008, 0) & ~value
        elif register == 0x6104:
            self.start(value)
        else:
            self.regs[register] = value

    def done(self, bits):
        self.regs[0x6104] = self.regs.get(0x6104, 0) & ~bits
        self.regs[0x6008] = self.regs.get(0x6008, 0) | bits

    def later(self, action):
        self.events.append((self.tick + 1, action))

    def start(self, value):
        regs = self.regs
        if value & 1:
            regs[0x6106], regs[0x6104] = 0x20, 0
        if value in (0, 1, 2, 0x80):
            return
        regs[0x6104] = regs.get(0x6104, 0) | value
        if value & 0x40:
            answered = self.card.command(regs[0x610C])
            self.done(0x40)
            if value & 0x20:
                # An R3 has no CRC: the controller always flags it (sgold-s66-card.md fact 46).
                regs[0x6106] |= 4 if not answered else 2 if regs[0x610C] == 1 else 0
                self.done(0x20)
            if value & 0x10:
                self.done(0x10)
        if value & 8 and 'mute' not in self.faults:
            self.later(self.receive)
        if value & 4 and 'hang' not in self.faults:
            assert self.fifo == 512
            self.fifo = 0
            if self.fault('wcrc'):
                regs[0x6106] |= 8
            self.card.block()
            self.done(0x14)

    def fault(self, name):
        """Whether this block is the one the fault is for."""
        if name in self.faults:
            self.faults[name] -= 1
            return self.faults[name] == 0
        return False

    def receive(self):
        self.fifo = 512
        self.regs[0x6106] = 0x10 | (8 if self.fault('rcrc') else 0)
        self.card.block()
        self.done(8)

    def dma(self, r):
        assert r[2] == 512
        self.log.append('F')
        reading = self.fifo == 512
        self.fifo = 0 if reading else 512
        if reading:
            self.regs[0x6106] = self.regs[0x6106] & ~0x10 | 0x20
        self.jobs.append(self.at['dma_done'])
        return 1

    # The scenarios.
    def bridge_routine(self, start, size):
        """Runs the wake or the sleep with every call that isn't a register access or the card
        controller's own routine left out."""
        for address in range(start, start + size, 4):
            word = self.word(address)
            if word >> 28 != 14 or word >> 25 & 7 != 5:
                continue
            offset = (word & 0xFFFFFF) - (word >> 23 & 1) * (1 << 24)
            target = address + 8 + 4 * offset
            if (start <= target < start + size or target in self.stops or
                    0 <= target - self.at['wr'] < 0xA00 or
                    target in (self.at['cinit'], self.at['power'])):
                continue
            if self.is_power_save(target):
                continue
            self.stop(target, lambda r: 0)
        self.call(start)

    def is_power_save(self, address):
        """The S66 family's two helpers for 0014 bit 0: a read and a write of a register, no more."""
        calls = [self.word(a) for a in range(address, address + 0x20, 4)]
        targets = [a + 8 + 4 * ((w & 0xFFFFFF) - (w >> 23 & 1) * (1 << 24))
                   for a, w in zip(range(address, address + 0x20, 4), calls) if w >> 25 & 7 == 5]
        near = [t for t in targets if 0 <= t - self.at['wr'] < 0xA00]
        return len(near) == 2 and near[0] != near[1] and self.name[0] == 'S'

    def literal(self, address):
        word = self.word(address)
        assert word & 0x0F7F0000 == 0x051F0000
        offset = word & 0xFFF
        return self.word(address + 8 + (offset if word >> 23 & 1 else -offset))

    # The CX75's and M75's routines end and set the panel's bypass (0014 bit 12) themselves, the S66
    # family's leave it to a helper; in FW89 hal_s66_bridge_begin and _end do it.
    def wake(self, first):
        start = self.at['wake_up']
        self.uc.mem_write(self.literal(start + 4), b'\1')
        for k in range(0x14, 0x40, 4):
            if self.word(start + k) & 0x0F7F0000 == 0x051F0000:
                flag = self.literal(start + k) + (0x0C if self.name[0] in 'CM' else 0x10)
                break
        self.uc.mem_write(flag, struct.pack('<I', first))
        self.regs[0x0014] &= ~0x1000
        self.log = []
        self.bridge_routine(start, 0x2E0)
        return self.log[1:] if self.log[0].startswith('W 0014') else self.log

    def sleep(self):
        self.log = []
        self.bridge_routine(self.at['asleep'], 0x90)
        return self.log[:-1] if self.log[-1].startswith('W 0014 1') else self.log

    def init(self):
        """The bridge's wake has switched the controller on; the first access then runs this."""
        self.call(self.at['callbacks'])
        self.uc.mem_write(self.at['data'] + 8, struct.pack('<III', CHANGED, WAIT, SIGNAL))
        self.uc.mem_write(self.at['data'] + 0x44, b'\1\0')
        self.call(self.at['cinit'])
        self.log = []
        assert self.call(self.at['init']) & 0xFF == 1, f'{self.name}: init fails'
        return self.log

    def calls(self, address, words=24):
        """Where the BLs of a routine's first words go."""
        out = []
        for at in range(address, address + 4 * words, 4):
            word = self.word(at)
            if word >> 24 == 0xEB:
                out.append(at + 8 + 4 * ((word & 0xFFFFFF) - ((word & 0x800000) << 1)))
        return out

    def transfer(self, write, blocks):
        """With what the sector transfer (S66 v34 A096B97C) does after any that failed."""
        presence, _, stop = self.calls(self.at['init'])
        assert self.calls(self.at['read'])[1] == self.calls(self.at['write'])[1] == stop
        self.log = []
        if self.call(self.at['write' if write else 'read'], SECTOR, 0xA9000000, blocks) & 0xFF != 1:
            self.call(stop)
            self.call(presence)
        return self.log


def scenarios(name, data):
    def ready(**faults):
        stock = Stock(name, data)
        stock.init()
        stock.faults = faults
        return stock

    out = {'wake1': Stock(name, data).wake(True), 'wake2': Stock(name, data).wake(False)}
    stock = Stock(name, data)
    stock.wake(True)
    out['sleep'] = stock.sleep()
    out['init'] = Stock(name, data).init()
    for blocks in (1, 3):
        out[f'read{blocks}'] = ready().transfer(False, blocks)
        out[f'write{blocks}'] = ready().transfer(True, blocks)
    out['read-mute'] = ready(mute=1).transfer(False, 1)
    out['read-crc'] = ready(rcrc=2).transfer(False, 3)
    out['write-hang'] = ready(hang=1).transfer(True, 1)
    out['write-crc'] = ready(wcrc=1).transfer(True, 3)
    stock = ready()
    stock.card.dead = (13,)
    out['silent'] = stock.transfer(True, 1)
    stock = ready()
    stock.present = False
    out['removed'] = stock.transfer(True, 1)
    return {k: compact(v) for k, v in out.items()}


def compact(log):
    """Without one-tick polls and writes that leave the interrupt enable as it is."""
    out, enable = [], None
    for line in log:
        if line.startswith('T') and int(line[2:]) < 11:
            continue
        if line.startswith('W 0A02'):
            if line == enable:
                continue
            enable = line
        out.append(line)
    return out


def covers(log, wanted):
    """Whether log is wanted with nothing but more reads: the CX75 v25 and M75 v25 stocks read 6104 and
    6004 once more in a write, for their trace records."""
    log, i = iter(log), 0
    for line in log:
        if i < len(wanted) and line == wanted[i]:
            i += 1
        elif not line.startswith('R'):
            return False
    return i == len(wanted)


def identify(data):
    """The version whose card start has its call where STOCKS says."""
    for name, ((address, word), _, _) in STOCKS.items():
        at = address - 0xA0000000
        if at + 4 <= len(data) and struct.unpack_from('<I', data, at)[0] == word:
            return name
    return None


def load():
    out, section = {}, None
    for line in SEQUENCES.read_text().splitlines():
        match = re.fullmatch(r'\[(\w+) ([\w-]+)\]', line)
        if match:
            section = out.setdefault((match[1], match[2]), [])
        elif line and not line.startswith('#'):
            section.append(line)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--write', action='store_true')
    parser.add_argument('fullflash', nargs='+', type=Path)
    args = parser.parse_args()
    expected = load() if args.check else {}
    written, failed = {}, False
    for path in args.fullflash:
        data = path.read_bytes()
        name = identify(data)
        if not name:
            print(f'{path.name}: not a stock of STOCKS, skipped')
            continue
        phone = re.sub(r'v\d+$', '', name).lower()
        result = scenarios(name, data)
        if args.write:
            for key, lines in result.items():
                old = written.setdefault((phone, key), lines)
                if covers(old, lines):
                    written[phone, key] = lines
                elif not covers(lines, old):
                    print(f'{name}: {key} differs from another version of the {phone.upper()}')
                    failed = True
        elif args.check:
            wrong = [k for k, lines in result.items()
                     if not covers(lines, expected.get((phone, k), ['missing']))]
            failed |= bool(wrong)
            print(f'{name}: ' + ('matches' if not wrong else 'DIFFERS in ' + ', '.join(wrong)))
        else:
            for key, lines in result.items():
                print(f'{name} {key}: ' + '; '.join(lines))
    if args.write and not failed:
        head = '# The stocks\' register accesses, written by tools/re/stock_card_run.py --write.\n'
        SEQUENCES.write_text(head + ''.join(
            f'\n[{phone} {key}]\n' + '\n'.join(lines) + '\n'
            for (phone, key), lines in sorted(written.items())))
    return failed


if __name__ == '__main__':
    sys.exit(main())
