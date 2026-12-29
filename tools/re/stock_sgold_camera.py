# SPDX-License-Identifier: MIT
"""The camera sensors of the SGOLD phones: which modules a phone's stock looks for, and what it writes to each
(doc/hw/sgold-camera-sensors.md has the facts and the addresses).

    stock_sgold_camera.py --check       every dump of FW89_FULLFLASH_<PHONE> and FW89_SGOLD_DUMPS

The sensors' register tables are read from the phones' fullflashes, checked by SHA-256, and joined with the steps
the stock makes in code, which RECIPES names. The result, gen/fw89_sgold_camera.h, is private data: it lives in
build/ only.

The header has one image's data for all phones:

  fw89_sgold_camera_code[]     the scripts, one after another; a script is named by its offset. Offset 0 is an
                               empty script. The same script is stored once.
  fw89_sgold_camera_select[]   script offsets, for properties and for the step SELECT
  fw89_sgold_camera_sensors[]  struct siecamera_script_sensor, one per module as a phone's stock drives it
  fw89_sgold_camera_phones[]   struct fw89_sgold_phone: a phone's sensors in the order they are looked for

A script is a list of steps, an operation byte and its operands; 16-bit operands are little-endian. Registers and
values are 16 bits wide in operands whatever the sensor's own width. Each step is OPS' name and:

  END
  WRITE n, n entries           an entry is register and value in the sensor's width (ACCESS): 2, 3 or 4 bytes
  SLEEP ticks                  the stock's OS ticks, 4.6 ms each
  FRAME n                      wait for n frames; not while no picture runs
  WAIT reg mask value n t      read until (register & mask) == value, n times at most (0: the stock has no limit),
                               t ticks apart
  CHANGE reg and or            write (register & and) | or
  SAVE slot reg                keep a register's value
  RESTORE slot reg             write it back
  SET f, CLEAR f               the sensor's flags 0..7; all are clear before probe
  IF f skip, UNLESS f skip     leave out `skip` bytes when the flag is clear, set
  IFREG reg mask value skip    leave out `skip` bytes unless (register & mask) == value
  UNLESSREG reg mask value skip   leave out `skip` bytes when (register & mask) == value
  IFID low high skip           leave out `skip` bytes unless the sensor's ID is in low..high
  SELECT i                     run the i-th selection for its property's present value
  CODE n argument              a calculation, CODES; doc/hw/sgold-camera-sensors.md describes each
  POWER n                      0 stop the bridge's I2C, 1 stop the sensor's clock, 2 assert reset, 3 supply off
  CLOCK v                      bridge register 0x0100 = v
  SPEED v                      the bus speed, 0 the slowest to 2
  EXPECT reg mask low high id  probe: the register must answer and hold low..high after the mask, or the module is
                               another one; id 1 keeps the value as the sensor's ID, 2 wants the kept one again.
                               Mask 0 without id only asks for an answer
  EXPECT3 reg a b c            probe: three bytes read from the register in one transfer
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import tempfile

TOOLS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TOOLS), str(TOOLS / 'sgold')]
import stock_resources as stock  # noqa: E402
import routes  # noqa: E402

BASE = 0xA0000000
OPS = ('END', 'WRITE', 'SLEEP', 'FRAME', 'WAIT', 'CHANGE', 'SAVE', 'RESTORE', 'SET', 'CLEAR', 'IF', 'UNLESS', 'IFREG',
       'UNLESSREG', 'IFID', 'SELECT', 'CODE', 'POWER', 'CLOCK', 'SPEED', 'EXPECT', 'EXPECT3')
OP = {name: i for i, name in enumerate(OPS)}
CODES = ('AU70_ID', 'AU70_HALVE', 'AU70_DOUBLE', 'AU70_METER', 'AU70_STILL', 'OV9640_STILL', 'OV9650_METER',
         'OV9650_STILL')
POWER = ('i2c', 'clock', 'reset', 'supply')
# How a sensor is addressed: registers and values of 8 bits, registers of 16, Agilent's and Micron's pages.
ACCESS = {'A8D8': 'BB', 'A16D8': 'HB', 'ADCM1700': 'HH', 'MICRON': 'HH'}
LEVELS = (0, 17, 33, 50, 67, 83, 100)

# The sensors each stock looks for, in order. The SP65's and the SK65's lists are empty.
SENSORS = {'s66': (7, 6), 's65': (7, 6), 'cx65': (1, 8, 3), 'cx70': (1, 8, 3), 'm65': (1, 8, 3), 'sl65': (1, 8, 3),
           'c65': (5, 4), 'c6v': (5, 4), 'c72': (12, 13), 'c75': (12, 13, 1, 8, 3, 2), 'me75': (12, 13, 1, 8, 3, 2),
           'cf75': (12, 13, 1, 8, 3, 2), 'cx75': (9, 10, 11), 'm75': (9, 10, 11), 'sp65': (), 'sk65': ()}
# Whose tables come closest; after these any dump that has the phone's sensors.
LIKE = {'s66': ('s65',), 's65': ('s66',), 'c6v': ('s66',), 'c65': ('cx65', 'cx70'), 'c72': ('me75', 'c75'),
        'c75': ('cf75',), 'cf75': ('c75',), 'me75': ('c72',), 'cx75': ('m75',), 'm75': ('cx75',)}
# The stocks that also set the sensor's clock.
NEWER = ('c72', 'c75', 'me75', 'cf75', 'cx75', 'm75')
# The sensor clock's divider, less one, for the number the start functions name (CX75 A0ABED28).
CLOCKS = (1, 2, 4, 4, 5, 6, 8, 9)
# The modes (bit numbers) before which the stock writes the white balance again, except to sensors 6 and 7.
AGAIN = {False: 0xBF, True: 0x87}

SIZES = {1: (640, 480), 2: (640, 480), 3: (640, 480), 4: (352, 288), 5: (352, 288), 6: (1280, 960), 7: (1280, 1024),
         8: (640, 480), 9: (1280, 1024), 10: (1280, 1024), 11: (1280, 1024), 12: (640, 480), 13: (640, 480)}
# The record of sensor 7 says 1280x1024, but the only phones with it (S66 A16333B4, A1633404) take 1280x960.
STILLS = SIZES | {7: (1280, 960)}

# Where the tables are: by distance from the sensor's record, {name: (distance, bytes)}, or by a list of
# {pointer, bytes} pairs in the stock's initialised data, found by the pairs' lengths. The first layout whose
# tables have the hash is the phone's.
FIXED = {
    1: ({'preview': (-0xC0, 8), 'still': (-0xB8, 8), 'video': (-0xB0, 8), 'init': (-0xA8, 0x5A),
         'indoor': (-0x4E, 20), 'outdoor': (-0x3A, 20), 'auto': (-0x26, 20), 'flash': (-0x12, 16)},),
    2: ({'patch': (-0xD5C, 0xC1C), 'start': (-0x140, 0x18), 'indoor': (-0x128, 18), 'indoor2': (-0x116, 18),
         'outdoor': (-0x104, 18), 'outdoor2': (-0xF2, 18), 'auto': (-0xE0, 18), 'auto2': (-0xCE, 18),
         'still': (-0xBC, 18)},),
    3: ({'indoor': (-0x128, 4), 'outdoor': (-0x124, 4), 'auto': (-0x120, 4), 'flash': (-0x11C, 6),
         'init': (-0x101, 0xFE), 'preview': (0x34, 10), 'still': (0x3E, 32), 'video': (0x5E, 10), 'normal': (0x68, 24),
         'slow': (0x80, 24)},),
    4: ({'still': (-0x278, 8), 'init': (-0x25A, 0x168), 'preview': (-0xF2, 16), 'preview2': (-0xE2, 20),
         'still2': (-0xCE, 48), 'indoor': (-0x9E, 36), 'outdoor': (-0x7A, 36), 'auto': (-0x56, 36),
         'flash': (-0x32, 48)},
        {'still': (-0x274, 8), 'init': (-0x256, 0x168), 'preview': (-0xEE, 12), 'preview2': (-0xE2, 20),
         'still2': (-0xCE, 48), 'indoor': (-0x9E, 36), 'outdoor': (-0x7A, 36), 'auto': (-0x56, 36),
         'flash': (-0x32, 48)}),
    5: ({'flash': (-0x4C, 2), 'indoor': (-0x4A, 4), 'outdoor': (-0x46, 4), 'auto': (-0x42, 4), 'init': (-0x25, 10),
         'preview': (-0x1B, 10), 'still': (-0x11, 14)},),
    8: ({'reset': (-0x16C, 6), 'preview': (-0x166, 6), 'night': (-0x160, 6), 'still': (-0x15A, 6),
         'video': (-0x154, 6), 'init': (-0x139, 0xB6), 'indoor': (-0x83, 26), 'outdoor': (-0x69, 26),
         'auto': (-0x4F, 26), 'still2': (-0x35, 26), 'still3': (-0x1B, 26)},),
    11: ({'reset': (-0x160, 2), 'init': (-0x15E, 0xD6), 'indoor': (-0x88, 14), 'outdoor': (-0x7A, 14), 'auto': (-0x6C, 14),
          'flash': (-0x5E, 10), 'still': (-0x54, 16), 'lit': (-0x44, 32),
          'after': (-0x24, 12), 'after2': (-0x18, 24)},),
    12: ({'init': (-0xF9, 0x6E), 'indoor': (-0x8B, 30), 'outdoor': (-0x6D, 30), 'auto': (-0x4F, 30),
          'preview': (-0x31, 10), 'still': (-0x27, 28), 'video': (-0xB, 10)},),
}
_SMALL = ('b50', 'b100', 'b83', 'b67', 'b42', 'b33', 'b17', 'b0', 'indoor', 'outdoor', 'auto', 'hz50', 'hz60')


def _micron(small, init, rest, still):
    """Sensor 10's tables: thirteen of one entry, the start, and the modes' after it."""
    names = {'init': (small + 0x4A, init), **{name: (small + 4 * i, 4) for i, name in enumerate(_SMALL)}}
    names |= {'common': (small + 0x34, 4), 'window': (rest, 16), 'start': (rest + 16, 12), 'video': (rest + 28, 12),
              'dark': (rest + 40, 12), 'still': (rest + 84, 12), 'still2': (rest + 96, 12), 'flash': (rest + 108, still)}
    return names


FIXED[10] = (_micron(-0x310, 0x1BC, -0x10A, 0x9C), _micron(-0x304, 0x1B4, -0x106, 0x98))
LISTS = {
    6: (0x74, 0x70, 0x70, 8, 8, 8, 8, 8, 8, 0x2C, 0x10, 0x40C, 4, 4, 0x10, 0x10, 0x20, 0x20, 4, 4, 4, 4, 4, 4, 4, 0xC,
        0x28, 0x28, 0x28, 0x88, 0x158, 4, 0xC),
    7: (0xC4, 6, 6, 6, 6, 6, 6, 6, 6, 0x16, 0x16, 0x1E, 6, 6, 6, 2, 0xA, 4, 0x18, 0x18, 0x18, 0x18, 0x24),
    9: (0x10C, 6, 6, 6, 6, 6, 6, 6, 6, 8, 8, 0xA, 4, 4, 2, 0x32, 2, 0x44, 0x44, 0x26, 0x26, 0x4E),
    13: (0xD4, 14, 14, 14, 14, 14, 14, 14, 14, 6, 6, 10, 6, 6, 6, 14, 2, 0x6A, 0x6A, 0x78),
}
# Sensor 6's tables for the later chip, by the numbers of those they replace; 'x' is one of its own.
LATER = {'0': (-0x566, 0x8C), '1': (-0x4DA, 0x70), '2': (-0x46A, 0x70), '9': (-0x3FA, 0x3C), '10': (-0x3BE, 0x14),
         'x': (-0x3AA, 0x198), '14': (-0x212, 0x14), '15': (-0x1FE, 0x14), '29': (-0x1EA, 0x8C), '30': (-0x15E, 0x15C)}

# SHA-256 over the tables of a sensor in the order above, each with its length before it (LE16).
HASHES = {
    1: ('55de00dc521cb7cd3c3467f375cf87996cbecc87dd971664fa74daab631f76f6',),
    2: ('cbf0815f44b5d094a13ff591558e0a82645964c2bfffc8dca657f7e539f15e36',),
    3: ('2aa44724f402d2fbe14b5ffeb69e3cc47a11219f2d1007efb05d5b53e6227014',),
    4: ('c28c056bdd42cfdbcd0e9fa92a43f717a34fb2842d792fcdf49863be7164a4ff',
        '948c05ec7abe24d8663e3fd11c97d026062847ec84c2c981992c35cbb88f71e7'),
    5: ('3e379259014e8a8ac01eb28f0823bbf9b51f6a0eead64029f2058fabfc0d2f72',),
    6: ('63389d01164361694ecbd0e49d6c6bf1ef5ea8d55069169e876e5f893e703e40',),
    7: ('a9bdf63fd1a78b7d0d2c90005019a819a26acc3d6e85ae47d5b6689253bfdf9c',),
    8: ('60066d9bf3c0f4a01ecc3ff713b63c46d447b2504452bf87002ef4a84fa1ced6',),
    9: ('0b3611762e2ab1444f0df4583916e1077b81d892bf047327d13d6040cf9cbe4b',),
    10: ('93188f6d710dbdd9966034003b83d27063aa74e73f9177483008601ebc966a74',
         '08c0b37a0d658e4d9b21a06082a6da8b8312f9245fc1bf2b66f0db63b7d02e2a',
         'e1c68dd324f832226fe4ef33cd4bf15f480cda914fa5a82eeb3921ae7cd60b0b'),
    11: ('4b96be2931f6b63b4a573e2828a707b6eacec45d562cdfed13faf6a05ae8e214',),
    12: ('7422619e72e09363cd6d91f89f9ce38d1e56820ed8d2335dce6cac417680b744',),
    13: ('55d5817a8edd1d53ee41875f6fa0c328c0c733cdc0da3fffdfa353bcaf45c3b9',),
}

OFF = '.i2c .reset ~1 .clock ~3 .supply'
OFF_SLOW = '.i2c .clock ~8 .reset ~3 .supply'
LATER_AU70 = '#4-4{{@{0}s}} #2-3{{@{0}}}'


def _levels(step, *values):
    """One script per brightness level, `step` with that level's values."""
    return [step.format(*(v if isinstance(v, tuple) else (v,))) for v in values]


def _dsp(*pairs):
    """The AU70's indirect writes: control, command, value."""
    return ' '.join(f'2221=0 2223={command:X} 2224={value:X}' for command, value in pairs)


def _au70():
    def t(n):
        return LATER_AU70.format(n)
    end = (0x7F, 0xFF)
    gains = _dsp((1, 0x1B), (2, 0x1B), (3, 0x1B), (4, 0x1B))
    after = ('2040=4 $1 2066=C 2067=2 2068=1 2069=40 206A=C 206B=2 2010=28 ' + gains + ' '
             + _dsp((9, 0xC), (8, 2), end) + ' $0')
    fast = _dsp((0xA, 0xFD), end) + ' +due'
    still = ('@13 full{{~54}} !full{{~28}} hz60{{C.AU70_METER(@8)}} !hz60{{C.AU70_METER(@7)}} ' + t(29)
             + ' hz60{{@8}} !hz60{{@7}} C.AU70_STILL dark{{' + _dsp((0xA, 0x78)) + '}} !dark{{'
             + _dsp((0xA, 0xF8)) + '}} ' + _dsp(end) + ' @16 @12 +still').replace('{{', '{').replace('}}', '}')
    # "full" is clear in the full-rate preview: the flags tell the preview the sensor is in.
    still = still.replace('full{~54} !full{~28}', 'half{~54} !half{~28}')
    return {
        'flags': ('still', 'half', 'dark', 'hz60', 'due'),
        'probe': 'expect(A,0,0,0) C.AU70_ID',
        'init': ('-still -half -dark -hz60 ' + gains + ' ' + _dsp((7, 1), (0xA, 0xFD)) + ' +due '
                 + _dsp((0xB, 0x40), (0x29, 6), (0x2A, 0xEA), end) + f' {t(0)} {t(1)} @3 {t(9)} '
                 + _dsp((9, 0xC), (8, 2), end) + f' $1 @25 $0 {t(10)} @11 @11 @11 @11 #4-4{{@xs}} @12'),
        'off': '~30 ' + OFF_SLOW,
        'light': ('due{-due dark{' + _dsp((0xA, 0x5D)) + '} !dark{' + _dsp((0xA, 0xDD)) + '} ' + _dsp(end) + '}'),
        'white': ('@28', '@26', '@27', ''),
        'bright': ('@24', '@23', '@22', '@21', '@20', '@19', '@18'),
        'flicker': ('-hz60 half{@5} !half{@3}', '+hz60 half{@6} !half{@4}'),
        'mode': (
            f'@13 ~54 {t(14)} still{{{after} @16 {fast} {t(1)} -still -half -dark}} '
            'half{C.AU70_DOUBLE ' + _dsp((0xA, 0xDD), end) + ' -half -dark} '
            'hz60{@4} !hz60{@3} @25 @16 @12',
            f'@13 ~28 {t(15)} hz60{{@6}} !hz60{{@5}} still{{{after} @16 {fast} {t(1)} -still +half}} '
            '!half{C.AU70_HALVE ' + _dsp((0xA, 0xDD), end) + ' +due} @32 @16 @12 +half -dark',
            f'@13 ~28 {t(15)} hz60{{@6}} !hz60{{@5}} still{{{after} @17 ' + _dsp((0xA, 0x7D), end)
            + f' +due {t(1)} -still +half}} !half{{C.AU70_HALVE ' + _dsp((0xA, 0x5D), end)
            + ' +due} @32 @17 @12 +half +dark',
            still, still, '',
            f'@13 ~54 {t(30)} {t(30)} ' + _dsp((0xA, 0xF8), end) + ' hz60{@8} !hz60{@7} @12 F1 +still', '@31')}


def _agilent():
    restart = '2=4 2?FFFF=0*17~4 2=1'
    preview = f'@preview {restart} @preview2 -run $0 $1 +run ~45'
    return {
        'flags': ('run',),
        'probe': 'expect(0,0,0,0)', 'init': f'speed(2) 4?FFFF=1*1~0 @init {restart} +run', 'off': OFF, 'light': '',
        'white': [f'run{{F1}} @{name}' for name in ('auto', 'indoor', 'outdoor', 'flash')],
        'bright': _levels('run{{F1}} 15E={:X}', 0x20, 0x2B, 0x36, 0x40, 0x55, 0x6A, 0x80),
        'mode': (preview, preview, preview, '', preview, preview,
                 f'@still {restart} @still2 -run $0 +run ~45', preview)}


def _type2():
    start = '2=0 4?1=0*0~0 12={:X} 2=4 4?4=0*0~0 '
    bright = []
    for a, b, c in ((0x1C, 0x37, 0xB), (0x1E, 0x3C, 0xC), (0x21, 0x41, 0xD), (0x26, 0x4B, 0xF), (0x2B, 0x56, 0x11),
                    (0x2F, 0x5D, 0x12), (0x33, 0x65, 0x14)):
        bright.append(f'F1 1046={a:X} 190={a:X} 1A8={a:X} 1048={b:X} 192={b:X} 1AA={b:X} 104A={c:X} 194={c:X} '
                      f'1AC={c:X}')
    bright_scene = (start.format(0x9B) + '-dark 112=7A80 140=0 15E=0 15A=1A0A 2=1 140=17 15E=40 $2 $1')
    return {
        'flags': ('dark',),
        'probe': 'expect(0,7F8,60,60,1)',
        'init': ('speed(2) 4?FFFF=1*0~0 2=0 4?1=0*0~0 #0-62{@patch} @start 8=3636 12=9B 10=0 2=4 4?4=0*0~0 100=280 '
                 '102=1E0 104=280 106=1E0 112=7A80 140=0 15E=0 17C=10E 17E=112 15A=1A0A 14A=9 14C=1 14E=9 826=3C '
                 '108C=80 2=1 140=17 15E=40'),
        'off': OFF, 'light': '', 'white': ('F1',) * 4, 'bright': bright,
        'aux': ((0, [f'@{n}:1028 @{n}:270' for n in ('auto', 'indoor', 'outdoor')]),
                (0, [f'@{n}2:270' for n in ('auto', 'indoor', 'outdoor')])),
        'mode': (bright_scene, bright_scene,
                 start.format(0x4E) + '+dark 112=7680 140=0 15E=0 15A=3415 250=DAC 252=CD 254=BB8 256=E6 258=0 25A=100 '
                 '$3 282=32 284=AA 286=24 288=32 28A=AA 28C=24 28E=32 290=AA 292=24 2=1 140=1F 15E=40 $1',
                 '', '', '',
                 start.format(0x96) + '2=1 112=7680 140=0 819=45 1062=80 1064=A0 1066=70 1068=80 80F=0 810=0 811=0 '
                 '812=0 813=12 814=2 @still:1028 @still:270 103A=1FC 103C=1FC 103E=1FC F1', '112=7680')}


def _s5x437():
    restore = 'EC=0 30=0 7E=84 D=11 A2<s0 A4<s1 A5<s2 70=0 EC=1 51=48 52=48 53=8 54=8 EC=0 $2'
    after, leave = f'still{{{restore} -still}}', 'slow{@normal -slow}'
    gains = 'EC=2 s0<1E EC=0 s1<23 s2<24'
    bright, dark = f'@preview {after} {leave}', f'@preview {after} !slow{{@slow +slow}}'
    return {
        'flags': ('slow', 'still'),
        'probe': 'expect(2F,0,0,0)', 'init': f'@init {gains}', 'off': 'EC=0 71=AA ' + OFF_SLOW, 'light': '',
        'white': [f'F1 @{name}' for name in ('auto', 'indoor', 'outdoor', 'flash')],
        'bright': _levels('F1 EC=0 76={:X} 77={:X}', (0x48, 0x48), (0x60, 0x50), (0x78, 0x68), (0x90, 0x70),
                          (0xA8, 0x78), (0xC0, 0x80), (0xD8, 0xA0)),
        'aux': ((1, _levels('77={:X}', 0x48, 0x50, 0x68, 0x70, 0x78, 0x80, 0xA0)),
                (1, _levels('77={:X}', 0x38, 0x40, 0x58, 0x60, 0x68, 0x70, 0x90))),
        'mode': (bright, bright, dark, bright, bright, dark,
                 f'{gains} EC=0 A2=1 30=5 $3 @still {leave} ~20 +still', f'{after} @video {leave}')}


def _vga3c():
    leave = 'slow{2F=10 3A=F 2=0 ~30 2=40 1B=23 ~15 3A=CF 2F=0 -slow}'
    bright, dark = f'@preview {leave}', '@preview !slow{2F=10 2=C0 ~15 1B=43 2F=0 ~30 +slow}'
    return {
        'flags': ('slow',),
        'probe': 'expect(1,F,0,0)', 'init': 'speed(2) @init', 'off': OFF, 'light': '',
        'white': [f'F1 @{name}' for name in ('auto', 'indoor', 'outdoor', 'flash')],
        'bright': _levels('F1 9={:X} 50={:X}', (0xE, 9), (0x20, 0x16), (0x32, 0x1F), (0x4C, 0x27), (0x65, 0x2E),
                          (0x7E, 0x33), (0x97, 0x36)),
        'mode': (bright, bright, dark, bright, bright, dark, f'@still F1 6=D {leave}', '@video')}


def _m64286():
    stop = '87&40==40{80=31 81=FF 82=0 F4}'
    after = ('F1 ~3 full{6=4 50=6 80=31 34=0} !full{6=5 50=3 80=33 34=1} B0=3 6=0 F1 ~3 F1 ~3 90=1 -still')
    bright = f'!still{{@preview {stop}}} still{{{after}}}'
    dark = f'!still{{@night 87&40==0{{80=33 81=D0 82=1 F4}}}} still{{{after}}}'
    return {
        'flags': ('still', 'full'),
        'probe': 'expect3(F0,32,36,32)', 'init': 'speed(2) @reset ~1 @init', 'off': '.i2c .clock ~1 .reset ~3 .supply',
        'light': '', 'white': ('F1 @auto', 'F1 @indoor', 'F1 @outdoor', 'F1'),
        'bright': _levels('F1 83={:X}', 0x8F, 0x8D, 0x8C, 0x8B, 0x8A, 0x89, 0x87),
        'mode': (bright, bright, dark, bright, bright, dark,
                 '-full 87&40==0{+full} F1 50=6 @still F1 @still2 F1 @still3 +still', '-still @video')}


def _micron_recipe():
    chip = '2CE=1E9B 2D0=168D 2D1=4D'
    window, after = 'still{+again} video{+again}', 'F3'
    still = f'dark{{@still2}} !dark{{@still}} first{{{after} -first}}'
    return {
        'flags': ('still', 'video', 'dark', 'first', 'previewed', 'light', 'again'),
        'probe': 'expect(0,0,0,0) expect(0,0,0,0,1) expect(FF,FFFF,1419,143A,2) 13A?0=0*1~0 13A?0=0*1~0',
        'init': ('clock(0) ~20 @init #1419-1419{34=C001 3=3C0 ' + chip + '} #1429-1429{34=C019 ' + chip + '} @start '
                 '@window @b50 @auto @common +first +light -dark -previewed'),
        'off': '~20 ' + OFF_SLOW, 'light': '', 'white': ('@auto', '@indoor', '@outdoor', ''),
        'bright': ('@b0', '@b17', '@b33', '@b50', '@b67', '@b83', '@b100'), 'flicker': ('@hz50 +previewed', '@hz60 -previewed'),
        'mode': (f'{window} again{{@init @start @common -still -video}} !again{{2D2=0 2CC=4 2CB=1}} -again @hz50 -dark '
                 '+previewed', '@hz50 +dark', '@hz50 +dark', still, still, '', '+still @flash F2',
                 'previewed{@hz50} +video light{@video} !light{@dark}')}


def _type11():
    leave = 'slow{1D=0 58=40 5B=D7 -slow}'
    after = 'still{F1 @after} lit{F1 @after2}'
    return {
        'flags': ('slow', 'still', 'lit'),
        'probe': 'expect(1,F,3,3)', 'init': 'speed(2) clock(7) ~10 @reset ~10 @init', 'off': OFF, 'light': '',
        'white': [f'F1 @{name}' for name in ('auto', 'indoor', 'outdoor', 'flash')],
        'bright': _levels('F1 49={:X}', 1, 7, 0xF, 0x19, 0x2B, 0x3D, 0x4F),
        'mode': (f'{after} {leave}', f'{after} {leave}', f'{after} !slow{{1D=1 58=50 5B=DF +slow}}',
                 *('@still +still -lit',) * 3, f'@lit {leave} +lit -still', '')}


def _po2030(phone):
    preview = '@preview $2 F1'
    return {
        'flags': (),
        'probe': '1D=0 expect(1,0,0,0) expect(0,FF,20,20) expect(1,FF,30,30) expect(2,FF,3,3)',
        'init': 'speed(1) ' + {'c72': '@init 1E=CA', 'cf75': '1E=A @init'}.get(phone, '@init'), 'off': OFF, 'light': '',
        'white': ('F1 @auto', 'F1 @indoor', 'F1 @outdoor', 'F1'),
        'bright': _levels('F1 80={:X}', 0xE0, 0xC0, 0xA5, 0x90, 0x10, 0x30, 0x50),
        'aux': ((0, ('@auto', '@indoor', '@outdoor')),),
        'mode': (preview, preview, '', preview, preview, '', '8D=0 F1 @still F1', '@video')}


def _ov9640():
    on = '13&FF|5'
    still = 'C.OV9640_STILL half{@21} !half{@20}'
    return {
        'flags': ('half', 'hz50'),
        'probe': 'expect(A,0,0,0) expect(A,FF,96,96) expect(B,0,0,0) expect(1C,0,0,0) expect(1D,0,0,0)',
        'init': '@0 @16 @12 @1 @11 @15 +hz50', 'off': '~20 ' + OFF_SLOW, 'light': '',
        'white': ('@11', '@9', '@10', ''), 'bright': ('@8', '@7', '@6', '@1', '@4', '@3', '@2'),
        'flicker': ('@12 +hz50', '@14 -hz50'),
        'mode': (f'{on} @12 @18 -half', f'{on} @12 @19 +half', f'{on} @12 @19 +half', still, still, '', 'F2 @22',
                 f'{on} hz50{{@13}} @17')}


def _ov9650():
    on = '13&FF|5 hz50{@12} !hz50{@13}'
    still = 'C.OV9650_METER half{@20} !half{@19} C.OV9650_STILL F2'
    return {
        'flags': ('half', 'hz50'),
        'probe': ('expect(A,0,0,0) expect(A,FF,96,96) expect(B,FF,51,52,1) expect(1C,FF,7F,7F) expect(1D,FF,A2,A2)'),
        'init': 'clock(5) ~20 @0 @15 @12 @1 @11 +hz50', 'off': '~20 ' + OFF_SLOW, 'light': '',
        'white': ('@11', '@9', '@10', ''), 'bright': ('@8', '@7', '@6', '@1', '@4', '@3', '@2'),
        'flicker': ('@12 +hz50', '@13 -hz50'),
        'mode': (f'{on} @17 -half', f'{on} @18 +half', f'{on} @18 +half', still, still, '', '@21 F2', f'{on} @16')}


def _ov7660(phone):
    on = '13&FF|5 hz50{@13} !hz50{@14}'
    bright, dark = f'{on} @17', f'{on} @18'
    return {
        'flags': ('hz50',),
        'probe': ('expect(A,0,0,0) expect(A,FF,76,76) expect(B,FF,60,60) expect(1C,FF,7F,7F) expect(1D,FF,A2,A2)'),
        'init': '@0 @15 @13 @1 @11 +hz50' + {'c72': ' 1E=31', 'cf75': ' 1E=1'}.get(phone, ''),
        'off': '~10 .i2c .reset ~3 .clock ~3 .supply', 'light': '',
        'white': ('F1 @11', 'F1 @9', 'F1 @10', 'F1 @12'),
        'bright': [f'F1 @{n}' for n in (8, 7, 6, 5, 4, 3, 2)], 'flicker': ('@13 +hz50', '@14 -hz50'),
        'mode': (bright, bright, dark, bright, bright, dark, '@19 F2', f'{on} @16')}


def _ham49002():
    preview = 'F1 @preview/F1 $1'
    return {
        'flags': (),
        'probe': 'expect(4,FF,13,13)', 'init': 'speed(0) 3C&FF!=1{3D=1 ~22} @init/~1 3D=0 ~106', 'off': OFF,
        'light': '', 'white': [f'F1 @{name}/F1' for name in ('auto', 'indoor', 'outdoor', 'flash')],
        'bright': _levels('F1 13={:X}', 8, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38),
        'mode': (preview, preview, preview, preview, '', '',
                 'F1 @still/F1 F2', '')}


def recipe(sensor, phone):
    """What the phone's stock does with the sensor, as text for _Compiler."""
    if (sensor, phone) == (12, 'cf75'):
        # Its stock sets the picture's direction again before each step.
        steps = _po2030(phone)
        return steps | {name: tuple('1E=A ' + step for step in steps[name]) for name in ('white', 'bright', 'mode')}
    return {1: _vga3c, 2: _type2, 3: _s5x437, 4: _agilent, 5: _ham49002, 6: _au70, 7: _ov9640, 8: _m64286,
            9: _ov9650, 10: _micron_recipe, 11: _type11, 12: lambda: _po2030(phone),
            13: lambda: _ov7660(phone)}[sensor]()


KINDS = {2: 'ADCM1700', 4: 'ADCM1700', 6: 'A16D8', 10: 'MICRON'}

_TOKEN = re.compile(r'[^\s{}]+\{|\}|[^\s{}]+')
_STEPS = [(kind, re.compile(pattern + r'\Z')) for kind, pattern in (
    ('table', r'@(\w+)(?::([0-9A-F]+)|/(\S+))?'), ('sleep', r'~(\d+)'), ('frame', r'F(\d+)'),
    ('wait', r'([0-9A-F]+)\?([0-9A-F]+)=([0-9A-F]+)\*(\d+)~(\d+)'), ('change', r'([0-9A-F]+)&([0-9A-F]+)\|([0-9A-F]+)'),
    ('write', r'([0-9A-F]+)=([0-9A-F]+)'), ('save', r's(\d)<([0-9A-F]+)'), ('restore', r'([0-9A-F]+)<s(\d)'),
    ('set', r'\+(\w+)'), ('clear', r'-(\w+)'), ('select', r'\$(\d)'), ('code', r'C\.(\w+)(?:\(@(\w+)\))?'),
    ('power', r'\.(\w+)'), ('speed', r'speed\((\d)\)'), ('clock', r'clock\((\d)\)'),
    ('expect', r'expect\(([0-9A-F,]+)\)'), ('expect3', r'expect3\(([0-9A-F,]+)\)'),
    ('id', r'#([0-9A-F]+)-([0-9A-F]+)\{'), ('reg', r'([0-9A-F]+)&([0-9A-F]+)([!=])=([0-9A-F]+)\{'),
    ('flag', r'(!?)(\w+)\{'))]


class _Compiler:
    """The text of a recipe as steps. `tables` has the bytes of the sensor's own."""

    def __init__(self, sensor, phone, tables, flags):
        self.sensor, self.newer, self.tables, self.flags = sensor, phone in NEWER, tables, flags
        self.kind = KINDS.get(sensor, 'A8D8')
        self.entry = struct.Struct('<' + ACCESS[self.kind])

    def writes(self, pairs):
        out = b''
        for i in range(0, len(pairs), 255):
            part = pairs[i:i + 255]
            out += bytes([OP['WRITE'], len(part)]) + b''.join(self.entry.pack(*pair) for pair in part)
        return out

    def table(self, name, base, each):
        """A stock table as steps; `each` follows every entry. Some tables have entries that are not writes."""
        data = self.tables[name]
        if base:
            values = struct.unpack(f'<{len(data) // 2}H', data)
            return [('write', (int(base, 16) + 2 * i, value)) for i, value in enumerate(values)]
        if self.kind == 'A8D8':
            entries = list(zip(data[::2], data[1::2]))
        else:
            words = struct.unpack(f'<{len(data) // 2}H', data)
            entries = list(zip(words[::2], words[1::2]))
        steps, i = [], 0
        while i < len(entries):
            reg, value = entries[i]
            if self.sensor in (9, 13) and reg == 0xFF or self.sensor == 10 and reg == 0xFFFF:
                steps.append(('raw', bytes([OP['SLEEP'], value])))
            elif self.sensor == 10 and reg == 0xFF:
                i += 1
                bits, on = entries[i]
                steps.append(('raw', struct.pack('<BHHH', OP['CHANGE'], value, 0xFFFF if on else ~bits & 0xFFFF,
                                                 bits if on else 0)))
            else:
                steps.append(('write', (reg, value & 0xFF if self.kind == 'A16D8' else value)))
            if each:
                steps.append(('raw', self.compile(each)))
            i += 1
        return steps

    def step(self, token):
        kind, m = next(((k, m) for k, p in _STEPS if (m := p.match(token))), (None, None))
        if kind is None:
            raise ValueError(f'not a step: {token}')
        a = m.groups()

        def h(*texts):
            return [int(x, 16) for x in texts]
        if kind == 'table':
            return self.table(*a)
        if kind == 'write':
            return [('write', tuple(h(*a)))]
        if kind == 'code':
            argument = 0
            if a[1]:
                period = self.tables[a[1]]
                argument = period[2] | period[6] << 8
            raw = struct.pack('<BBH', OP['CODE'], CODES.index(a[0]), argument)
        elif kind in ('speed', 'clock'):
            if kind == 'clock' and not self.newer:
                raise ValueError('only the newer stocks set the sensor clock')
            raw = bytes([OP[kind.upper()], int(a[0]) if kind == 'speed' else CLOCKS[int(a[0])]])
        elif kind == 'expect':
            values = h(*a[0].split(','))
            raw = struct.pack('<BHHHHB', OP['EXPECT'], *(values + [0])[:5])
        elif kind == 'expect3':
            raw = struct.pack('<BHBBB', OP['EXPECT3'], *h(*a[0].split(',')))
        else:
            raw = {
                'sleep': lambda: bytes([OP['SLEEP'], int(a[0])]),
                'frame': lambda: bytes([OP['FRAME'], int(a[0])]),
                'wait': lambda: struct.pack('<BHHHBB', OP['WAIT'], *h(*a[:3]), int(a[3]), int(a[4])),
                'change': lambda: struct.pack('<BHHH', OP['CHANGE'], *h(*a)),
                'save': lambda: struct.pack('<BBH', OP['SAVE'], int(a[0]), int(a[1], 16)),
                'restore': lambda: struct.pack('<BBH', OP['RESTORE'], int(a[1]), int(a[0], 16)),
                'set': lambda: bytes([OP['SET'], self.flags.index(a[0])]),
                'clear': lambda: bytes([OP['CLEAR'], self.flags.index(a[0])]),
                'select': lambda: bytes([OP['SELECT'], int(a[0])]),
                'power': lambda: bytes([OP['POWER'], POWER.index(a[0])]),
                'flag': lambda: bytes([OP['UNLESS' if a[0] else 'IF'], self.flags.index(a[1])]),
                'id': lambda: struct.pack('<BHH', OP['IFID'], *h(*a)),
                'reg': lambda: struct.pack('<BHHH', OP['UNLESSREG' if a[2] == '!' else 'IFREG'], *h(a[0], a[1], a[3])),
            }[kind]()
        return [('raw', raw)]

    def block(self, tokens):
        """The steps up to the end or the block's closing brace."""
        steps = []
        for token in tokens:
            if token == '}':
                break
            steps += self.step(token)
            if token.endswith('{'):
                inner = self.block(tokens)
                steps[-1] = ('raw', steps[-1][1] + struct.pack('<H', len(inner)) + inner)
        out, pairs = b'', []
        for kind, value in [*steps, ('raw', b'')]:
            if kind == 'write':
                pairs.append(value)
                continue
            out += self.writes(pairs) + value
            pairs = []
        return out

    def compile(self, text):
        return self.block(iter(_TOKEN.findall(text)))


def records(data):
    """{sensor: (offset, bus address, input configuration)} of the stock's sensor records: number, size, address,
    then code pointers from +0x10."""
    found = {}
    for size in sorted(set(SIZES.values())):
        shape = struct.pack('<HH', *size)
        at = data.find(shape)
        while at >= 0:
            start = at - 2
            if start >= 0 and start % 4 == 0 and start + 0x34 <= len(data):
                sensor, _, _, _, bus, _, config, other = struct.unpack_from('<BBHHBBII', data, start)
                code = struct.unpack_from('<9I', data, start + 0x10)
                if SIZES.get(sensor) == size and not other and all(BASE <= p < BASE + len(data) for p in code):
                    if sensor in found:
                        raise ValueError(f'two records of sensor {sensor}')
                    found[sensor] = start, bus, config & 0xFF
            at = data.find(shape, at + 1)
    return found


def initialised(data):
    """(offset, RAM address, size) of the data the stock copies to RAM at start: a {source, start, end} triple."""
    for at in range(0, len(data) - 12, 4):
        source, start, end = struct.unpack_from('<3I', data, at)
        if (BASE + 0x80000 <= source < BASE + 0x100000 and not source & 3 and 0xA8000000 <= start < end < 0xA9000000
                and not start & 0xFFF and 0x4000 < end - start < 0x80000):
            return source - BASE, start, end - start
    raise ValueError('no copy of initialised data')


def _digest(tables):
    digest = hashlib.sha256()
    for table in tables:
        digest.update(struct.pack('<H', len(table)) + table)
    return digest.hexdigest()


def _listed(data, sensor, record, area):
    lengths = LISTS[sensor]
    source, _, size = area
    first = struct.pack('<H', lengths[0])
    at = data.find(first, source + 4, source + size)
    while at >= 0:
        base = at - 4
        if base % 4 == 0 and all(struct.unpack_from('<H', data, base + 8 * i + 4)[0] == n
                                 for i, n in enumerate(lengths) if base + 8 * i + 6 <= len(data)):
            break
        at = data.find(first, at + 1, source + size)
    else:
        return
    tables = {}
    for i, length in enumerate(lengths):
        start = struct.unpack_from('<I', data, base + 8 * i)[0] - BASE
        tables[str(i)] = data[start:start + length] if 0 <= start else b''
    if sensor == 6:
        tables |= {name + 's': data[record + at:record + at + n] for name, (at, n) in LATER.items()}
    yield tables


def tables_of(data, sensor, found, area):
    """The sensor's tables by name; ValueError unless they are ones that HASHES knows."""
    record = found[sensor][0]
    if sensor in LISTS:
        choices = list(_listed(data, sensor, record, area))
    else:
        choices = [{name: data[record + at:record + at + size] for name, (at, size) in layout.items()}
                   for layout in FIXED[sensor]]
    seen = [_digest(tables.values()) for tables in choices]
    for tables, digest in zip(choices, seen):
        if digest in HASHES[sensor]:
            return tables
    raise ValueError(f'unknown tables of camera sensor {sensor}: {" ".join(seen) or "not found"}')


def lists(data, found, area):
    """Every run of pointers to sensor records in the initialised data: {RAM address: sensors}. The stock's lists
    follow each other without a gap, so one run holds several."""
    source, start, size = area
    names = {BASE + at: sensor for sensor, (at, _, _) in found.items()}
    out, run = {}, []
    for at in range(source, source + size, 4):
        sensor = names.get(struct.unpack_from('<I', data, at)[0])
        if sensor:
            run.append(sensor)
        elif run:
            out[start + at - source - 4 * len(run)] = tuple(run)
            run = []
    return out


def reapplied(data):
    """The modes before which the stock writes the white balance again, from the switch of its mode wrapper."""
    # cmp r0, #6; cmpne r0, #7; beq; cmp r4, #7; addls pc, pc, r4, lsl #2; b; then a branch for each mode
    shape = re.compile(rb'\x06\x00\x50\xe3\x07\x00\x50\x13...\x0a\x07\x00\x54\xe3\x04\xf1\x8f\x90...\xea', re.S)
    for m in shape.finditer(data):
        words = struct.unpack_from('<9I', data, m.end() - 4)
        targets = [(i * 4 + ((w & 0xFFFFFF) << 2)) & 0x3FFFFFF for i, w in enumerate(words)]
        if m.start() % 4 == 0 and all(w >> 24 == 0xEA for w in words):
            return sum(1 << mode for mode, target in enumerate(targets[1:]) if target != targets[0] and mode != 6)
    raise ValueError('no mode wrapper')


def compiled(sensor, phone, record, tables):
    """The phone's sensor as scripts."""
    text = recipe(sensor, phone)
    compiler = _Compiler(sensor, phone, tables, text['flags'])
    out = {name: compiler.compile(text[name]) for name in ('probe', 'init', 'off', 'light')}
    out |= {name: tuple(map(compiler.compile, text.get(name, ()))) for name in ('mode', 'white', 'bright', 'flicker')}
    out['aux'] = tuple((prop, tuple(map(compiler.compile, scripts))) for prop, scripts in text.get('aux', ()))
    _, bus, config = record
    return dict(out, id=sensor, bus=bus, input=config, access=list(ACCESS).index(KINDS.get(sensor, 'A8D8')),
                again=0 if sensor in (6, 7) else AGAIN[phone in NEWER], size=STILLS[sensor])


def extract(phone, data, sensors=None):
    """The scripts of the phone's sensors, in the order it looks for them, from its own or another phone's dump."""
    sensors = SENSORS[phone] if sensors is None else sensors
    if not sensors:
        return []
    found = records(data)
    if missing := [s for s in sensors if s not in found]:
        raise ValueError(f'no record of camera sensor {", ".join(map(str, missing))}')
    area = initialised(data)
    return [compiled(s, phone, found[s], tables_of(data, s, found, area)) for s in sensors]


class Pool:
    """Everything the header holds, each script and each sensor once."""

    def __init__(self):
        self.code, self.at, self.select, self.sensors, self.phones = bytearray(1), {b'': 0}, [0], [], []

    def script(self, code):
        if code not in self.at:
            self.at[code] = len(self.code)
            self.code += code + bytes([OP['END']])
        return self.at[code]

    def selection(self, scripts):
        if not scripts:
            return 0
        row = [self.script(code) for code in scripts]
        for at in range(1, len(self.select) - len(row) + 1):
            if self.select[at:at + len(row)] == row:
                return at
        self.select += row
        return len(self.select) - len(row)

    def sensor(self, s):
        aux = (*s['aux'], (0, ()), (0, ()))[:2]
        row = (s['id'], s['bus'], s['access'], s['input'], s['again'], len(s['flicker']), *s['size'],
               *(self.script(s[name]) for name in ('probe', 'init', 'off', 'light')),
               tuple(map(self.script, s['mode'])), self.selection(s['white']), self.selection(s['bright']),
               self.selection(s['flicker']), tuple(self.selection(scripts) for _, scripts in aux),
               tuple(prop for prop, _ in aux))
        if row not in self.sensors:
            self.sensors.append(row)
        return self.sensors.index(row)

    def phone(self, name, sensors):
        self.phones.append((name, [self.sensor(s) for s in sensors]))

    def size(self):
        """Bytes in flash."""
        return len(self.code) + 2 * len(self.select) + 46 * len(self.sensors) + 15 * len(self.phones)

    def header(self):
        def rows(values, form, per):
            return ['\t' + ', '.join(form.format(v) for v in values[i:i + per]) + ','
                    for i in range(0, len(values), per)]

        def row(value):
            return '{' + ', '.join(map(row, value)) + '}' if isinstance(value, (tuple, list)) else str(value)
        phones = [f'\t{{"{name}", {int(name not in NEWER)}, {len(own)}, {row(own or [0])}}},' for name, own in self.phones]
        return '\n'.join([
            '/* Private build input generated by tools/re/stock_sgold_camera.py, which describes it. */',
            '#pragma once', '#include <siecamera_epson.h>',
            *(f'_Static_assert(SIECAMERA_{names[-1]} == {len(names) - 1}, "siecamera has other scripts");'
              for names in (OPS, CODES, tuple(ACCESS))),
            'struct fw89_sgold_phone {', '\tchar name[6];', '\tbool old_bus; /* struct siecamera_epson */',
            '\tuint8_t count, sensors[7];', '};',
            '#ifdef FW89_SGOLD_CAMERA_IMPLEMENTATION',
            'static const uint8_t fw89_sgold_camera_code[] = {', *rows(self.code, '{}', 24), '};',
            'static const uint16_t fw89_sgold_camera_select[] = {', *rows(self.select, '{}', 16), '};',
            'static const struct siecamera_script_sensor fw89_sgold_camera_sensors[] = {',
            *(f'\t{row(s)},' for s in self.sensors), '};' if self.sensors else '\t{0},\n};',
            'static const struct fw89_sgold_phone fw89_sgold_camera_phones[] = {', *phones, '};',
            '#endif', ''])


def build(paths, log, vendor=False):
    """The pool of all phones from {phone: dump}, and {phone: whose dump it is from, or None}."""
    own, pool, source = {}, Pool(), {}

    def data_of(phone):
        if phone not in own:
            data = Path(paths[phone]).read_bytes()
            found = records(data)
            area = initialised(data) if found else None
            own[phone] = data, found, area
        return own[phone]
    if vendor:
        models, tables = json.loads(stock.vendor('sgold-camera.json'))
    for phone, sensors in SENSORS.items():
        result = []
        if vendor and sensors and phone not in paths:
            for sensor, bus, config, digest in models[phone]:
                raw = {name: bytes.fromhex(value) for name, value in tables[digest].items()}
                if digest not in HASHES[sensor] or _digest(raw.values()) != digest:
                    raise ValueError(f'{phone}: invalid vendor camera tables')
                result.append(compiled(sensor, phone, (0, bus, config), raw))
            source[phone] = phone
            pool.phone(phone, result)
            continue
        for other in dict.fromkeys((phone, *LIKE.get(phone, ()), *paths)) if sensors else ():
            if other not in paths:
                continue
            try:
                data, found, area = data_of(other)
                if set(sensors) <= set(found):
                    result = [compiled(s, phone, found[s], tables_of(data, s, found, area)) for s in sensors]
                    source[phone] = other
                    break
            except (OSError, ValueError) as exc:
                log(f'WARNING: the {other.upper()} dump has no camera data for the {phone.upper()}: {exc}')
        if sensors:
            source.setdefault(phone, None)
        pool.phone(phone, result)
    return pool, source


def warning(source):
    """What to tell the builder about phones without a dump of their own, or None."""
    others = [f'{phone.upper()} (from the {whose.upper()})' for phone, whose in source.items() if whose not in (phone, None)]
    none = [phone.upper() for phone, whose in source.items() if whose is None]
    parts = []
    if others:
        parts.append('the cameras of these phones use tables from another phone\'s stock: ' + ', '.join(others))
    if none:
        parts.append('no camera on these phones, no stock has their sensors: ' + ', '.join(none))
    if not parts:
        return None
    return ('WARNING: ' + '; '.join(parts) + '. Set FW89_FULLFLASH_<PHONE> to a stock backup of each, or '
            'FW89_SGOLD_DUMPS to a directory with them (doc/hw/sgold-camera-sensors.md)')


def generate(phones, gen, log=print):
    """Write gen/fw89_sgold_camera.h, for all SGOLD phones since they share an image; {phone: whose dump}."""
    if not set(phones) & set(SENSORS):
        return {}
    pool, source = build(routes.dumps(), log, vendor=True)
    text, target = pool.header(), Path(gen) / 'fw89_sgold_camera.h'
    if not target.exists() or target.read_text() != text:
        target.parent.mkdir(parents=True, exist_ok=True)
        handle, name = tempfile.mkstemp(dir=target.parent)
        with os.fdopen(handle, 'w') as f:
            f.write(text)
        os.replace(name, target)
    if message := warning(source):
        log(message)
    return source


def check(phone, data):
    """What a dump of the phone holds, compared with the lists and hashes above; ValueError when it differs."""
    found = records(data)
    sensors = SENSORS[phone]
    if not found:
        if sensors:
            raise ValueError('no sensor records')
        return 'no camera'
    area = initialised(data)
    known = lists(data, found, area)
    if sensors and not any(sensors == run[i:i + len(sensors)] for run in known.values() for i in range(len(run))):
        raise ValueError(f'no list of sensors {sensors}, but {sorted(set(known.values()))}')
    if sensors and reapplied(data) != AGAIN[phone in NEWER]:
        raise ValueError(f'the white balance is written again before modes {reapplied(data):#x}')
    for sensor in found:
        extract(phone, data, (sensor,))
    return f'looks for {sensors or "none"}, tables of {len(found)} sensors as known'


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', required=True)
    parser.parse_args()
    paths, unlike = routes.dumps(), {}
    for phone, path in paths.items():
        try:
            print(f'{phone:5}', check(phone, Path(path).read_bytes()))
        except (OSError, ValueError) as exc:
            unlike[phone] = exc
    pool, source = build(paths, print)
    failed = False
    for phone, exc in unlike.items():
        whose = source.get(phone)
        failed |= whose in (None, phone)
        print(f'{phone:5}', f'another version, uses the {whose.upper()}\'s tables:' if whose not in (None, phone)
              else 'FAILED:', exc)
    print(f'{len(pool.code)} bytes of scripts, {pool.size()} bytes in all, {len(pool.sensors)} sensors')
    print(warning(source) or 'every phone with a camera has its own dump')
    if failed or not paths:
        sys.exit(1 if failed else 'no dump: set FW89_FULLFLASH_<PHONE> or FW89_SGOLD_DUMPS')


if __name__ == '__main__':
    main()
