#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The hardware check a stock firmware makes before it starts, read from a fullflash (raw, read
only, facts only: doc/hw/sgold-hwid.md).

    tools/re/stock_hwid.py FULLFLASH...           one JSON object per file
    tools/re/stock_hwid.py --check FULLFLASH...   also compare with boardgen's R65 table

Finds the "Invalid HW" message, the code that prints it and the value it compares: on the SGOLD
the mobile type (straps & 0x1F, record field +0x2A) the phone requires, on the SGOLD2 the stock's
own hardware ID (+0x28). Also the strap pin table (eight GPIOs 68,67,66,69..73 with their setup
value) and whether the stock folds mobile types before the check. --check fails when an SGOLD
board in boardgen requires another mobile type than its stock, so the board tables follow the
stock instead of one emulator profile.
"""
import argparse
import json
import struct
import sys
from pathlib import Path

BASE = 0xA0000000
STRAP_PINS = [0x44, 0x43, 0x42, 0x45, 0x46, 0x47, 0x48, 0x49]
LDRH_R0_R0 = 0xE1D000B0  # ldrh r0, [r0, #imm8] with the offset in bits 11:8 and 3:0
CMP_R0_IMM = 0xE3500000
CMP_R0_R4 = 0xE1500004
MOV_R4_IMM = 0xE3A04000


def words(data):
    return struct.unpack_from(f'<{len(data) // 4}I', data)


def pc_refs(w, target):
    """ARM `add Rd, pc, #imm` and `ldr Rd, [pc, #imm]` whose value is target."""
    out = []
    for i, insn in enumerate(w):
        pc = BASE + i * 4 + 8
        if insn & 0x0FFF0000 == 0x028F0000:
            rot = ((insn >> 8) & 15) * 2
            imm = insn & 0xFF
            imm = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF
            if pc + imm == target:
                out.append(BASE + i * 4)
        elif insn & 0x0F7F0000 == 0x051F0000:
            imm = insn & 0xFFF
            lit = pc + imm if insn & 0x00800000 else pc - imm
            k = (lit - BASE) // 4
            if lit % 4 == 0 and 0 <= k < len(w) and w[k] == target:
                out.append(BASE + i * 4)
    return out


def ldrh_offset(insn):
    if insn & 0xFFFFF0F0 != LDRH_R0_R0:
        return None
    return (insn >> 4) & 0xF0 | insn & 0xF


def the_check(w, ref):
    """The compare before the message at ref: (record field, required value)."""
    i = (ref - BASE) // 4
    for j in range(i - 1, max(i - 12, 0), -1):
        field = ldrh_offset(w[j])
        if field is None:
            continue
        cmp = w[j + 1]
        if cmp & 0xFFFFF000 == CMP_R0_IMM and not cmp & 0xF00:
            return field, cmp & 0xFF
        if cmp == CMP_R0_R4:
            for k in range(j - 1, max(j - 40, 0), -1):
                if w[k] & 0xFFFFF000 == MOV_R4_IMM and not w[k] & 0xF00:
                    return field, w[k] & 0xFF
        return field, None
    return None, None


def strap_tables(data):
    out = []
    for off in range(0, len(data) - 64, 4):
        if data[off + 1] != 0x44:
            continue
        entries = [data[off + n * 8:off + n * 8 + 8] for n in range(8)]
        if [e[1] for e in entries] == STRAP_PINS:
            out.append({'address': f'{BASE + off:08X}',
                        'setup': f'{struct.unpack_from("<H", entries[0], 2)[0]:04X}'})
    return out


def type_folding(w):
    """The SGOLD record writer: `and r2, r0, #31` then `strh r2, [rX, #0x2A]` within a few
    instructions; cmp r2, #N before the store mean that type N is stored as another."""
    for i, insn in enumerate(w):
        if insn != 0xE200201F:
            continue
        window = w[i + 1:i + 12]
        stores = [n for n, x in enumerate(window) if x & 0xFFF0FFFF == 0xE1C022BA]
        if not stores:
            continue
        folded = sorted({x & 0xFF for x in window if x & 0xFFFFFF00 in (0xE3520000, 0x13520000)})
        return {'writer': f'{BASE + i * 4:08X}', 'folded_types': folded}
    return None


def scan(path):
    data = Path(path).read_bytes()
    w = words(data)
    model = data[0x210:0x218].split(b'\0')[0]
    result = {'file': str(path), 'model': model.decode() if model.isascii() and
              model.isalnum() else None, 'strap_tables': strap_tables(data), 'checks': []}
    start = 0
    while (pos := data.find(b'Invalid HW\0', start)) >= 0:
        start = pos + 1
        for ref in pc_refs(w, BASE + pos):
            field, value = the_check(w, ref)
            result['checks'].append({'message': f'{BASE + pos:08X}', 'ref': f'{ref:08X}',
                                     'field': field, 'value': value})
    result['type_folding'] = type_folding(w) if result['strap_tables'] else None
    return result


def check_r65(result):
    """Problems of boardgen's R65 entry for this stock, [] if it matches."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from boardgen import boardgen
    name = (result['model'] or '').lower()
    if name not in boardgen.R65:
        return []
    _, want, _ = boardgen.R65[name]
    types = [c['value'] for c in result['checks'] if c['field'] == 0x2A]
    if not types:
        return [] if want is None else [f'{name}: boardgen requires type {want}, '
                                        'the stock has no check']
    if len(set(types)) != 1 or types[0] is None:
        return [f'{name}: unclear stock check {result["checks"]}']
    if want != types[0]:
        return [f'{name}: boardgen requires type {want}, the stock {types[0]}']
    return []


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        result = scan(path)
        print(json.dumps(result), flush=True)
        if args.check:
            problems += check_r65(result)
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
