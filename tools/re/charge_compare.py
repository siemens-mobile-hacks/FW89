#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Runs an SGOLD stock's own charging code against FW89's (doc/hw/sgold-s66-charging.md).

    tools/re/charge_compare.py FULLFLASH...        compare; exit 1 on a difference
    tools/re/charge_compare.py --show FULLFLASH    also print every check of the scenarios

The stock's battery process is executed from the fullflash in the CPU emulator Unicorn, which is
GPL-2.0: FW89 neither ships nor needs it, no setup step installs it, and this tool only uses it when
a developer has installed it (`pip install unicorn`); without it, it says so and exits 77.

What runs is the process's message handler, state machine, regulator and pulse timer, unchanged. Only
what lies around them is replaced: the operating system's calls, the readings (GetAkku), the layer-1
state, the sampling health and the accessory driver that takes the current. FW89's side is
services/powerd/src/charge.c and hal/src/pmic/charge_pulse.h, compiled for the host. Both get the
same readings, a check every 1083 ticks, and must agree at every check on the state, the duty and
the level of PM_CHARGE_UC in every tick.

FW89 runs with the regulator form and pulse length the fullflash itself has. Where these aren't the
phone's in R65_CHARGE (another generation of its firmware), the result says so. FW89's time limit is
3 hours on every phone; where the stock's is longer, FW89 only has to stop first.

Where FW89 is stricter on purpose the scenarios stay outside it, and never_more() checks only that
FW89 never gives more: the in-pulse limit above 4250 mV (D121) and the guard in every state
(D98). Two differences are allowed: a restart up to 3 checks apart, and at full the stock's last
pulses, at a duty of 20 or less, run one check longer than FW89's.

Nothing of the stock is kept: the handler is found by its first instructions and the rest by
following its calls.
"""
import argparse
import ctypes
import os
import random
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/re'))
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


SHIM = r'''
#include <stdbool.h>
#include <stdint.h>
#include "core.h"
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
	struct charge_in in = {.temp_ok = true, .dk = dk, .busy = busy, .q = q,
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
'''


def build(tmp):
    src, lib = Path(tmp) / 'shim.c', Path(tmp) / 'shim.so'
    src.write_text(SHIM)
    inc = ['services/powerd/src', 'services/powerd/include', 'platform/include', 'hal/src/pmic',
           'services/telephony/include', 'services/audiod/include', 'lib/bus/include']
    subprocess.run([os.environ.get('CC', 'cc'), '-shared', '-fPIC', '-O1', '-std=gnu17',
                    *(f'-I{ROOT / i}' for i in inc), '-o', lib, src,
                    ROOT / 'services/powerd/src/charge.c'], check=True)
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
    'a call': room(3, 3800, 3700) + room(3, 3800, 3700, busy=1) + room(2, 4100, 4000, busy=1) +
        room(4, 4100, 4050) + room(2, 4230, 4210, busy=1),
    'a call, cold': room(2, 3950, 3920, 2900, 1) + room(2, 3900, 3880, 2900, 1),
    'sampling lost': room(3, 3800, 3700) + room(3, 3800, 3700, q=79) + room(8, 3800, 3700),
    'board above 60 C': room(3, 3800, 3700) + room(2, 3800, 3700, 3331) + room(8, 3800, 3700),
}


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


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--show', action='store_true')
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
        fw = build(tmp)
        for path in args.fullflash:
            data = Path(path).read_bytes()
            board, model = stock_card.identity(data)
            if not board:
                print('SKIP', path, 'has no SGOLD model string')
                continue
            form = own_form(path)
            runs = {**SCENARIOS, **limits(fw.fw_deadline(), stock_charging.limit(data)),
                    **{f'walk {s}': walk(s) for s in range(args.walks)}}
            failed = {}
            for name, readings in runs.items():
                if args.show:
                    print('  ', name)
                p = compare(data, fw, form, readings, args.show)
                if p:
                    failed[name] = p
            more = never_more(data, fw, form)
            print(f'{model}: battery handler {Flash(data).handler():08X}, {len(runs) - len(failed)} of '
                  f'{len(runs)} the same, above FW89\'s limits {"more current" if more else "never more"}'
                  + ('' if form == board_form(board) else
                     f'; form {form[0]}, {form[1]} ms: not the one FW89 uses on this phone'))
            for name, p in failed.items():
                print('  ', name, *p, sep='\n      ')
            for p in more:
                print('  ', p)
            bad += bool(failed or more)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
