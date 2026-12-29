#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Runs an SGOLD stock's own charging code against FW89's (doc/hw/sgold-s66-charging.md).

    tools/re/charge_compare.py FULLFLASH...        compare; exit 1 on a difference
    tools/re/charge_compare.py --show FULLFLASH    also print every check of the scenarios
    tools/re/charge_compare.py --own-form FULLFLASH...
        firmware other than the one FW89's board data is from: FW89 runs with the regulator form
        and pulse length of that fullflash

The stock's battery process is executed from the fullflash in the CPU emulator Unicorn, which is
GPL-2.0: FW89 neither ships nor needs it, no setup step installs it, and this tool only uses it when
a developer has installed it (`pip install unicorn`); without it, it says so and exits 77.

What runs:
- the battery process's message handler, state machine, regulator and pulse timer, unchanged. Only
  what lies around them is replaced: the operating system's calls, the readings (GetAkku), the
  layer-1 state, the sampling health and the accessory driver that takes the current. FW89's side is
  services/powerd/src/charge.c and hal/src/pmic/charge_pulse.h, compiled for the host. Both get the
  same readings, a check every 1083 ticks, and must agree at every check on the state, the duty and
  the level of PM_CHARGE_UC in every tick;
- the stock's measurement from the ADC's codes to those readings: its start-up conversions, its AMC
  cycle with the offset, its converters. FW89's side is platform/power/sgold_battery.c and
  temperature.c. Both get the same codes, with the fullflash's own calibration, on ADCs with
  different offsets. Without an offset both must read the same millivolts and tenths of a kelvin and
  decide the same. With one FW89 must never read the battery lower than the stock or than it is, nor
  give it more current (doc/hw/sgold-s66-charging.md fact 19).

FW89 runs with the phone's board data (R65_CHARGE), which must be the fullflash's. One difference is
allowed: FW89's time limit is 3 hours on every phone, where the newest stocks have 4.

FW89's own limits are the in-pulse one above 4250 mV (D121) and the guard in every state (D98).
Above them never_more() checks that FW89 never gives more than the stock, and the scenarios of
ABOVE run FW89 without the in-pulse limit, so that it can't hide a wrong threshold of the stock's.
Two differences are allowed: a restart up to 3 checks apart, and at full the stock's last pulses, at
a duty of 20 or less, run one check longer than FW89's.

Not run here:
- services/powerd/src/sgold_charge.c, the sampler and the events: test/emu/sgold_charge.py, on
  every phone in the emulator (a sampler that stops: test/host/powerd/test_charge.c);
- platform/power/charger.c and the PMIC's registers: test/host/platform/test_charger.c, against
  simulated registers, and the PMIC writes in test/emu/sgold_charge.py;
- the pulses' timer, hal/src/pmic/pmic_charge_tick.c: test/host/hal/fake/test_charge_tick.c and the
  same emulator test.

Nothing of the stock is kept: the code is found by its first instructions and the rest by following
its calls.
"""
import argparse
import ctypes
import os
import random
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools/re'), str(ROOT / 'tools'), str(ROOT / 'tools/boardgen')]
import eeprom  # noqa: E402
import r65_stock  # noqa: E402
import stock_card  # noqa: E402
import stock_charging  # noqa: E402

BASE = 0xA0000000
RET, OUT, MSG = 0x7000000, 0x9000, 0x9100
CHECK = 1083
LAG = 3  # checks one side may start again later than the other
LONG = 100  # scenarios longer than this many checks run only so many ticks of each
STATES = {0: 'none', 1: 'full', 2: 'ask', 3: 'start', 5: 'charge', 6: 'end', 7: 'fault', 9: 'pause'}


class Flash:
    def __init__(self, data):
        self.data = data

    def word(self, at):
        return struct.unpack_from('<I', self.data, at - BASE)[0]

    def call(self, at):
        """The target of the bl or blx at at."""
        w = self.word(at)
        if w >> 25 != 0x7D and w >> 24 & 0xF != 0xB:
            raise ValueError(f'no call at {at:08X}')
        off = (w & 0xFFFFFF) - (w << 1 & 0x1000000)
        return at + 8 + 4 * off + (1 | (w >> 23 & 2) if w >> 25 == 0x7D else 0)

    def literal(self, at):
        lit = stock_charging.ldr_pc(self.data, at - BASE, self.word(at) >> 12 & 0xF)
        if lit is None:
            raise ValueError(f'no literal at {at:08X}')
        return self.word(BASE + lit)

    def handler(self):
        hits = [BASE + at for at in stock_charging.battery_handlers(self.data)]
        if len(hits) != 1:
            raise ValueError(f'{len(hits)} battery handlers found')
        return hits[0]


class Stock:
    """The stock's battery process."""

    def __init__(self, data):
        import unicorn as uc
        from unicorn import arm_const as arm
        self.arm = arm
        self.r = [arm.UC_ARM_REG_R0, arm.UC_ARM_REG_R1, arm.UC_ARM_REG_R2, arm.UC_ARM_REG_R3]
        f = Flash(data)
        self.handler = h = f.handler()
        # The supply messages' first number, class 1: the sub before their switch.
        self.plug = next(f.word(a - 4) & 0xFF for a in range(h + 0x100, h + 0x140, 4)
                         if f.word(a) == 0xE3500006 and f.word(a - 4) >> 12 == 0xE2400)
        self.init = h - 0x330
        reg_init = f.call(self.init + 0x2C)
        self.tick_fn = f.literal(reg_init + 0x34)
        self.state, self.reg = f.literal(h + 0x20), None
        self.calls = {n: f.call(h + o) for n, o in self.offsets(f, h).items()}
        c = self.calls
        self.reg = f.literal(c['step'] + 4)
        onoff = f.call(c['step'] + 0x8C)
        self.stubs = {f.call(h + 0xC): 'cepid', f.call(h + 0x5C): 'payload',
                      f.call(c['counters'] + 0x34): 'udiv', f.call(c['measure'] + 0x5C): 'div10',
                      f.call(c['measure'] + 0x2C): 'akku', f.call(c['measure'] + 4) & ~1: 'l1',
                      f.call(c['measure'] + 0xF4): 'q', f.call(onoff + 0x10): 'timer', OUT: 'out'}
        self.own = [(h - 0x370, h + 0x780), (c['step'] - 0x304, c['step'] + 0x414),
                    (c['measure'] - 0xBC, c['measure'] + 0x144), (c['window'], c['window'] + 0xE0),
                    (c['profile'] - 0x28, c['profile'] + 0x8C)]
        u = self.u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_ARM | uc.UC_MODE_ARM926)
        u.mem_map(BASE, 0x4000000)
        u.mem_write(BASE, data)
        for at, size in ((0xA8000000, 0x1000000), (0, 0x100000), (RET, 0x1000)):
            u.mem_map(at, size)
        u.reg_write(arm.UC_ARM_REG_CPSR, 0xD3)
        self.timer, self.level, self.wrote, self.cep, self.values = False, 0, None, 3, {}
        # Only what lies outside its own code is looked at: a hook on every instruction is slow.
        own, at = sorted(self.own), 0
        for a, b in [*own, (0x100000000, 0)]:
            if at < a:
                u.hook_add(uc.UC_HOOK_CODE, self.code, begin=at, end=a - 1)
            at = max(at, b)
        for a in self.stubs:
            if any(lo <= a < hi for lo, hi in own):
                u.hook_add(uc.UC_HOOK_CODE, self.code, begin=a, end=a)
        self.read(3700, 3700, 2978, 0, 100)
        self.run(self.init, 3)
        self.run(h, MSG)  # clears the first readings' extremes

    @staticmethod
    def offsets(f, h):
        """The handler's message-3 calls in order: counters, frame alignment (blne), timer, measure,
        window, reset; then the regulator's step and, in the supply messages, the profile."""
        calls = [o for o in range(0, 0x33C, 4) if f.word(h + o) >> 24 == 0xEB]
        blne = next(o for o in range(0, 0x33C, 4) if f.word(h + o) >> 24 == 0x1B)
        after = [o for o in calls if o > blne]
        before = [o for o in calls if o < blne]
        profile = next(o for o in calls if f.word(f.call(h + o)) == 0xE52DE004)
        return {'counters': before[-1], 'measure': after[1], 'window': after[2], 'step': after[4],
                'profile': profile}

    def code(self, u, pc, _size, _user):
        what = self.stubs.get(pc)
        if pc == RET:
            return
        a = [u.reg_read(r) for r in self.r]
        ret = 0
        if what == 'udiv':
            ret = a[1] // a[0]
            u.reg_write(self.r[1], a[1] % a[0])
        elif what == 'div10':
            ret = a[0] // 10
        elif what == 'akku':
            ret = self.values[a[0], a[1]]
        elif what in ('l1', 'q'):
            ret = self.values[what]
        elif what == 'cepid':
            ret = self.cep
        elif what == 'payload':
            ret = MSG
        elif what == 'timer':
            self.timer = {4: False, 5: True}[a[1]]
        elif what == 'out':
            self.level, ret = a[0], 1
        u.reg_write(self.r[0], ret & 0xFFFFFFFF)
        lr = u.reg_read(self.arm.UC_ARM_REG_LR)
        cpsr = u.reg_read(self.arm.UC_ARM_REG_CPSR)
        u.reg_write(self.arm.UC_ARM_REG_CPSR, cpsr | 0x20 if lr & 1 else cpsr & ~0x20)
        u.reg_write(self.arm.UC_ARM_REG_PC, lr)

    def run(self, at, *args):
        u = self.u
        u.reg_write(self.arm.UC_ARM_REG_SP, 0xA8F00000)
        u.reg_write(self.arm.UC_ARM_REG_LR, RET)
        for r, v in zip(self.r, args):
            u.reg_write(r, v)
        u.emu_start(at, RET, count=100000)
        if u.reg_read(self.arm.UC_ARM_REG_PC) != RET:
            raise RuntimeError(f'{at:08X} did not return')

    def read(self, high, low, dk, busy, q):
        # The battery's temperature is the stock's own: channel 4's value less 30.
        self.values = {(0, 2): high, (0, 6): low, (0, 3): low, (3, 3): dk, (1, 3): dk - 30,
                       (2, 3): 0, 'l1': busy, 'q': q}

    def message(self, n):
        self.cep = 0
        self.u.mem_write(MSG, struct.pack('<2I', n, OUT))
        self.run(self.handler, MSG)
        self.cep = 3

    def get(self):
        state = self.u.mem_read(self.state, 1)[0]
        path = self.u.mem_read(self.reg, 1)[0]
        duty = struct.unpack('<I', self.u.mem_read(self.reg + 4, 4))[0]
        return STATES.get(state, str(state)), duty if state == 5 and path == 1 else None

    def check(self, *reading):
        self.read(*reading)
        self.run(self.handler, MSG)
        if self.get()[0] == 'ask':  # the accessory driver answers the request with the supply
            self.message(self.plug)

    def ticks(self, n):
        if not self.timer:
            return [bool(self.level)] * n
        out = []
        for _ in range(n):
            self.run(self.tick_fn)
            out.append(bool(self.level))
        return out


class Amc:
    """The stock's measurement: battery and temperature codes in, GetAkku's values out."""
    # One lap of the ring (fact 18): channel, conversions, inverted.
    RING = ((0, 1, 0), (1, 1, 0), (3, 1, 0), (4, 1, 0), (4, 1, 1), (0, 4, 0), (1, 1, 0), (3, 1, 0),
            (2, 1, 0), (2, 1, 0), (0, 40, 0), (1, 10, 0), (3, 10, 0), (4, 10, 0))
    START = ((1, 0), (2, 0), (0, 0), (3, 0), (4, 0), (4, 1))
    CAL, ADC, RECORDS = 0x9000, 0x9400, 0xA000
    # cmp r5,#30; ble; mov r1,sp; and, 0x34 further, cmn r5,#30: the offset's limits.
    LIMITS = struct.pack('<3I', 0xE355001E, 0xDA00000A, 0xE1A0100D)

    def __init__(self, data, block):
        import unicorn as uc
        from unicorn import arm_const as arm
        self.arm, f = arm, Flash(data)
        self.r = [arm.UC_ARM_REG_R0, arm.UC_ARM_REG_R1, arm.UC_ARM_REG_R2, arm.UC_ARM_REG_R3]
        convert = [BASE + at - 0x80 for at in stock_charging.find_all(data, self.LIMITS)
                   if data[at + 0x34:at + 0x38] == struct.pack('<I', 0xE375001E)]
        if len(convert) != 1:
            raise ValueError(f'{len(convert)} AMC conversions found')
        self.handler = convert[0] + 0x690
        h = f.handler()
        self.get_akku = f.call(f.call(h + Stock.offsets(f, h)['measure']) + 0x2C)
        start = self.get_akku + 0x188
        self.init, self.load, self.all_now, self.swap = (
            f.call(start + o) for o in (0x2C, 0x3C, 0x44, 0x54))
        self.buffers = f.literal(start + 0x1C)
        self.table, self.other = f.literal(start + 0x18), f.literal(start + 0x24)
        self.vars = f.literal(convert[0] + 4)
        self.error, self.log = [], []
        self.stubs = {
            f.call(self.load + 0x14): lambda a: self.CAL,
            f.call(self.all_now + 0xC): lambda a: self.ADC,
            f.call(self.handler + 0xC): self.receive,
            f.call(self.handler + 0x80): lambda a: 0,    # the timer
            f.call(self.handler + 0x274): lambda a: 0,   # the next step's message
            f.call(self.handler + 0x94): lambda a: 0,    # the sampling's health
            f.call(convert[0] + 0xF4): self.log.append,  # the EXIT log
            f.call(convert[0] + 0xA8): lambda a: 0, f.call(convert[0] + 0x8C) & ~1: lambda a: 0,
            f.call(self.handler + 0x318): self.error.append}
        release = self.load + 0xA4
        self.stubs[release + 8 + 4 * ((f.word(release) & 0xFFFFFF ^ 0x800000) - 0x800000)] = lambda a: 0
        u = self.u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_ARM | uc.UC_MODE_ARM926)
        u.mem_map(BASE, 0x4000000)
        u.mem_write(BASE, data)
        for at, size in ((0xA8000000, 0x1000000), (0, 0x100000), (RET, 0x1000)):
            u.mem_map(at, size)
        u.reg_write(arm.UC_ARM_REG_CPSR, 0xD3)
        for a in self.stubs:
            u.hook_add(uc.UC_HOOK_CODE, self.code, begin=a, end=a)
        u.hook_add(uc.UC_HOOK_INTR, lambda *a: None)
        u.mem_write(self.CAL, block)

    def receive(self, a):
        self.u.mem_write(a[0], struct.pack('<2H', 0, self.step))
        return 0

    def code(self, u, pc, _size, _user):
        ret = self.stubs[pc]([u.reg_read(r) for r in self.r])
        u.reg_write(self.r[0], (ret or 0) & 0xFFFFFFFF)
        lr = u.reg_read(self.arm.UC_ARM_REG_LR)
        cpsr = u.reg_read(self.arm.UC_ARM_REG_CPSR)
        u.reg_write(self.arm.UC_ARM_REG_CPSR, cpsr | 0x20 if lr & 1 else cpsr & ~0x20)
        u.reg_write(self.arm.UC_ARM_REG_PC, lr)

    def run(self, at, *args):
        self.u.reg_write(self.arm.UC_ARM_REG_SP, 0xA8F00000)
        self.u.reg_write(self.arm.UC_ARM_REG_LR, RET)
        for r, v in zip(self.r, args):
            self.u.reg_write(r, v)
        self.u.emu_start(at, RET, count=1000000)
        if self.u.reg_read(self.arm.UC_ARM_REG_PC) != RET or self.error:
            raise RuntimeError(f'{at:08X} did not return')
        return self.u.reg_read(self.r[0])

    def put(self, at, *words):
        self.u.mem_write(at, struct.pack(f'<{len(words)}I', *words))

    def word(self, at):
        return struct.unpack('<I', self.u.mem_read(at, 4))[0]

    @staticmethod
    def entry(channel, inverted, code):
        return struct.pack('<IBBHI', code, channel, 0, 0x1000 * inverted, 0xFFFE)

    @staticmethod
    def codes(battery, temperature, offset):
        """One conversion's code by channel and polarity. Channel 2 doesn't matter here."""
        def one(channel, inverted):
            code = battery if channel == 0 else temperature
            return (0x1000 - code if inverted else code) + offset
        return one

    def start(self, battery, temperature, offset):
        """The start-up: both result tables from single conversions."""
        one = self.codes(battery, temperature, offset)
        self.put(self.buffers, self.table, self.other)
        self.run(self.init)
        self.run(self.load)
        self.u.mem_write(self.ADC, struct.pack('<2H', len(self.START), 0) +
                         b''.join(self.entry(c, i, one(c, i)) for c, i in self.START))
        self.run(self.all_now, self.word(self.buffers + 4))
        self.u.mem_write(self.word(self.buffers), bytes(self.u.mem_read(self.word(self.buffers + 4), 0xCC)))
        self.put(self.buffers + 4, self.run(self.swap))
        self.put(self.vars + 0x24, self.word(self.buffers + 4))
        self.u.mem_write(self.vars, b'\x64\x64\0\0')

    def cycle(self, high, low, temperature, offset):
        """One cycle over the ring's conversions; high is one of the battery's samples."""
        a, b = self.codes(low, temperature, offset), self.codes(high, temperature, offset)
        records = [(c, i) for c, n, i in self.RING for _ in range(n)]
        self.u.mem_write(self.RECORDS, struct.pack('<2H', len(records), 0) + b''.join(
            self.entry(c, i, (b if k == 20 else a)(c, i)) for k, (c, i) in enumerate(records)))
        self.put(self.vars + 0x20, self.RECORDS)
        for self.step in (6, 7, 8, 9, 10, 11, 13):
            self.run(self.handler)

    def akku(self, *what):
        return self.run(self.get_akku, *what) & 0xFFFF

    def reading(self):
        """The battery process's (high, low, board temperature)."""
        return self.akku(0, 2), self.akku(0, 6), self.akku(3, 3)


SHIM = r'''
#include <stdbool.h>
#include <stdint.h>
#include "charge.c"
#include "sgold_battery.c"
#include "temperature.c"
#include "charge_pulse.h"
static struct charge c;
static struct charge_pulse p;
static bool steady;
static void out(void) {
	unsigned on, off;
	unsigned req = charge_output(&c);
	charge_pulse_ticks(&c, &on, &off);
	steady = req != 0 && on == 0;
	if (req != 0 && c.keep)
		p.on = false;
	else if (req != 0 && on != 0)
		charge_pulse_set(&p, on, off);
	else
		p.on = false, p.level = steady;
}
unsigned fw_deadline(void) { return CHARGE_DEADLINE_TICKS; }
void fw_init(unsigned form, unsigned ms, unsigned rest, unsigned every) {
	charge_init_form(&c, (uint8_t)form, ms);
	p = (struct charge_pulse){.off_first = true, .rest = (uint16_t)rest, .every = (uint16_t)every};
}
void fw_plug(bool in) {
	charge_present(&c, in ? POWER_CHARGER_CHARGER : POWER_CHARGER_NONE, true);
	out();
}
void fw_check(int high, int low, int dk, bool busy, unsigned q) {
	static uint32_t cycles;
	struct charge_in in = {.temp_ok = true, .dk = dk, .busy = busy, .q = q, .cycles = ++cycles,
	        .cycle = {.low = low, .high = high, .pulse_low = -1, .n = 1}};
	charge_tick(&c, &in, 0);
	out();
}
bool fw_tick(void) { charge_pulse_tick(&p); return p.level; }
int fw_state(void) { return c.state == POWERD_CHARGE_WAIT && c.hold ? 100 : c.state; }
int fw_duty(void) { return c.state == POWERD_CHARGE_ACTIVE && c.path == POWERD_PATH_PULSED ? c.duty : -1; }
int fw_ids(int k) {
	static const int id[] = {POWERD_CHARGE_NONE, POWERD_CHARGE_WAIT, POWERD_CHARGE_ACTIVE,
	        POWERD_CHARGE_FULL, POWERD_CHARGE_INHIBITED, POWERD_CHARGE_FAULT,
	        CHARGE_FORM_S66, CHARGE_FORM_S65};
	return id[k];
}

static struct fw89_board board = {.eelite = 1};
static uint8_t block67[20];
static struct { uint16_t battery, normal, inverted; } adc;
static uint16_t sample[2];
static uint32_t stm;
const struct fw89_board *fw89_board(void) { return &board; }
void vibra_load(const uint8_t *region, uint32_t size) { (void)region, (void)size; }
void hal_log(enum hal_log_level level, const char *fmt, ...) { (void)level, (void)fmt; }
uint32_t hal_stm_us(void) { return stm; }
int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *out) {
	(void)region, (void)size, (void)id;
	*out = (struct eelite_block){.data = block67, .size = sizeof(block67)};
	return 0;
}
int hal_s66_battery_adc(uint16_t *code) { *code = adc.battery; return 0; }
int hal_s66_temperature_adc(uint16_t *normal, uint16_t *inverted) {
	*normal = adc.normal, *inverted = adc.inverted;
	return 0;
}
unsigned int hal_charge_tick_samples(struct hal_charge_sample *out, unsigned int max, unsigned int *lost) {
	(void)max;
	for (int i = 0; i < 2; i++)
		out[i] = (struct hal_charge_sample){.normal = sample[i]};
	*lost = 0;
	return 2;
}
int fw_calibrate(const uint8_t *block, const uint8_t *ntc_table) {
	memcpy(block67, block, sizeof(block67));
	memcpy(fw89_sgold_ntc, ntc_table, sizeof(fw89_sgold_ntc));
	cal.span = 0;
	offset.known = false;
	return power_init();
}
int fw_dk(int code) { return power_temperature_dk(code, &temp_cal, ntc); }
/* One check's readings from the codes: the battery's sampler, the temperature. */
int fw_reading(unsigned high, unsigned low, unsigned normal, unsigned inverted, int out[3]) {
	struct power_battery bat;
	struct power_tick_sample smp[8];
	struct power_temperature t;
	unsigned int lost;
	stm += CHARGE_TICK_MS * 1000u;
	adc.battery = (uint16_t)low, adc.normal = (uint16_t)normal, adc.inverted = (uint16_t)inverted;
	sample[0] = (uint16_t)high, sample[1] = (uint16_t)low;
	if (power_battery_read(&bat) || power_tick_samples(smp, 2, &lost) != 2 || power_temperature_read(&t))
		return -1;
	out[0] = smp[0].mv, out[1] = smp[1].mv, out[2] = t.dk;
	return bat.mv == smp[1].mv ? 0 : -2;
}
'''
BOARD_H = """#pragma once
#include <stdint.h>
struct fw89_board { uint32_t eelite; const uint16_t *level_mv; };
const struct fw89_board *fw89_board(void);
"""
NTC_H = """#include <stdint.h>
static uint8_t fw89_sgold_ntc[220];
"""
FW_SOURCES = ('services/powerd/src/charge.c', 'services/powerd/src/core.h',
              'platform/power/sgold_battery.c', 'platform/power/temperature.c',
              'platform/power/adc_offset.h')



def build(tmp, **change):
    """FW89's side as a library; change: other values for #defines of its sources."""
    dest = Path(tempfile.mkdtemp(dir=tmp))
    left = set(change)
    for name in FW_SOURCES:
        text = (ROOT / name).read_text()
        for key, value in change.items():
            text, n = re.subn(rf'(?m)^(#define {key}\s+)\S+', rf'\g<1>{value}', text)
            left -= {key} if n else set()
        (dest / Path(name).name).write_text(text.replace('"../dsp/sha256.h"', '<sha256.h>'))
    if left:
        raise ValueError(f'no #define {sorted(left)}')
    src, lib = dest / 'shim.c', dest / 'shim.so'
    src.write_text(SHIM)
    (dest / 'board.h').write_text(BOARD_H)
    (dest / 'fw89_sgold_ntc.h').write_text(NTC_H)
    inc = ['services/powerd/include', 'platform/include', 'hal/include', 'hal/src/pmic',
           'platform/power', 'platform/dsp', 'services/telephony/include', 'services/audiod/include',
           'lib/bus/include']
    subprocess.run([os.environ.get('CC', 'cc'), '-shared', '-fPIC', '-O1', '-std=gnu17', f'-I{dest}',
                    *(f'-I{ROOT / i}' for i in inc), '-o', lib, src,
                    ROOT / 'platform/dsp/sha256.c', ROOT / 'platform/power/light_battery.c'], check=True)
    fw = ctypes.CDLL(str(lib))
    fw.fw_tick.restype = ctypes.c_bool
    return fw


class Fw89:
    def __init__(self, fw, form):
        ms, s65 = form[1], form[0] == 's65'
        self.fw = fw
        names = ('none', 'start', 'charge', 'full', 'pause', 'fault')
        self.names = {fw.fw_ids(k): n for k, n in enumerate(names)}
        self.names[100] = 'full'  # ended by a pause: waiting for the restart voltage, as state 1
        fw.fw_init(fw.fw_ids(7 if s65 else 6), ms, 12 if s65 else 0,
                   (3075 - ms) * 1000 // 4615 if s65 else 0)

    def get(self):
        d = self.fw.fw_duty()
        return self.names[self.fw.fw_state()], d if d >= 0 else None


def room(n, high, low, dk=2978, busy=0, q=100):
    return [(high, low, dk, busy, q)] * n


LIMIT = 'the time limit'
SCENARIOS = {
    'ramp, taper, full, restart': room(12, 3800, 3700) + room(4, 4190, 4150) + room(6, 4205, 4100) +
        room(30, 4240, 4210) + room(3, 4010, 4005) + room(4, 3990, 3950),
    'cold board, correction': room(8, 3800, 3700, 2850) + room(20, 4180, 4186, 2850),
    'warm board, correction': room(8, 3800, 3700, 3170) + room(4, 4100, 4060, 3190),
    'hot, back, restart': room(3, 3900, 3800) + room(3, 3900, 3800, 3215) + room(2, 3900, 3800, 3170) +
        room(3, 4050, 4040, 3100) + room(4, 3950, 3900, 3100),
    'cold window': room(3, 3900, 3800) + room(3, 3900, 3800, 2755) + room(2, 3900, 3800, 2805) +
        room(8, 3950, 3900, 2830),
    'plugged in hot': room(3, 3700, 3650, 3230) + room(3, 3700, 3650, 3190) + room(8, 3700, 3650, 3150),
    'plugged in warm': room(4, 3700, 3650, 3165) + room(3, 3700, 3650, 3150),
    'plugged in full': room(3, 4170, 4160) + room(2, 4000, 3995) + room(3, 3990, 3980),
    # Start full so both guards count the same checks. H stays above the threshold.
    # Ten high L readings must not trip it, equality resets it, the next eleven must trip it.
    'overvoltage guard reset': room(2, 4170, 4160) + room(10, 4260, 4251) +
        room(1, 4260, 4250) + room(11, 4260, 4251) + room(2, 3900, 3800),
    'a call': room(3, 3800, 3700) + room(3, 3800, 3700, busy=1) + room(2, 4100, 4000, busy=1) +
        room(4, 4100, 4050) + room(2, 4230, 4210, busy=1),
    'a call, cold': room(2, 3950, 3920, 2900, 1) + room(2, 3900, 3880, 2900, 1),
    'sampling lost': room(3, 3800, 3700) + room(3, 3800, 3700, q=79) + room(8, 3800, 3700),
    'board above 60 C': room(3, 3800, 3700) + room(2, 3800, 3700, 3331) + room(8, 3800, 3700),
}


# With FW89's in-pulse limit out of the way (build(..., **NO_PEAK)): the stock's own rule for H.
NO_PEAK = {'CHARGE_PEAK_HOLD_MV': 9999, 'CHARGE_PEAK_MV': 9999, 'CHARGE_PEAK_HARD_MV': 9999}
ABOVE = {f'H {high}': room(14, 3800, 3700) + room(12, high, 4100) + room(4, 4270, 4100)
         for high in (4251, 4279, 4280, 4281, 4285, 4300, 4351, 4400)}
# Where a decision changes: the voltages and board temperatures one step either side.
EDGES_MV = (3950, 4000, 4100, 4150, 4200)
EDGES_DK = (2760, 2810, 2930, 2980, 3130, 3160, 3210, 3330)


def at_edges(checks=4):
    """Every threshold met exactly, one below and one above, with and without a call."""
    out = {}
    for busy in (0, 1):
        for mv in EDGES_MV:
            for before in (3800, 4205):
                out[f'at {mv} from {before}{", a call" if busy else ""}'] = [
                    r for d in (-1, 0, 1)
                    for r in room(3, 3800, 3700) + room(2, max(before, mv + d), before, busy=busy) +
                    room(checks, mv + d, mv + d, busy=busy) + room(1, 3990, 3990)]
    for dk in EDGES_DK:
        out[f'at {dk} dK'] = [r for d in (-1, 0, 1) for r in room(3, 3800, 3700) +
                              room(3, 3900, 3850, dk + d) + room(3, 3900, 3850, dk + d, 1) + room(2, 3900, 3850)]
        for d in (-1, 0, 1):
            out[f'plugged in at {dk + d} dK'] = room(2, 3800, 3700, dk + d) + room(3, 3800, 3700)
    for mv in EDGES_MV:
        for d in (-1, 0, 1):
            out[f'plugged in at {mv + d}'] = room(2, mv + d, mv + d) + room(3, 3990, 3990)
    # The board's correction of the readings, met exactly by "already full".
    for dk, corr in ((2900, 6), (2925, 1), (2935, 0), (3125, 0), (3135, 2), (3150, 10)):
        for d in (0, 1):
            out[f'plugged in at {4150 + d} less {corr}, {dk} dK'] = room(3, 4150 - corr + d, 4100, dk)
    # In a call the line stays as it is between the on and the off voltage, low after a start; below
    # 2980 dK the on voltage falls by 1 mV per 0.1 K.
    for dk, low in ((2978, 3947), (2978, 3948), (2979, 3948), (2979, 3949), (2980, 3949), (2980, 3950),
                    (2985, 3947), (2985, 3949), (2985, 3950)):
        out[f'plugged in at {low}, {dk} dK, a call'] = room(3, low, low, dk, 1)
    out['sampling at 80'] = room(3, 3800, 3700) + room(3, 3800, 3700, q=80) + room(3, 3800, 3700, q=79)
    return out


def guard(stock_row):
    """The stock's guard voltage runs in states FW89 doesn't share; FW89 is held to its number."""
    return stock_row[3]


def limits(checks, stock):
    """FW89's limit of checks is the stock's, or shorter: then they agree up to it (never_more() has
    the rest)."""
    if stock > checks:
        return {LIMIT + ', up to FW89\'s': room(checks, 4149, 4100)}
    return {LIMIT: room(checks + 5, 4150, 4100),
            LIMIT + ', high': room(checks, 4149, 4100) + room(4, 4160, 4100),
            LIMIT + ', a call': room(10, 3900, 3850) + room(300, 3900, 3850, busy=1) +
            room(checks - 5, 4149, 4100)}


def walk(seed):
    """Random readings inside what both sides handle alike."""
    rnd, out = random.Random(seed), []
    low, dk = rnd.randint(3500, 4100), 2978
    for _ in range(120):
        low = min(4210, max(3500, low + rnd.randint(-40, 45)))
        dk = min(3260, max(2720, dk + rnd.randint(-25, 25)))
        corr = 2 * (2930 - dk) // 10 if dk < 2930 else 5 * (dk - 3130) // 10 if dk > 3130 else 0
        high = min(4250 - corr, low + rnd.randint(0, 90))
        out.append((high, min(low, high), dk, int(rnd.random() < .1), rnd.choice((100, 100, 100, 85))))
    return out


def longest(levels):
    return ''.join('#' if v else '.' for v in levels[:60])


def compare(data, fw, form, readings, show):
    stock, fw89 = Stock(data), Fw89(fw, form)
    stock.read(*readings[0])
    stock.run(stock.handler, MSG)
    stock.message(stock.plug)  # starts at once on the last readings, as FW89's first check does
    fw.fw_plug(True)
    problems = []
    ticks = CHECK if len(readings) <= 130 else LONG
    fw.fw_check(*readings[0])
    for k, reading in enumerate(readings):
        if k:
            stock.check(*reading)
            was = fw89.get()[0]
            fw.fw_check(*reading)
            if was in ('full', 'pause', 'start'):  # a restart: the later one gets the checks it lacks
                for _ in range(LAG):
                    pair = {stock.get()[0], fw89.get()[0]}
                    if 'charge' not in pair or len(pair) == 1:
                        break
                    if fw89.get()[0] == 'charge':
                        stock.check(*reading)
                    else:
                        fw.fw_check(*reading)
        a, b = stock.get(), fw89.get()
        x, y = stock.ticks(ticks), [fw.fw_tick() for _ in range(ticks)]
        if a[0] == 'end':  # the last pulses run until the stock's next check; FW89 has stopped
            a, x = ('full', None), [False] * ticks
        if show:
            print(f'    {k:4} H {reading[0]} L {reading[1]} {reading[2]} dK busy {reading[3]} q {reading[4]}: '
                  f'stock {a} high {sum(x)}, FW89 {b} high {sum(y)}')
        waiting = {a[0], b[0]} <= {'full', 'start'}  # both without current until the restart voltage
        if a != b and not waiting or x != y:
            at = next((i for i in range(ticks) if x[i] != y[i]), None)
            problems.append(f'check {k} {reading}: stock {a}, FW89 {b}' +
                            (f', PM_CHARGE_UC from tick {at + 1}\n        stock {longest(x[at:])}\n'
                             f'        FW89  {longest(y[at:])}' if at is not None else ''))
            break
    stock.message(stock.plug + 3)  # gone
    fw.fw_plug(False)
    if any(stock.ticks(CHECK)) or any(fw.fw_tick() for _ in range(CHECK)):
        problems.append('PM_CHARGE_UC high without a charger')
    return problems


def board_form(board):
    want = stock_charging.board_charge(board)
    return want['regulator'], want['row'][15]


def own_form(path):
    """The fullflash's regulator form and pulse length."""
    r = stock_charging.scan(path)
    return r['regulator'], r['rows'][0]['words'][0][15]


def fw_guard(data, fw, form):
    """FW89's guard, in every state (D98): a fault above the row's voltage for more than 10 checks."""
    mv, out = guard(stock_charging.rows(data)[0]['words'][0]), []
    for low, state in ((mv, 'full'), (mv + 1, 'fault')):
        fw89 = Fw89(fw, form)
        fw.fw_plug(True)
        for reading in room(3, 3800, 3700) + room(10, low, low):
            fw.fw_check(*reading)
        if fw89.get()[0] == 'fault':
            out.append(f'guard: a fault within 10 checks at {low} mV')
        fw.fw_check(*room(1, low, low)[0])
        if fw89.get()[0] != state:
            out.append(f'guard: {fw89.get()[0]} after 11 checks at {low} mV, not {state}')
    return out


def board_block(data, board):
    """The phone's own calibration, EELITE block 67."""
    at = r65_stock.R65_BATTERY[board]['eelite'] - BASE
    found = eeprom.read(data[at:at + 0x20000], 67)
    return found[0] if found and found[1] == 0 and len(found[0]) == 20 else None


def ntc_table(data, wanted):
    for n in stock_charging.ntc(data):
        if n['sha256'] in wanted:
            at = int(n['address'], 16) - BASE
            return data[at:at + 220]
    raise ValueError('no NTC table')


OFFSETS = (0, 10, -10, 30, -30, 60, -60)
SETTLE = 40  # the stock's cycles until its offset stays


def measure(data, fw, board):
    """The codes' way to the readings and what they decide, on ADCs with different offsets."""
    out, block = [], board_block(data, board)
    if block is None:
        return ['no calibration in the fullflash (EELITE block 67)']
    table = ntc_table(data, stock_charging.board_charge(board)['ntc'])
    # An older unit of the gains too (fact 21): both sides must take a tenth as the same.
    gain = struct.unpack_from('<H', block, 12)[0]
    old = block[:8] + struct.pack('<H', 100) + block[10:12] + struct.pack('<H', gain // 10) + block[14:]
    for name, cal in (('', block), (', gains below 200', old)):
        if fw.fw_calibrate(cal, table):
            return [f'FW89 refuses the calibration{name}']
        low, mv, high, span = struct.unpack_from('<4H', cal)
        warmth = {fw.fw_dk(c): c for c in range(0x300, 0xE80)}
        for off in OFFSETS if not name else (0,):
            amc = Amc(data, cal)
            stocks, fws, real, was = [], [], [], None
            ramp = [(h, l, dk) for h, l, dk, _, _ in SCENARIOS['ramp, taper, full, restart'] +
                    room(6, 4150, 4149, 3170) + room(6, 3900, 3860, 2800) + room(8, 4249, 4200)]
            for k, (h, l, dk) in enumerate(ramp):
                b = [high + round((v - mv) * (high - low) / span) for v in (h, l)]
                t = warmth[min(warmth, key=lambda v: abs(v - dk))]
                if not k:
                    amc.start(b[1], t, off)
                # The stock pairs this cycle's inverted code with an older cycle's mean: a jump of
                # the temperature, which no battery makes, gives it a wrong offset for a while.
                for _ in range(SETTLE if t != was else 0):
                    amc.cycle(*b, t, off)
                was = t
                amc.cycle(*b, t, off)
                got = (ctypes.c_int * 3)()
                if fw.fw_reading(b[0] + off, b[1] + off, t + off, 0x1000 - t + off, got):
                    return out + [f'offset {off}{name}: FW89 has no reading at check {k}']
                stocks.append(amc.reading())
                fws.append(tuple(got))
                real.append(tuple(mv + int((c - high) * span / (high - low)) for c in b))
            what = f'offset {off}{name}, check'
            for k, (a, b, r) in enumerate(zip(stocks, fws, real)):
                if off == 0 and a != b:
                    out.append(f'{what} {k}: the stock reads {a}, FW89 {b}')
                    break
                least = [max(x, y) if abs(off) <= 30 else x for x, y in zip(a, r)]
                if off and (b[0] < least[0] or b[1] < least[1]):
                    out.append(f'{what} {k}: FW89 reads {b[:2]}, the stock {a[:2]}, the battery is {r}')
                    break
                if abs(a[2] - b[2]) > 5:
                    out.append(f'{what} {k}: the stock takes {a[2]} dK, FW89 {b[2]}')
                    break
            yield_ = decide(data, fw, board, stocks, fws)
            if yield_:
                out.append(f'offset {off}{name}: {yield_}')
    return out


def decide(data, fw, board, stocks, fws):
    """Each side's decisions on its own readings: FW89 must not give more current in all."""
    stock, form = Stock(data), board_form(board)
    Fw89(fw, form)
    tail = (0, 100)
    stock.read(*stocks[0], *tail)
    stock.run(stock.handler, MSG)
    stock.message(stock.plug)
    fw.fw_plug(True)
    fw.fw_check(*fws[0], *tail)
    given = [0, 0]
    for k, (a, b) in enumerate(zip(stocks, fws)):
        if k:
            stock.check(*a, *tail)
            fw.fw_check(*b, *tail)
        given[0] += sum(stock.ticks(LONG))
        given[1] += sum(fw.fw_tick() for _ in range(LONG))
        if given[1] > given[0] + LONG:
            return f'check {k}: FW89 gave {given[1]} ticks of current by then, the stock {given[0]}'
    return None


def never_more(data, fw, form):
    """Above FW89's own limits: it never gives more than the stock."""
    out = []
    runs = {f'H {high}': room(10, 3800, 3700) + room(10, high, 4100) + room(12, high, 4260)
            for high in (4260, 4290, 4340, 4400)}
    if stock_charging.limit(data) != fw.fw_deadline():
        runs[LIMIT] = room(stock_charging.limit(data) + 5, 4149, 4100)
    for name, readings in runs.items():
        stock, fw89 = Stock(data), Fw89(fw, form)
        ticks = CHECK if len(readings) <= 130 else LONG
        stock.read(*readings[0])
        stock.run(stock.handler, MSG)
        stock.message(stock.plug)
        fw.fw_plug(True)
        fw.fw_check(*readings[0])
        for k, reading in enumerate(readings):
            if k:
                stock.check(*reading)
                fw.fw_check(*reading)
            a, b = sum(stock.ticks(ticks)), sum(fw.fw_tick() for _ in range(ticks))
            if b > a:
                out.append(f'{name}, check {k}: FW89 {fw89.get()} {b} ticks, stock {stock.get()} {a}')
                break
    return out


def check(data, path, board, fw, free, walks=20, own=False, show=False, only=None):
    """Everything on one fullflash: the failures, how many checks ran, what to say of its limit.
    only: of the scenarios these, and nothing else."""
    mine, theirs, limit = board_form(board), own_form(path), stock_charging.limit(data)
    form, failed, note = theirs if own else mine, {}, ''
    if mine != theirs:
        text = f'the fullflash has {theirs[0]}, {theirs[1]} ms, R65_CHARGE {mine[0]}, {mine[1]} ms'
        if own:
            note = f'; {text}'
        else:
            failed['board data'] = [text]
    if limit != fw.fw_deadline():
        if (fw.fw_deadline(), limit) == (2160, 2880):
            note += '; FW89 stops after 3 hours, this stock after 4'
        else:
            failed['time limit'] = [f'{fw.fw_deadline()} checks, the stock {limit}']
    runs = {**SCENARIOS, **limits(fw.fw_deadline(), limit),
            **{f'walk {s}': walk(s) for s in range(walks)}}
    if only is not None:
        runs = {n: runs[n] for n in only}
    for lib, some in ((fw, runs), *(() if only is not None else ((free, ABOVE), (free, at_edges())))):
        for name, readings in some.items():
            if show:
                print('  ', name)
            p = compare(data, lib, form, readings, show)
            if p:
                failed[name] = p
    if only is not None:
        return failed, len(runs) + 2, note
    others = {'above FW89\'s limits': never_more(data, fw, form), 'the guard': fw_guard(data, fw, form),
              'the measurement': measure(data, fw, board)}
    failed.update({name: p for name, p in others.items() if p})
    return failed, len(runs) + len(ABOVE) + len(at_edges()) + len(others) + 2, note


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--show', action='store_true')
    parser.add_argument('--own-form', action='store_true')
    parser.add_argument('--walks', type=int, default=20, help='random walks of 120 checks')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    try:
        import unicorn  # noqa: F401
    except ImportError:
        print('skipped: Unicorn is not installed; it is optional and not part of FW89 (pip install unicorn)')
        return 77
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        libs = build(tmp), build(tmp, **NO_PEAK)
        for path in args.fullflash:
            data = Path(path).read_bytes()
            board, model = stock_card.identity(data)
            if not board:
                print('SKIP', path, 'has no SGOLD model string')
                continue
            failed, n, note = check(data, path, board, *libs, args.walks, args.own_form, args.show)
            print(f'{model}: battery handler {Flash(data).handler():08X}, {n - len(failed)} of {n} '
                  f'checks passed{note}')
            for name, p in failed.items():
                print('  ', name, *p, sep='\n      ')
            bad += bool(failed)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
