#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare S68v52's GMSK ramps, channel table and gain updates with FW89 (board-s68.md).

Run after configuring test/host in build/host. Needs optional Unicorn on the host.
Only the supplied v52 flash is read. Nothing from the flash is written to disk.
"""
import ctypes
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import eeprom  # noqa: E402

BASE = 0xA0000000
RAM = 0xA8E20000
SLOTS = RAM + 0x5000
STOP = RAM + 0x6000
POINTERS = {1: 0x3488, 2: 0x348C, 3: 0x3490, 5: 0x3480, 6: 0x3484, 7: 0x34B4}


def production(folder):
    """Link only the pure RF and ramp functions, with the generated S68 descriptor."""
    gen = ROOT / 'build/host/platform/gen-s68'
    gsm = ROOT / 'third_party/siegsm'
    l1 = gsm / 'platform/gsm-l1'
    lib = folder / 'compare.so'
    subprocess.run(['cc', '-std=c17', '-O2', '-shared', '-fPIC', '-ffunction-sections',
                    '-fvisibility=hidden', '-Wl,--gc-sections', '-Wl,-z,defs', '-I', gen,
                    '-Ihal/include', '-Iplatform/include', '-I', gsm / 'include',
                    '-I', l1, '-I', l1 / 'sgold2', gen / 'board.c', 'hal/src/rf/rf.c', 'hal/src/rf/rf_bright.c',
                    'hal/src/rf/rf_channels.c', l1 / 'l1_txpwr.c', l1 / 'l1_agc_bands.c',
                    l1 / 'sgold2/l1_txpwr_cal.c', l1 / 'sgold2/l1_agc_cal.c', 'tools/re/s68_radio.c',
                    '-o', lib], cwd=ROOT, check=True)
    return ctypes.CDLL(str(lib))


def check_gain(cpu, data, blocks, fw):
    """Use the first correction point of each band, without interpolation."""
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
                                   UC_ARM_REG_PC, UC_ARM_REG_SP, UC_ARM_REG_LR)

    page = 0xA0BC3000
    cpu.mem_map(page, 4096)
    cpu.mem_write(page, data[page - BASE:page - BASE + 4096])
    cpu.mem_map(0xA8E4B000, 4096)
    cpu.mem_write(0xA8E4B9A2, struct.pack('<HH', 45, 225))
    count = 0
    for row in range(11):
        fw.temperature(2525 + 100 * row)
        corr = struct.unpack_from('<46b', blocks[58], 12 + 64 * row)
        cpu.mem_write(0xA8E4B9B8, struct.pack('<46h', *(16 * i + v for i, v in enumerate(corr))))
        for band in range(3):
            offset = 24 + 8 * band
            cpu.mem_write(0xA8E4BA84 + 8 * band, blocks[55][offset:offset + 8])
            high, = struct.unpack_from('<h', blocks[55], offset + 2)
            for r, addr in enumerate((0xA8E4B9B0, 0xA8E4B9A8)):
                threshold, = struct.unpack_from('<h', blocks[285], 16 + 4 * band + 2 * r)
                cpu.mem_write(addr + band * 2, struct.pack('<h', 8 * (threshold - high)))
                correction, = struct.unpack_from('<h', blocks[56], 24 + band * 156 + r * 52 + 28)
                cpu.mem_write(0xA8E4BAB0 + 4 * r, struct.pack('<I', RAM + r))
                cpu.mem_write(RAM + r, struct.pack('<b', correction))
            for mode in (0, 3):
                cpu.mem_write(SLOTS, struct.pack('<I', mode))
                for step in range(46):
                    for flags in (0, 128, 0x8100, 0x7F80):
                        state = step | flags
                        for delta in (-225, -24, -23, -18, -17, 0, 17, 18, 23, 24, 225):
                            level = 225 + delta
                            cpu.mem_write(0xA8E4BB1E, struct.pack('<H', state))
                            cpu.reg_write(UC_ARM_REG_SP, SLOTS)
                            cpu.reg_write(UC_ARM_REG_LR, STOP | 1)
                            cpu.reg_write(UC_ARM_REG_R0, 0)
                            cpu.reg_write(UC_ARM_REG_R1, band)
                            cpu.reg_write(UC_ARM_REG_R2, level)
                            cpu.reg_write(UC_ARM_REG_R3, state)
                            cpu.emu_start(0xA0BC34B5, STOP, count=1000)
                            if cpu.reg_read(UC_ARM_REG_PC) != STOP:
                                raise RuntimeError('gain update did not return')
                            result = cpu.reg_read(UC_ARM_REG_R0) << 16
                            result |= int.from_bytes(cpu.mem_read(0xA8E4BB1E, 2), 'little')
                            if fw.update(band, state, level, mode) != result:
                                raise ValueError(f'gain mismatch row {row} band {band} state {state} level {level} mode {mode}')
                            count += 1
    print(f'PASS S68v52: {count} gain updates and reported levels')


def compare(data, fw):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_LR,
                                   UC_ARM_REG_PC, UC_ARM_REG_SP)

    # These offsets are specific to v52. Check the channel table before running any routine.
    for band, arfcn in enumerate((30, 512, 552)):
        off = 0xDD2B42 + 3 * fw.channel(band, arfcn)
        if fw.telegram(band, arfcn) != int.from_bytes(data[off:off + 3], 'big'):
            raise ValueError('expected S68v52 channel table')
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    page = 0xA0B5A000
    cpu.mem_map(page, 0x2000)
    cpu.mem_write(page, data[page - BASE:page - BASE + 0x2000])
    cpu.mem_map(RAM, 0x20000)
    lite = data[0x40000:0x80000]
    blocks = {}
    for block in (*POINTERS, 15, 55, 56, 58, 285):
        buf, version = eeprom.read(lite, block, False)
        blocks[block] = buf
        fw.source(block, buf, len(buf), version)
        if block in POINTERS:
            addr = RAM + 0x8000 + 0x3000 * block
            cpu.mem_write(addr, buf)
            cpu.mem_write(RAM + POINTERS[block], struct.pack('<I', addr))
    if fw.parse():
        raise ValueError('invalid radio calibration')

    def substitute(machine, address, size, arg):
        # No trace record allocation. Supply the antenna input for the correction routine.
        machine.reg_write(UC_ARM_REG_R0, antenna if address == 0xA0B584B6 else 0)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    for hook in (0xA0B23EE2, 0xA0B5AF7E, 0xA0B584B6):
        if hook < page:
            cpu.mem_map(hook & ~4095, 4096)
        cpu.hook_add(UC_HOOK_CODE, substitute, begin=hook, end=hook)

    def run(start, arg):
        cpu.reg_write(UC_ARM_REG_SP, RAM + 0x7000)
        cpu.reg_write(UC_ARM_REG_LR, STOP | 1)
        cpu.reg_write(UC_ARM_REG_R0, arg)
        cpu.reg_write(UC_ARM_REG_R1, SLOTS)
        cpu.emu_start(start | 1, STOP, count=5000)
        if cpu.reg_read(UC_ARM_REG_PC) != STOP:
            raise RuntimeError('stock routine did not return')

    count = channels = 0
    ramp = ctypes.create_string_buffer(64)
    for band, arfcns in enumerate([list(range(125)) + list(range(975, 1024)),
                                   range(512, 886), range(512, 811)]):
        for arfcn in arfcns:
            index = fw.channel(band, arfcn)
            off = 0xDD2B42 + 3 * index
            if fw.telegram(band, arfcn) != int.from_bytes(data[off:off + 3], 'big'):
                raise ValueError(f'transmit R1 mismatch on band {band} ARFCN {arfcn}')
            channels += 1
        for order in range(32):
            pcl = data[0xDBCAA6 + 32 * band + order]
            if fw.limit(band, order) != pcl:
                raise ValueError(f'PCL mismatch on band {band} order {order}')
            cpu.mem_write(SLOTS, bytes([pcl, 0] + [255, 0] * 3))
            for state in range(9):
                cpu.mem_write(RAM + 0x345C, struct.pack('<II', state % 3, state // 3))
                run(0xA0B5B04A, band)
                base = cpu.mem_read(RAM + 0x34B8, 64)
                for antenna in range(2):
                    # Same correction byte, same stock input. Still test every FW89 index.
                    expected = {}
                    for arfcn in arfcns:
                        index = fw.channel(band, arfcn)
                        key = blocks[7][index]
                        if key not in expected:
                            run(0xA0B5B472, index)
                            values = base.copy()
                            if any(cpu.mem_read(RAM + 0x3628, 4)):
                                values[30:32] = cpu.mem_read(RAM + 0x3618, 2)
                            expected[key] = values
                        if fw.build(band, order, state, antenna, index, ramp) or ramp.raw != expected[key]:
                            raise ValueError(f'ramp mismatch band {band} ARFCN {arfcn} order {order} '
                                             f'state {state} antenna {antenna}')
                        count += 1
    check_gain(cpu, data, blocks, fw)
    print(f'PASS S68v52: {channels} transmit telegrams and {count} single-slot ramps')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('usage: tools/re/s68_radio.py S68v52.bin')
    with tempfile.TemporaryDirectory(dir=ROOT / 'tmp') as directory:
        compare(Path(sys.argv[1]).read_bytes(), production(Path(directory)))
