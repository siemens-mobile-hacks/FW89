#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89's SGOLD camera next to the stocks' own, executed.

Runs a stock's camera functions from the fullflash and siecamera's (third_party/siecamera, compiled for the
host) on the same modelled bridge and sensor, and compares every register access, sleep and frame wait:

  bridge   wake, the sensor's detection and start, the view at each zoom, its end, stills in each quality, sleep
  sensors  each sensor's functions: probe, start, modes, white balance, brightness, flicker, off; random orders
           on random register contents
  light    each sensor's look at the light, on random contents and modes

The stock's functions are executed in the CPU emulator Unicorn, which is GPL-2.0: FW89 neither ships nor needs
it, and this tool only uses it when a developer has installed it (`pip install unicorn`); without it, it says
so and exits 77.

The addresses below are of three reference firmwares (S66 v34, CX65 v50, CX75 v25), which must be among the
dumps; the same functions are found in the others by their instructions, leaving branch targets and
constants' places out. What is left out of a comparison, because FW89 differs on purpose or because it is the
panel's, is in PANEL, INTERRUPTS and at each compare() call; doc/hw/sgold-camera-s1d13716.md and
sgold-camera-s1d13732.md say why.

usage: sgold_camera_compare.py [PHONE ...] [--dump PHONE=PATH ...] [--part bridge|sensors|light] [--seeds N]
"""
import argparse
import ctypes as C
import importlib.util
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools/re'), str(ROOT / 'tools'), str(ROOT / 'tools/sgold')]
import routes  # noqa: E402
import stock_sgold_camera as stock  # noqa: E402

BASE, STACK, STUB, BACK = 0xA0000000, 0x7F00F000, 0x7F000200, 0x7F000100
WIDE, NEWER = ('s66', 's65', 'cx75', 'm75'), ('c72', 'c75', 'me75', 'cf75')
OLD_BUS = ('s66', 's65', 'cx65', 'cx70', 'm65', 'sl65', 'c65', 'c6v')
# hw_GetMobileType's answer.
TYPES = {'s66': 6, 's65': 6, 'cx65': 0, 'cx70': 5, 'm65': 4, 'c65': 7, 'c72': 14, 'c6v': 7, 'sl65': 11, 'c75': 9,
         'me75': 13, 'cf75': 10, 'cx75': 1, 'm75': 2}
# Register access, NU_Sleep, the frame wait, the event wait and the mobile type.
PRIMITIVES = {
    's66': {'write': 0xA096E7B0, 'read': 0xA096E8D4, 'sleep': 0xA082AF1C, 'frame': 0xA12E4E1C, 'event': 0xA12E4EFC,
            'type': 0xA140BEF8},
    'cx75': {'write': 0xA0ABE9FC, 'read': 0xA0ABEB20, 'sleep': 0xA020D9D4, 'frame': 0xA0A8AC70, 'event': 0xA0A8AEB0},
    'cx65': {'write': 0xA128D8E8, 'read': 0xA128D5F4, 'sleep': 0xA082AD68, 'frame': 0xA126BF00, 'event': 0xA126BEC0}}
# The camera's functions and what they call that isn't the camera's: clocks, locks, pins, panel, interrupts.
NARROW = {'wake': 0xA126C250, 'sleep': 0xA126C3E4, 'on': 0xA126D378, 'off': 0xA126D414, 'view': 0xA126CC8C,
          'stop': 0xA126CEB4, 'still': 0xA126C8EC, 'parameter': 0xA126CEF4, 'video': 0xA126CB3C}
NARROW_STUBS = {'clock': 0xA1238EBC, 'lock': 0xA126F870, 'unlock': 0xA126F83C, 'gpio': 0xA1298198, 'ssc': 0xA1297BA0,
                'acquire': 0xA12984F4, 'bus': 0xA128D500, 'install': 0xA128D700, 'release': 0xA128D7C8,
                'free': 0xA12984D8, 'ack': 0xA128D858, 'enable': 0xA128D820, 'disable': 0xA128D83C,
                'edge': 0xA128D89C, 'baud': 0xA128DF40, 'decode': 0xA126C790, 'after': 0xA126BE34,
                'flash': 0xA1296784, 'state': 0xA128CC68, 'mail': 0xA082A728}
NARROW_STATE = {'panel': 0xA870DD10, 'done': 0xA870DDD0, 'length': 0xA870DDE0}
WIDE_AT = {
    's66': {'wake': 0xA12E522C, 'on': 0xA0B30B28, 'view': 0xA12E60AC, 'stop': 0xA12E63B4, 'still': 0xA12E5C1C,
            'select': 0xA12E583C, 'clock': 0xA1257B08, 'lock': 0xA0AAB390, 'unlock': 0xA0AAB35C, 'open': 0xA12E5170,
            'card': 0xA1395AE4, 'free': 0xA0B320A4, 'ack': 0xA096E748, 'enable': 0xA096E710, 'service': 0xA095E388,
            'exit': 0xA152AE80, 'exit2': 0xA152ACE0, 'show': 0xA096EC68, 'properties': 0xA12E5090,
            'panel': 0xA12E5660, 'timer': 0xA0829CA0, 'edge': 0xA096E764, 'flash': 0xA0C5E87C, 'state': 0xA10BDCF8,
            'mail': 0xA082A8DC, 'fifo': 0xA0A0D348, 'overlay': 0xA12E6C30, 'keep': 0xA0A0D700, 'layer': 0xA096EC50,
            'layer2': 0xA096EC38, 'post': 0xA12E4C40, 'burst': 0xA096FF80, 'leave': 0xA12E6BE4,
            'parameter': 0xA12E6568},
    'cx75': {'wake': 0xA0A8B104, 'on': 0xA0AC3CC0, 'view': 0xA0A8BF90, 'stop': 0xA0A8C264, 'still': 0xA0A8BA38,
             'select': 0xA0A8B658, 'clock': 0xA0A91F80, 'lock': 0xA0AC6710, 'unlock': 0xA0AC66DC, 'open': 0xA0A8B044,
             'card': 0xA0AC2F74, 'free': 0xA0ACBA58, 'ack': 0xA0ABE994, 'enable': 0xA0ABE95C, 'service': 0xA0A9A0CC,
             'exit': 0xA07CD324, 'exit2': 0xA07CD184, 'show': 0xA0ABEF00, 'properties': 0xA0A8BE74,
             'panel': 0xA0A8B558, 'timer': 0xA020C758, 'edge': 0xA0ABE9B0, 'flash': 0xA0AC9BA4, 'state': 0xA0ABDAD4,
             'mail': 0xA020D394, 'fifo': 0xA0ABE1C8, 'overlay': 0xA0A8C8A0, 'keep': 0xA0ABE580, 'layer': 0xA0ABEEE8,
             'layer2': 0xA0ABEED0, 'parameter': 0xA0A8C418}}
RUN = ('wake', 'on', 'off', 'view', 'stop', 'still', 'sleep', 'video', 'select')
PANEL = {False: {0, 1, 0x15, 0x3A, 0x48, 0x4C, 0x240, 0x241, 0x242, 0x244, 0x246, *range(0x228, 0x22C)},
         True: {*range(0x20, 0x70), *range(0x200, 0x23F), 0x246, 0x248, 0x328}}
INTERRUPTS = {False: {0x300, 0x302}, True: {0xA00, 0xA02, 0xA04}}
# What each sensor answers to be the one its probe wants.
IDENTITY = {1: {1: 0}, 2: {0: 0x60, 1: 0x60}, 4: {}, 5: {4: 0x13}, 6: {0x2226: 1, 0x2225: 0xF, 0x222F: 1},
            7: {0xA: 0x96, 0xB: 0x49, 0x1C: 0x7F, 0x1D: 0xA2}, 8: {1: 5, 0xF0: 0x32, 0xF1: 0x36, 0xF2: 0x32},
            9: {0xA: 0x96, 0xB: 0x52, 0x1C: 0x7F, 0x1D: 0xA2}, 10: {0: 0x14, 1: 0x3A, 0xFF: 0x14, 0x100: 0x3A},
            11: {1: 3}, 12: {0: 0x20, 1: 0x30, 2: 3}, 13: {0xA: 0x76, 0xB: 0x60, 0x1C: 0x7F, 0x1D: 0xA2}}


# --- Finding functions -----------------------------------------------------------------------------------------

def word(data, at):
    return struct.unpack_from('<I', data, at - BASE)[0]


def branch(at, w):
    return at + 8 + 4 * (((w & 0xFFFFFF) ^ 0x800000) - 0x800000)


def pool(data, at):
    """The constant or the branch target that an instruction names, else None."""
    w = word(data, at)
    if w & 0x0F7F0000 == 0x051F0000:
        return word(data, at + 8 + (w & 0xFFF if w >> 23 & 1 else -(w & 0xFFF)))
    return branch(at, w) if w >> 24 & 15 == 11 else None


def end(data, at):
    far = at
    while True:
        w = word(data, at)
        if w >> 25 & 7 == 5 and not w >> 24 & 1 and branch(at, w) < at + 0x800:
            far = max(far, branch(at, w))
        at += 4
        if at > far and w >> 28 == 14 and (w & 0x0FFF8000 == 0x08BD8000 or w == 0xE12FFF1E or w >> 24 == 0xEA):
            return at


def masked(w):
    if w >> 25 & 7 == 5:
        return w & 0xFF000000
    if w & 0x0F7F0000 == 0x051F0000:
        return w & 0xFF7FF000
    return w & 0xFFFFF000 if w & 0x0FFF0000 in (0x028F0000, 0x024F0000) else w


def find(data, ref, at, stop=None):
    """Where the function at `at` of the dump `ref` is in `data`."""
    n = ((stop or end(ref, at)) - at) // 4
    words = struct.unpack_from(f'<{n}I', ref, at - BASE)
    plain = [masked(w) for w in words]
    for i in range(n - 1):
        if plain[i:i + 2] == list(words[i:i + 2]) and words[i] != words[i + 1]:
            key, out, o = struct.pack('<2I', *words[i:i + 2]), [], 0
            while (o := data.find(key, o)) >= 0:
                start = o - 4 * i
                if start >= 0 and not start % 4 and start + 4 * n <= len(data) and \
                        [masked(w) for w in struct.unpack_from(f'<{n}I', data, start)] == plain:
                    out.append(start + BASE)
                o += 1
            return out
    return []


def calls(data, at):
    """[(place, target)] of a function's unconditional calls."""
    return [(x, branch(x, word(data, x))) for x in range(at, end(data, at), 4) if word(data, x) >> 24 == 0xEB]


def called(data, at):
    return [target for _, target in calls(data, at)]


def prologues(data, a, b):
    return [x for x in range(a, b, 4) if word(data, x) >> 16 == 0xE92D and word(data, x) & 0x4000]


def votes(data, ref, pairs):
    """{constant or call target of the reference: the other dump's} from functions that are the same in both."""
    out = {}
    for at, there in pairs:
        for k in range(at, end(ref, at), 4):
            x, y = pool(ref, k), pool(data, there + k - at)
            if x and y:
                out.setdefault(x, set()).add(y)
    return {k: v.pop() for k, v in out.items() if len(v) == 1}


def locate_narrow(data, ref):
    out = {}
    for name, at in {**NARROW, **NARROW_STUBS}.items():
        m = find(data, ref, at)
        if len(m) == 1:
            out[name] = m[0]
    known = votes(data, ref, [(at, out[n]) for n, at in {**NARROW, **NARROW_STUBS}.items() if n in out])
    for name, at in {**NARROW_STUBS, **NARROW_STATE, **NARROW}.items():
        if name not in out and at in known:
            out[name] = known[at]
    if 'wake' not in out:   # the C75's generation: the same functions in the same order, some rewritten
        out['wake'] = prologues(data, out['sleep'] - 0x300, out['sleep'])[-1]
        out['still'] = prologues(data, out['sleep'], out['video'])[-1]
        out['view'] = next(x for x in prologues(data, out['video'], out['stop'])
                           if out['baud'] in called(data, x)[:8])
        out['on'] = prologues(data, out['stop'], out['off'])[-1]
        w, s = called(data, out['wake']), called(data, out['still'])
        out['acquire'], out['ssc'], out['free'], out['ack'] = w[3], w[4], w[-4], w[-3]
        out['after'], out['flash'] = s[-1], s[8]
    if missing := {*NARROW, *NARROW_STUBS, *NARROW_STATE} - set(out):
        raise ValueError(f'not found: {sorted(missing)}')
    return out


def locate_wide(data, ref, at):
    out = {}
    for name, a in at.items():
        m = find(data, ref, a)
        if len(m) == 1:
            out[name] = m[0]
    if 'wake' not in out:   # the S65's asks for the SP65
        guess = out['stop'] - (at['stop'] - at['wake'])
        out['wake'] = max(prologues(data, guess - 0x400, guess + 0x400), key=lambda x: end(data, x) - x)
        w = called(data, out['wake'])
        out.setdefault('ack', w[-2])
        out.setdefault('enable', w[-1])
    known = votes(data, ref, [(a, out[n]) for n, a in at.items() if n in out and find(data, ref, a)])
    for name, a in at.items():
        if name not in out:
            if a not in known:
                raise ValueError(f'{name} not found')
            out[name] = known[a]
    return out


# --- The model -------------------------------------------------------------------------------------------------

class Sensor:
    """Registers by number. The ADCMs' status register answers a finished start-up."""

    def __init__(self, number, registers=None, address=None):
        self.r = {} if registers is None else registers
        self.width = 2 if number == 6 else 1
        self.address, self.agilent = address, number in (2, 4)
        self.settle()
        self.r.update(IDENTITY.get(number, {}))

    def settle(self):
        """An ADCM that has done what it was told; the stock waits for that without a limit."""
        if self.agilent:
            self.r.update({**dict.fromkeys(range(256), 0), 4: 99})


class Bridge:
    """A bridge's registers, its bus master and the sensor on it; `log` is every access from outside."""

    def __init__(self, wide, sensor, registers):
        self.wide, self.sensor, self.r, self.log = wide, sensor, dict(registers), []
        self.bus = 0x180 if wide else 0x80
        self.sent, self.at, self.refused = [], 0, False

    def write(self, reg, value):
        self.log.append(('W', reg, value))
        if reg in ((0x982, 0xA06) if self.wide else (0x802, 0x804, 0x300)):
            self.r[reg] = self.r.get(reg, 0) & ~value
            return
        self.r[reg] = value
        if reg == self.bus + 2:
            self.command(value)
        if self.wide and reg == 0x114 and value == 8:
            self.r[0xA06] = 8
        if self.wide and reg == 0x114 and value == 4 and self.r.get(0x112, 0) & 0x40:
            self.r.update({0x982: 2, 0x9A8: 0x48D, 0x9B4: 0x1234, 0x9B6: 0, 0x1004: 0})
        if not self.wide and reg == 0x108 and value & 7 == 2:
            self.r.update({0x802: 2, 0x81C: 0x34, 0x81D: 0x12})

    def read(self, reg):
        value = self.r.get(reg, 0)
        if reg == self.bus:
            value = value & ~0x4B | (2 if self.refused else 0)
        self.log.append(('R', reg, value))
        return value

    def command(self, value):
        condition, byte, s = self.r.get(self.bus + 4, 0), self.r.get(self.bus + 8, 0), self.sensor
        if value & 2:
            if s.agilent:
                s.r[9] = int(s.r[4] in (1, 99))
            self.r[self.bus + 6] = s.r.get(self.at, 0) & 0xFF
            self.at += 1
        elif condition & 3 == 3:
            self.refused = s.address is not None and byte >> 1 != s.address
            if not byte & 1:
                self.sent = []
        else:
            self.sent.append(byte)
            if len(self.sent) <= s.width:
                self.at = int.from_bytes(bytes(self.sent), 'big')
            else:
                if self.at != 0x2226:   # the AU70's result is always ready
                    s.r[self.at] = byte
                self.at += 1


class Stock:
    """A phone's firmware, its functions called one by one."""

    def __init__(self, phone, data, primitives):
        import unicorn
        from unicorn import arm_const as arm
        self.error = unicorn.UcError
        self.arm, self.uc, self.data = arm, unicorn.Uc(unicorn.UC_ARCH_ARM, unicorn.UC_MODE_ARM), data
        u = self.uc
        u.mem_map(BASE, len(data) + 0xFFFFF & ~0xFFFFF)
        u.mem_write(BASE, data)
        for at, size in ((0, 0x100000), (0x7F000000, 0x10000), (0xA8000000, 0x1000000), (0xF0000000, 0x8000000)):
            u.mem_map(at, size)
        source, ram, n = stock.initialised(data)
        self.initial = ram, data[source:source + n]
        self.records, self.bridge, self.ticks = stock.records(data), None, 0
        self.reset()

        def timer(uc, _access, at, _size, _value, _user):
            self.ticks += 64
            uc.mem_write(at, struct.pack('<I', self.ticks))
        u.hook_add(unicorn.UC_HOOK_MEM_READ, timer, begin=0xF4B00000, end=0xF4B000FF)
        u.hook_add(unicorn.UC_HOOK_INTR, lambda *_: None)
        self.CODE = unicorn.UC_HOOK_CODE
        log = lambda *event: self.bridge.log.append(event)  # noqa: E731
        for name, f in {'write': lambda: self.bridge.write(self.arg(0) & 0xFFFF, self.arg(1) & 0xFFFF),
                        'read': lambda: self.bridge.read(self.arg(0) & 0xFFFF), 'sleep': lambda: log('S', self.arg(0)),
                        'frame': lambda: log('F'), 'event': lambda: log('E', self.arg(0)),
                        'type': lambda: TYPES[phone]}.items():
            if name in primitives:
                self.hook(primitives[name], f)

    def arg(self, i):
        return self.uc.reg_read(self.arm.UC_ARM_REG_R0 + i)

    def hook(self, at, answer):
        def hooked(uc, *_):
            value = answer()
            uc.reg_write(self.arm.UC_ARM_REG_R0, value if isinstance(value, int) else 0)
            uc.reg_write(self.arm.UC_ARM_REG_PC, uc.reg_read(self.arm.UC_ARM_REG_LR) & ~1)
        self.uc.hook_add(self.CODE, hooked, begin=at, end=at)

    def reset(self):
        self.uc.mem_write(0xA8000000, bytes(0x1000000))
        self.uc.mem_write(*self.initial)

    def poke(self, at, *words):
        self.uc.mem_write(at, struct.pack(f'<{len(words)}I', *words))

    def call(self, at, *args, count=3000000):
        """The function's result and what it did to the bridge."""
        u, arm, start = self.uc, self.arm, len(self.bridge.log)
        for i in range(8):
            u.reg_write(arm.UC_ARM_REG_R0 + i, args[i] if i < min(len(args), 4) else 0)
        u.reg_write(arm.UC_ARM_REG_SP, STACK)
        u.reg_write(arm.UC_ARM_REG_LR, BACK)
        u.emu_start(at, BACK, count=count)
        if u.reg_read(arm.UC_ARM_REG_PC) != BACK:
            raise ValueError(f'the function at {at:X} stands at {u.reg_read(arm.UC_ARM_REG_PC):X}')
        return self.arg(0), self.bridge.log[start:]

    def sensor(self, number, offset, *args, **more):
        return self.call(word(self.data, BASE + self.records[number][0] + offset), *args, **more)


U8, U16, U32, PTR, BOOL = C.c_uint8, C.c_uint16, C.c_uint32, C.c_void_p, C.c_bool
CALLBACKS = (('read', C.CFUNCTYPE(U16, PTR, U16)), ('write', C.CFUNCTYPE(None, PTR, U16, U16)),
             ('sleep', C.CFUNCTYPE(None, PTR, C.c_uint)), ('frame', C.CFUNCTYPE(BOOL, PTR)),
             ('memory', C.CFUNCTYPE(BOOL, PTR, U32, PTR, U32)), ('fifo', C.CFUNCTYPE(BOOL, PTR, PTR, U32)),
             ('bus_error', C.CFUNCTYPE(None, PTR, U8, U16, U16)))


class Port(C.Structure):
    _fields_ = [('ctx', PTR), *CALLBACKS]


class Script(C.Structure):
    _fields_ = [*((n, U8) for n in ('id', 'bus', 'access', 'input', 'white_again', 'flickers')),
                *((n, U16) for n in ('width', 'height', 'probe', 'init', 'off', 'light')), ('mode', U16 * 8),
                ('white', U16), ('bright', U16), ('flicker', U16), ('aux', U16 * 2), ('aux_property', U8 * 2)]


class Camera(C.Structure):
    _fields_ = [('port', C.POINTER(Port)), ('chip', C.c_int), ('old_bus', BOOL), ('pll', U16), ('pll_ticks', U8),
                ('clock', U8), ('code', C.c_char_p), ('code_size', U32), ('select', C.POINTER(U16)),
                ('sensor', C.POINTER(Script)), ('mode', C.c_int), ('preview', C.c_int), ('property', U8 * 3), ('flags', U8), ('errors', U8),
                ('light', U8), ('dark', BOOL), ('viewing', BOOL), ('woken', BOOL), ('page', U8), ('id', U16),
                ('slot', U16 * 4), ('lines', U16), ('gain', U16), ('scale', U8), ('level', U8)]


class Window(C.Structure):
    _fields_ = [(n, U16) for n in ('left', 'top', 'width', 'height')] + [('reduce', U8)]


def library(folder):
    source, out = ROOT / 'third_party/siecamera', Path(folder) / 'siecamera.so'
    check = Path(folder) / 'size.c'
    check.write_text('#include "siecamera_epson.h"\n'
                     f'_Static_assert(sizeof(struct siecamera_epson) == {C.sizeof(Camera)}, "Camera");\n'
                     f'_Static_assert(sizeof(struct siecamera_script_sensor) == {C.sizeof(Script)}, "Script");\n')
    subprocess.run(['gcc', '-std=c17', '-shared', '-fPIC', '-O1', f'-I{source}/include', '-o', out, check,
                    *(source / f'src/siecamera_{f}.c' for f in ('script', 'light', 'epson'))], check=True)
    lib = C.CDLL(str(out))
    for name in ('epson_run', 'epson_measure'):
        getattr(lib, name).restype = BOOL
    lib.epson_run.argtypes = [C.POINTER(Camera), U16]
    return lib


class Ours:
    """siecamera with the phone's scripts."""

    def __init__(self, lib, scripts, phone, bridge):
        self.lib, self.bridge, self.pool = lib, bridge, scripts
        log = lambda *event: bridge.log.append(event) or True  # noqa: E731

        def fifo(_ctx, _data, n):
            bridge.r[0x9A8] = 0
            return log('D', n)
        functions = {'read': lambda _, r: bridge.read(r), 'write': lambda _, r, v: bridge.write(r, v),
                     'sleep': lambda _, t: log('S', t) and None, 'frame': lambda _: log('F'),
                     'memory': lambda _, at, data, n: log('M', at, n), 'fifo': fifo, 'bus_error': lambda *_: None}
        self.port = Port(None, *(kind(functions[name]) for name, kind in CALLBACKS))
        rows = [scripts.sensors[i] for i in dict(scripts.phones)[phone]]
        self.sensors = (Script * len(rows))(*(Script(*r[:12], (U16 * 8)(*r[12]), *r[13:16], (U16 * 2)(*r[16]),
                                                     (U8 * 2)(*r[17])) for r in rows))
        self.order = (U8 * len(rows))(*range(len(rows)))
        self.select, self.code = (U16 * len(scripts.select))(*scripts.select), bytes(scripts.code)
        sirius = phone in ('cx75', 'm75')
        self.camera = Camera(C.pointer(self.port), int(phone in WIDE), phone in OLD_BUS, 0x1E48 if sirius else 0x2840,
                             32 if sirius else 25, 9 if sirius else 1, self.code, len(self.code), self.select)

    def use(self, number):
        self.camera.sensor = C.pointer(next(s for s in self.sensors if s.id == number))
        self.camera.property[1], self.camera.light = 3, 7
        return self.camera.sensor.contents

    def call(self, name, *args):
        start = len(self.bridge.log)
        result = getattr(self.lib, name)(C.byref(self.camera), *args)
        return result, self.bridge.log[start:]


# --- Comparing -------------------------------------------------------------------------------------------------

def show(log):
    names = {'W': lambda r, v: f'{r:X}={v:X}', 'R': lambda r, v: f'{r:X}?', 'S': lambda t: f'~{t}'}
    return ' '.join(names[e[0]](*e[1:]) if e[0] in names else ','.join(map(str, e)) for e in log)


def transfers(log, bus):
    """The bus commands as one event each, with their condition and byte: the order in which a stock loads those
    two registers varies, and so does what it polls."""
    r, out = {}, []
    for e in log:
        if e[0] == 'W' and bus < e[1] <= bus + 8:
            if e[1] == bus + 2:
                out.append(('T', r.get(bus + 4), None if e[2] & 2 else r.get(bus + 8), e[2]))
            else:
                r[e[1]] = e[2]
        elif e[0] == 'R' and bus <= e[1] <= bus + 6:
            if e[1] == bus + 6:
                out.append(('B', e[2]))
        else:
            out.append(e)
    return out


class Result:
    def __init__(self, phone):
        self.phone, self.same, self.different = phone, 0, []

    def compare(self, what, a, b, drop=()):
        clean = [[e if e[0] != 'R' else ('R', e[1], 0) for e in log if e[0] not in 'GEJ' and
                  not (e[0] in 'WR' and e[1] in drop)] for log in (a, b)]
        x, y = clean
        if x == y:
            self.same += 1
            return
        k = next((i for i, (p, q) in enumerate(zip(x, y)) if p != q), min(len(x), len(y)))
        self.fail(f'{what}, step {k}:\n    stock {show(x[max(k - 4, 0):k + 12])}\n    FW89  '
                  f'{show(y[max(k - 4, 0):k + 12])}')

    def fail(self, text):
        self.different.append(text)
        print(f'{self.phone}: DIFFERENT: {text}')


def rectangle(st, size, right, bottom):
    """The stock's request: its number for the size and the rectangle on the panel."""
    st.uc.mem_write(0xA8F10000, struct.pack('<BBHHHHHii', size, 0, 0, 0, right, bottom, 0, 2, 40))
    return 0xA8F10000


def centred(unit, steps, zoom):
    """The view's window: `steps` units wide and high at zoom 0, from the sensor's first pixel."""
    n = steps - zoom
    return Window(zoom * unit[0] // 2, zoom * unit[1] // 2, n * unit[0], n * unit[1], n)


def stubs(st, at, names, results=None):
    for name in names:
        value = (results or {}).get(name, 1)
        st.hook(at[name], lambda name=name, value=value: st.bridge.log.append(('G', name)) or value)


def bridge_narrow(result, st, at, lib, scripts, number):
    phone, no_panel = result.phone, PANEL[False]
    size = stock.SIZES[number]
    vga = size[0] == 640
    model = lambda: Bridge(False, Sensor(number, {}, st.records[number][1]), {})  # noqa: E731
    st.reset()
    st.bridge, ours = model(), Ours(lib, scripts, phone, model())
    panel, first = at['panel'], at['panel'] - (0x20 if phone in NEWER else 0x14)
    st.uc.mem_write(0xA8F00000, bytes([1, 0, 0, 0]) + struct.pack('<7I', 0, 8, 1, 0, 0, 132, 176))
    st.poke(panel, 0xA8F00000, 0xA8F00000)
    st.poke(first, 1)
    st.uc.mem_write(panel + 0xC, b'\1\1')
    # The first three buffer registers are the view's; the stock's wake already writes them.
    result.compare('wake', st.call(at['wake'], 1 if vga else 5)[1], ours.call('siecamera_epson_wake')[1],
                   no_panel | {0x224, 0x225, 0x226})
    found, a = st.call(at['on'])
    failed, b = ours.call('siecamera_epson_start', ours.sensors, ours.order, len(ours.order))
    result.compare(f'start of sensor {number}', transfers(a, 0x80), transfers(b, 0x80))
    if not found or failed or ours.camera.sensor.contents.id != number:
        return result.fail(f'sensor {number}: found {found} by the stock, {failed} by FW89')
    unit, steps, view = ((128, 96), 5, rectangle(st, 10, 127, 95)) if vga else ((116, 96), 3, rectangle(st, 7, 115, 95))
    for zoom in range(steps):
        st.call(at['parameter'], 3, zoom + 1)
        a, b = st.call(at['view'], view, 0, 1)[1], ours.call('siecamera_epson_view',
                                                             C.byref(centred(unit, steps, zoom)), 0)[1]
        result.compare(f'view, zoom {zoom}', a, b, no_panel | INTERRUPTS[False])
        a = [('F',) if e == ('E', 5) else e for e in st.call(at['stop'], 0)[1]]
        result.compare('end of the view', a, ours.call('siecamera_epson_view_stop')[1])
    for quality in range(3):
        for zoom, (w, h) in enumerate([size, (512, 384) if vga else (234, 192)]):
            st.call(at['parameter'], 2, quality)
            st.call(at['parameter'], 3, zoom + 1)
            a = st.call(at['still'], rectangle(st, 1 if vga else 5, size[0] - 1, size[1] - 1), 0xA8F20000, STUB, 0)[1]
            window = Window((size[0] - w) // 2, (size[1] - h) // 2, w, h, 1)
            b = ours.call('siecamera_epson_still', C.byref(window), quality, (U8 * 20000)(), 20000, C.byref(U32()))[1]
            # The stock's interrupt handler reads the flags, the length and the memory; its thumbnail comes last.
            i, j = next(k for k, e in enumerate(b) if e[0] == 'S'), next(k for k, e in enumerate(b) if e[0] == 'M')
            cut = a.index(('G', 'decode')) - 1
            result.compare(f'still, quality {quality}, zoom {zoom}', a[:cut], b[:i] + b[j + 1:], no_panel)
    result.compare('sleep', st.call(at['sleep'])[1], ours.call('siecamera_epson_sleep')[1])


def bridge_wide(result, st, at, lib, scripts, number):
    phone, sirius = result.phone, result.phone in ('cx75', 'm75')
    drop = PANEL[True] | INTERRUPTS[True]
    model = lambda: Bridge(True, Sensor(number, {}, st.records[number][1]), {0: 0x706A})  # noqa: E731
    st.reset()
    st.bridge, ours = model(), Ours(lib, scripts, phone, model())

    def level():
        ours.bridge.r.clear()
        ours.bridge.r.update(st.bridge.r)
    # Bypass bit and chip check are the display driver's; the last 50 ticks are both's. The stock's first wake
    # since the reset also lowers and raises the sensor's lines, which this one isn't.
    ours.camera.woken = True
    result.compare('wake', st.call(at['wake'], 0)[1], ours.call('siecamera_epson_wake')[1], drop | {0, 0xE, 0x14, 0x110})
    level()
    found, a = st.call(at['on'])
    failed, b = ours.call('siecamera_epson_start', ours.sensors, ours.order, len(ours.order))
    if not found or failed or ours.camera.sensor.contents.id != number:
        return result.fail(f'sensor {number}: found {found} by the stock, {failed} by FW89')
    # The CX75's oldest bus function goes on after a refused address, so only its transfers to the sensor count.
    a, b = (transfers(log, 0x180) for log in (a, b))
    if number == 11:
        a, b = (log[log.index(('T', 3, st.records[number][1] * 2, 1)):] for log in (a, b))
    result.compare(f'start of sensor {number}', a, b)
    state = pool(st.data, at['select'] + 4)
    request = pool(st.data, next(x for x, target in calls(st.data, at['view']) if target == at['select']) - 4)
    st.uc.mem_write(state + 0x4C, b'\1\5')
    for zoom in range(5):
        st.poke(state, 0)
        st.uc.mem_write(state + 8, bytes([zoom + 1]))
        st.uc.mem_write(request, bytes(st.uc.mem_read(rectangle(st, 10, 639, 479), 0x20)))
        level()
        window = centred((128, 96), 5, zoom)
        a, b = st.call(at['view'], request, 0, 1)[1], ours.call('siecamera_epson_view', C.byref(window), 0)[1]
        # One buffer instead of two (0240 bit 5) at the stock's first; the S66 writes its divider again; our last
        # event waits for the first picture.
        a, b = ([(e[0], e[1], e[2] & ~0x20) if e[:2] == ('W', 0x240) else e for e in log] for log in (a, b[:-1]))
        result.compare(f'view, zoom {zoom}', a, b, drop | {0x100, 0x242, 0x244})
        st.poke(state, 1)
        level()
        result.compare('end of the view', st.call(at['stop'])[1], ours.call('siecamera_epson_view_stop')[1], drop)
    st.poke(state, 0)
    for quality in range(3):
        for zoom in range(2):
            st.answer = bytes([quality]), bytes([zoom + 1])
            st.uc.mem_write(state + 8, bytes([zoom + 1, quality]))
            level()
            a = st.call(at['still'], rectangle(st, 0, 0, 0), 0xA8F20000, STUB, 0)[1]
            r = {e[1]: e[2] for e in a if e[0] == 'W' and 0x964 <= e[1] <= 0x96C}
            window = Window(r[0x964], r[0x966], r[0x968] - r[0x964] + 1, r[0x96A] - r[0x966] + 1, r[0x96C] & 0xFF)
            sensor = ours.camera.sensor.contents
            if not zoom and (window.left, window.top, window.width, window.height) != (0, 0, sensor.width, sensor.height):
                result.fail(f'sensor {number}: the stock takes {window.width}x{window.height}, '
                            f'FW89 {sensor.width}x{sensor.height}')
            b = ours.call('siecamera_epson_still', C.byref(window), quality, (U8 * 60000)(), 60000, C.byref(U32()))[1]

            def outside(log):
                """Without the loop that waits for the data: the stock's is woken, FW89's polls."""
                i = max(k for k, e in enumerate(log) if e == ('W', 0x114, 4))
                j = next(k for k, e in enumerate(log) if e[:2] == ('R', 0x9A6))
                return log[:i + 1] + log[j:]
            result.compare(f'still, quality {quality}, zoom {zoom}', outside(a), outside(b), drop | {0x98A})


def bridges(result, st, dumps, lib, scripts):
    phone, wide = result.phone, result.phone in WIDE
    if wide:
        ref = 'cx75' if phone in ('cx75', 'm75') else 's66'
        at = locate_wide(st.data, dumps[ref], WIDE_AT[ref])
        stubs(st, at, set(at) - set(RUN) - {'mail', 'fifo', 'parameter'}, {'service': 0})
        st.answer = b'\0', b'\1'
        st.hook(at['parameter'], lambda: st.uc.mem_write(st.arg(1), st.answer[st.arg(0) == 3]))
        st.hook(at['mail'], lambda: st.bridge.log.append(('J',)))

        def fifo():
            st.bridge.r[0x9A8] = 0
            return st.arg(1)
        st.hook(at['fifo'], fifo)
    else:
        at = locate_narrow(st.data, dumps['cx65'])
        stubs(st, at, set(NARROW_STUBS) - {'mail'})

        def mail():
            if st.arg(2) == 0x6E:   # the still's wait
                st.poke(at['done'], 0)
                st.poke(at['length'], 0x1234)
                st.bridge.log.append(('J',))
        st.hook(at['mail'], mail)
    st.hook(STUB, lambda: 0)
    for number in stock.SENSORS[phone]:
        (bridge_wide if wide else bridge_narrow)(result, st, at, lib, scripts, number)


class Contents(dict):
    """A sensor's registers with a value each, the same in both runs."""

    def __init__(self, seed):
        super().__init__()
        self.seed = seed

    def get(self, key, _default=None):
        return self[key]

    def __missing__(self, key):
        return random.Random(f'{self.seed}/{key}').randrange(256)


POWERED = {0x72: 0, 0x64: 3, 0x104: 1, 0x15: 0x20, 0x30C: 3, 0x110: 1, 0x180: 0x780}


def sensors(result, st, lib, scripts, seeds):
    phone, wide = result.phone, result.phone in WIDE
    for number in stock.SENSORS[phone]:
        for seed in range(seeds):
            rng = random.Random(seed)
            st.reset()
            st.bridge, ours = (Bridge(wide, Sensor(number, Contents(seed)), POWERED) for _ in range(2))
            ours = Ours(lib, scripts, phone, ours)
            own, select = ours.use(number), scripts.select
            steps = [('probe', 0x10, (), own.probe), ('start', 0x14, (), own.init)]
            values = {'white': (0, own.white), 'brightness': (1, own.bright), 'flicker': (6, own.flicker)}
            order = ['brightness', 'white'] + [rng.choice(('mode', 'mode', *values)) for _ in range(25)]
            for name in order:
                if name == 'mode':
                    m = rng.randrange(8)
                    steps.append((f'mode {m}', 0x30, (m,), own.mode[m]))
                elif name != 'flicker' or own.flickers:
                    prop, row = values[name]
                    v = 3 if len(steps) == 2 else 0 if len(steps) == 3 else rng.randrange((4, 7, 2)[min(prop, 2)])
                    steps.append((f'{name} {v}', 0x1C, (prop, stock.LEVELS[v] if prop == 1 else v),
                                  (list(values).index(name), v, select[row + v] if row else 0)))
            for name, offset, args, script in [*steps, ('off', 0x18, (), own.off)]:
                a = st.sensor(number, offset, *args, count=400000)[1]
                if isinstance(script, tuple):
                    i, v, script = script
                    if (i, v) != (0, 3):
                        ours.camera.property[i] = v
                b = ours.call('epson_run', script)[1]
                before = len(result.different)
                result.compare(f'sensor {number}, seed {seed}, {name}',
                               *(transfers(log, 0x180 if wide else 0x80) for log in (a, b)))
                if len(result.different) > before:
                    break


def light(result, st, lib, scripts, seeds):
    phone, wide = result.phone, result.phone in WIDE
    for number in stock.SENSORS[phone]:
        for seed in range(seeds):
            rng, history = random.Random(f'{number}/{seed}'), []
            st.reset()
            st.bridge, ours = (Bridge(wide, Sensor(number, {}), POWERED) for _ in range(2))
            ours = Ours(lib, scripts, phone, ours)
            st.sensor(number, 0x14, count=900000)
            ours.call('epson_run', ours.use(number).init)
            for _ in range(30):
                if rng.random() < .35:
                    m = rng.randrange(8)
                    history.append(f'mode {m}')
                    for bridge in (st.bridge, ours.bridge):
                        bridge.sensor.settle()
                    st.sensor(number, 0x30, m, count=120000)
                    ours.call('siecamera_epson_mode', m)
                    continue
                registers = {k: rng.choice((0, 1, 2, 3, rng.randrange(256), rng.randrange(0x60)))
                             for k in (*range(768), *range(0x2062, 0x206D))}
                if rng.random() < .5:
                    registers |= {0x206B: 0, 0x2063: 0} if number == 6 else {0x23F: 0}
                for bridge in (st.bridge, ours.bridge):
                    bridge.sensor.r.clear()
                    bridge.sensor.r.update(registers)
                a = st.sensor(number, 0x2C, ours.camera.light, count=120000)[0] & 15
                ok = ours.call('epson_measure')[0]
                history.append(f'{a:X}')
                if ok and a == ours.camera.light:
                    result.same += 1
                else:
                    result.fail(f'light of sensor {number}: {ours.camera.light:X} after {", ".join(history[-8:])}')
                    break


def primitives_of(data, dumps):
    out = {}
    for name in ('write', 'read', 'sleep', 'frame', 'event', 'type'):
        for ref, at in PRIMITIVES.items():
            m = find(data, dumps[ref], at[name]) if name in at else ()
            if m:
                out[name] = m[0]
                break
    out.setdefault('frame', out['event'] + 0x40)   # the C6V's differs in one jump
    return out


def compare(phone, dumps, scripts, lib, parts=('bridge', 'sensors', 'light'), seeds=3):
    result, data = Result(phone), dumps[phone]
    st = Stock(phone, data, primitives_of(data, dumps))
    if 'sensors' in parts:
        sensors(result, st, lib, scripts, seeds)
    if 'light' in parts:
        light(result, st, lib, scripts, seeds)
    if 'bridge' in parts:
        bridges(result, st, dumps, lib, scripts)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('phones', nargs='*', metavar='PHONE')
    parser.add_argument('--dump', action='append', default=[], metavar='PHONE=PATH')
    parser.add_argument('--part', action='append', choices=('bridge', 'sensors', 'light'))
    parser.add_argument('--seeds', type=int, default=3)
    args = parser.parse_args()
    if not importlib.util.find_spec('unicorn'):
        print('Unicorn is not installed (optional, GPL-2.0, not part of FW89): nothing was compared')
        return 77
    paths = {**routes.dumps(), **dict(d.split('=', 1) for d in args.dump)}
    wanted = args.phones or [p for p in paths if stock.SENSORS.get(p)]
    dumps = {p: Path(paths[p]).read_bytes() for p in {*wanted, *PRIMITIVES}}
    scripts, _ = stock.build(paths, print)
    failed = False
    with tempfile.TemporaryDirectory() as folder:
        lib = library(folder)
        for phone in wanted:
            r = compare(phone, dumps, scripts, lib, args.part or ('bridge', 'sensors', 'light'), args.seeds)
            print(f'{phone:5} {r.same} the same, {len(r.different)} different', flush=True)
            failed |= bool(r.different)
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
