#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The NOR chip select settings an SGOLD stock writes per flash die (doc/hw/sgold-startup.md fact
10), read from a fullflash (raw, read only, facts only).

    tools/re/sgold_ebu.py FULLFLASH...           one JSON object per distinct SGOLD stock
    tools/re/sgold_ebu.py --check FULLFLASH...   also compare hal/src/boot/sgold_flash.h

The stock maps each probed die's index in its ID table to a type (the 2-byte pairs in front of the
driver table), looks the type up in its driver table (type, kind, ops) and calls the kind's driver
with the ops' two functions: kind 1 configures burst flash from a geometry and a per-clock-mode
timing record, kind 2 asynchronous flash from two records, kind 3 SDRAM. The ops functions are
straight-line code storing constants into their record; a small ARM evaluator runs them. The clock
mode is the byte the startup passes to ebu_init_final_call.

--check fails when a die some stock of an FW89 SGOLD board drives has no sgold_dies[] entry for
its ID table layout, or one that is none of those stocks' clock mode 2 settings, when FW89 bursts
a die no stock of the layout drives, or when such a stock runs another clock mode. Where a board's
stocks differ it prints a NOTE.
"""
import json
import re
import struct
import sys
from pathlib import Path

BASE = 0xA0000000
# The three SDRAM entries every SGOLD driver table has (sgold-startup.md fact 5).
SDRAM_RUN = re.compile(rb'\x80\x03\x00\x00....\x81\x03\x00\x00....\x82\x03\x00\x00....', re.S)
LR = 14
PC = 15


class Unsupported(Exception):
    pass


def ror(v, n):
    n &= 31
    return ((v >> n) | (v << (32 - n))) & 0xFFFFFFFF if n else v


class Arm:
    """Runs a function on a record at r0 until it returns, following bl into straight-line callees.
    Only what the ops functions use: data processing with immediates or registers, cmp, ldr from
    the literal pool, str/strb/stmia/stmib into the record, stmdb/ldmia of the stack, b, bl,
    bx lr."""

    def __init__(self, data):
        self.data = data

    def word(self, addr):
        off = addr - BASE
        if not 0 <= off <= len(self.data) - 4:
            raise Unsupported(f'read outside the flash at {addr:08X}')
        return struct.unpack_from('<I', self.data, off)[0]

    def run(self, addr, regs, record, depth=0):
        if depth > 3:
            raise Unsupported('calls too deep')
        z = False
        for _ in range(64):
            insn = self.word(addr)
            cond = insn >> 28
            if cond == 0x0 and not z or cond == 0x1 and z:
                addr += 4
                continue
            if cond not in (0x0, 0x1, 0xE):
                raise Unsupported(f'condition {cond:X} at {addr:08X}')
            if insn & 0x0FFFFFFF == 0x012FFF1E:  # bx lr
                return regs[0]
            if insn & 0x0FFF0000 == 0x092D0000:  # stmdb sp!, {...}
                addr += 4
                continue
            if insn & 0x0FFF0000 == 0x08BD0000:  # ldmia sp!, {..., pc}
                if insn & (1 << PC):
                    return regs[0]
                addr += 4
                continue
            if insn & 0x0E000000 == 0x0A000000:  # b, bl
                target = addr + 8 + ((insn & 0xFFFFFF) - ((insn & 0x800000) << 1)) * 4
                if insn & 0x01000000:
                    sub = dict(regs)
                    regs[0] = self.run(target, sub, record, depth + 1)
                    addr += 4
                else:
                    addr = target
                continue
            if insn & 0x0F7F0000 == 0x051F0000:  # ldr rd, [pc, #±imm]
                off = insn & 0xFFF
                regs[(insn >> 12) & 15] = self.word(addr + 8 + (off if insn & 0x00800000 else -off))
                addr += 4
                continue
            if insn & 0x0E000000 == 0x04000000 and not insn & 0x00100000:  # str/strb imm
                rn, rd, off = (insn >> 16) & 15, (insn >> 12) & 15, insn & 0xFFF
                if rn != 0 or not insn & 0x01000000 or not insn & 0x00800000:
                    raise Unsupported(f'store at {addr:08X}')
                at = regs[0] - 0x1000 + off
                record[at] = (regs[rd] & 0xFF, 'b') if insn & 0x00400000 else (regs[rd], 'w')
                if insn & 0x00200000:
                    regs[0] = regs[0] + off
                addr += 4
                continue
            if insn & 0x0FD00000 in (0x08800000, 0x09800000) and (insn >> 16) & 15 == 0:
                at = regs[0] - 0x1000 + (4 if insn & 0x01000000 else 0)  # stmia / stmib r0
                for r in range(16):
                    if insn & (1 << r):
                        record[at] = (regs[r], 'w')
                        at += 4
                addr += 4
                continue
            if insn & 0x0C000000 == 0:  # data processing
                op = (insn >> 21) & 15
                rn, rd = (insn >> 16) & 15, (insn >> 12) & 15
                if insn & 0x02000000:
                    val = ror(insn & 0xFF, ((insn >> 8) & 15) * 2)
                elif insn & 0xFF0 == 0:
                    val = regs[insn & 15]
                else:
                    raise Unsupported(f'shifted operand at {addr:08X}')
                if op == 0xA and insn & 0x00100000:  # cmp
                    z = regs[rn] == val
                elif op == 0xD:
                    regs[rd] = val
                elif op == 0xF:
                    regs[rd] = ~val & 0xFFFFFFFF
                elif op == 0x4:
                    regs[rd] = (regs[rn] + val) & 0xFFFFFFFF
                elif op == 0x2:
                    regs[rd] = (regs[rn] - val) & 0xFFFFFFFF
                elif op == 0xC:
                    regs[rd] = regs[rn] | val
                else:
                    raise Unsupported(f'data processing {op:X} at {addr:08X}')
                addr += 4
                continue
            raise Unsupported(f'instruction {insn:08X} at {addr:08X}')
        raise Unsupported(f'no return from {addr:08X}')

    def record(self, fn, *args):
        """The words and bytes fn stores into a record at r0, by offset."""
        regs = {r: 0 for r in range(16)}
        regs[0] = 0x1000
        for i, a in enumerate(args, 1):
            regs[i] = a
        record = {}
        self.run(fn, regs, record)
        return record


def word_at(record, off):
    v = record.get(off)
    if v is None or v[1] != 'w':
        raise Unsupported(f'no word at +{off:X}')
    return v[0]


def burst(arm, ops):
    geometry, timing = arm.word(ops), arm.word(ops + 4)
    g = arm.record(geometry)
    out = {
        'geometry_at': f'{geometry:08X}', 'timing_at': f'{timing:08X}',
        'burst_buscon': f'{word_at(g, 0):08X}', 'fetch': word_at(g, 4),
        'async_buscon': f'{word_at(g, 8):08X}', 'byte_c': g.get(0xC, (None,))[0],
        'config': f'{word_at(g, 0x10):08X}', 'modes': {}}
    for mode in (1, 2):
        try:
            t = arm.record(timing, mode, 0)
        except Unsupported as e:
            out['modes'][mode] = str(e)
            continue
        out['modes'][mode] = {
            'burst_buscon': f'{word_at(t, 0):08X}', 'burst_busap': f'{word_at(t, 4):08X}',
            'bfcon': f'{word_at(t, 8):08X}', 'async_buscon': f'{word_at(t, 0xC):08X}',
            'async_busap': f'{word_at(t, 0x10):08X}', 'bfcon2': f'{word_at(t, 0x14):08X}'}
    return out


def asynchronous(arm, ops):
    first, second = arm.word(ops), arm.word(ops + 4)
    g, t = arm.record(first), arm.record(second)
    return {'geometry_at': f'{first:08X}', 'timing_at': f'{second:08X}',
            'buscon': f'{word_at(g, 0):08X}', 'buscon_or': f'{word_at(t, 0):08X}',
            'busap': f'{word_at(t, 4):08X}'}


def driver_table(data):
    m = SDRAM_RUN.search(data)
    if not m:
        return None
    start = m.start()
    while start >= 8:
        t, kind, pad = struct.unpack_from('<BBH', data, start - 8)
        ptr = struct.unpack_from('<I', data, start - 4)[0]
        if pad or kind not in (1, 2, 3) or not BASE <= ptr < BASE + len(data):
            break
        start -= 8
    entries, off = [], start
    while off + 8 <= len(data):
        t, kind, pad = struct.unpack_from('<BBH', data, off)
        ptr = struct.unpack_from('<I', data, off + 4)[0]
        if pad or kind not in (1, 2, 3) or not BASE <= ptr < BASE + len(data):
            break
        entries.append((t, kind, ptr))
        off += 8
    return start, entries


def type_map(data, end, indexes):
    """The (type, index) pairs right in front of the driver table."""
    pairs, off = [], end
    while off >= 2 and data[off - 2:off] == b'\0\0':  # alignment
        off -= 2
    while off >= 2:
        t, i = data[off - 2], data[off - 1]
        if i >= 0x40 or not 0x10 <= t < 0x80:
            break
        pairs.insert(0, (t, i))
        off -= 2
    return off, pairs


def clock_mode(data, probe_fn):
    """The startup's bl ebu_init_probe_sdram; ldr r0,[pc,#x]; ldr r0,[r0]; bl ebu_init_final_call
    (sgold-startup.md fact 9, S66 A0837E34-A0837E40): the mode is the low byte of the word the
    literal points to. probe_fn: None to accept any first call."""
    found = set()
    for m in re.finditer(rb'...\xeb..\x9f\xe5\x00\x00\x90\xe5...\xeb', data, re.S):
        at = m.start()
        if at % 4:
            continue
        insn = struct.unpack_from('<I', data, at + 4)[0]
        if (insn >> 12) & 15:
            continue
        bl = struct.unpack_from('<I', data, at + 12)[0]
        target = at + 20 + ((bl & 0xFFFFFF) - ((bl & 0x800000) << 1)) * 4
        # ebu_init_final_call: stmdb sp!,{r3,lr}; bl ebu_init_final
        if not 0 <= target < len(data) - 8 or data[target:target + 4] != b'\x08\x40\x2d\xe9' \
                or data[target + 7] != 0xEB:
            continue
        lit = struct.unpack_from('<I', data, at + 12 + (insn & 0xFFF))[0]
        if BASE <= lit < BASE + len(data):
            found.add((f'{BASE + at + 4:08X}', f'{lit:08X}', data[lit - BASE]))
    return sorted(found)


def scan(data, chips):
    """chips: the stock's ID table records ({'type': index, 'vendor', 'device', 'device2'})."""
    table = driver_table(data)
    if not table:
        return {'error': 'no driver table'}
    start, entries = table
    map_at, pairs = type_map(data, start, {c['type'] for c in chips})
    arm = Arm(data)
    by_index = {c['type']: c for c in chips}
    kinds = {t: (kind, ptr) for t, kind, ptr in entries}
    dies = []
    for t, i in pairs:
        chip = by_index.get(i)
        die = {'index': i, 'type': f'{t:02X}'}
        if chip:
            die.update(vendor=f'{chip["vendor"]:04X}', device=f'{chip["device"]:04X}',
                       device2=f'{chip["device2"]:04X}')
        kind, ptr = kinds.get(t, (None, None))
        die['kind'] = kind
        try:
            if kind == 1:
                die['burst'] = burst(arm, ptr)
            elif kind == 2:
                die['async'] = asynchronous(arm, ptr)
        except Unsupported as e:
            die['error'] = str(e)
        dies.append(die)
    return {'driver_table': f'{BASE + start:08X}', 'type_map': f'{BASE + map_at:08X}',
            'dies': dies, 'mode_loads': [list(m) for m in clock_mode(data, None)]}


ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / 'hal/src/boot/sgold_flash.h'
KINDS = {'SGOLD_BURST': 1, 'SGOLD_ASYNC': 2}
LAYOUT_B = {'C75', 'ME75', 'CX75', 'M75', 'CF75', 'C72'}
FIELDS = ('vendor', 'device', 'device2', 'type', 'kind', 'layouts', 'fetch', 'g_burst', 'g_async',
          'config', 't_buscon', 't_busap', 't_bfcon', 't_async_buscon', 't_async_busap',
          't_bfcon2')


def fw89_dies():
    """sgold_dies[] of hal/src/boot/sgold_flash.h."""
    text = HEADER.read_text()
    body = text[text.index('sgold_dies[] = {'):]
    body = body[:body.index('\n};')]
    dies = []
    for m in re.finditer(r'\{(0x[^{}]*)\}', body):
        fields = re.split(r'\s*,\s*', m.group(1).strip())
        vals = [KINDS[v] if v in KINDS else int(v, 0) for v in fields]
        dies.append(dict(zip(FIELDS, vals)))
    return dies


def fw89_models():
    """The SGOLD phones FW89 has boards for (boards/images.toml, boardgen's R65 and SK65)."""
    sys.path.insert(0, str(ROOT / 'tools'))
    from boardgen import boardgen
    return {n.upper() for n in boardgen.R65} | {'S66', 'SK65'}


def stock_setting(die, mode):
    """A die of scan() as sgold_dies[]'s fields, None without a driver."""
    if die.get('kind') == 1:
        b, t = die['burst'], die['burst']['modes'].get(mode)
        if not isinstance(t, dict):
            return 'no mode %s' % mode
        return {'type': int(die['type'], 16), 'kind': 1, 'fetch': b['fetch'],
                'g_burst': int(b['burst_buscon'], 16), 'g_async': int(b['async_buscon'], 16),
                'config': int(b['config'], 16), 't_buscon': int(t['burst_buscon'], 16),
                't_busap': int(t['burst_busap'], 16), 't_bfcon': int(t['bfcon'], 16),
                't_async_buscon': int(t['async_buscon'], 16),
                't_async_busap': int(t['async_busap'], 16), 't_bfcon2': int(t['bfcon2'], 16)}
    if die.get('kind') == 2:
        a = die['async']
        return {'type': int(die['type'], 16), 'kind': 2, 'fetch': 0, 'g_burst': 0,
                'g_async': int(a['buscon'], 16), 'config': 0, 't_buscon': int(a['buscon_or'], 16),
                't_busap': int(a['busap'], 16), 't_bfcon': 0, 't_async_buscon': 0,
                't_async_busap': 0, 't_bfcon2': 0}
    return None


def brief(setting):
    if setting is None:
        return 'no driver'
    if not isinstance(setting, tuple):
        return setting
    d = dict(setting)
    return f'config {d["config"]:X} busap {d["t_busap"]:X}'


def hexed(setting):
    return '{' + ', '.join(f'{k} {v:X}' for k, v in setting.items()) + '}'


def check(results):
    """Problems of sgold_dies[] against the stocks of FW89's SGOLD boards, and notes."""
    ours = fw89_dies()
    models = fw89_models()
    problems, notes = [], []
    # (model, layout, die id) -> {setting or None: [stock files]}
    seen = {}
    for r in results:
        if r.get('model') not in models:
            continue
        if 'dies' not in r:
            problems.append(f'{r["model"]} {r["sha1"]}: {r.get("error", "nothing found")}')
            continue
        modes = {m[2] for m in r['mode_loads']}
        if modes != {2}:
            problems.append(f'{r["model"]} {r["sha1"]}: clock mode {sorted(modes)}, not 2')
            continue
        layout = 2 if r['model'] in LAYOUT_B else 1
        for d in r['dies']:
            if 'vendor' not in d:
                continue
            if d.get('error'):
                problems.append(f'{r["model"]} {r["sha1"]}: type {d["type"]}: {d["error"]}')
                continue
            key = (r['model'], layout, int(d['vendor'], 16), int(d['device'], 16),
                   int(d['device2'], 16))
            setting = stock_setting(d, 2)
            frozen = tuple(sorted(setting.items())) if isinstance(setting, dict) else setting
            seen.setdefault(key, {}).setdefault(frozen, []).append(r['sha1'])
    for (model, layout, v, dev, dev2), settings in sorted(seen.items()):
        name = f'{v:04X}:{dev:04X}' + (f':{dev2:04X}' if dev2 else '')
        mine = next((o for o in ours if (o['vendor'], o['device'], o['device2']) == (v, dev, dev2)
                     and o['layouts'] & layout), None)
        driven = [dict(s) for s in settings if isinstance(s, tuple)]
        if len(settings) > 1:
            notes.append(f'{model} {name}: the stocks differ: ' + '; '.join(
                f'{len(files)} {brief(s)}' for s, files in settings.items()))
        if not driven:
            if mine and not any(isinstance(s, tuple) for k, ss in seen.items()
                                if k[1] == layout and k[2:] == (v, dev, dev2) for s in ss):
                problems.append(f'{model} {name}: FW89 bursts it, no stock of its layout does')
            continue
        if not mine:
            problems.append(f'{model} {name}: a stock drives it, sgold_dies[] has no entry')
            continue
        want = {k: mine[k] for k in driven[0]}
        if want not in driven:
            problems.append(f'{model} {name}: sgold_dies[] {hexed(want)} is none of the stocks\' '
                            + ' or '.join(hexed(d) for d in driven))
    return problems, notes


def main():
    import argparse
    import hashlib
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true',
                        help="compare hal/src/boot/sgold_flash.h with the stocks of FW89's boards")
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import stock_flash
    results, hashes = [], set()
    for path in args.fullflash:
        data = Path(path).read_bytes()
        sha1 = hashlib.sha1(data).hexdigest()
        if sha1 in hashes:
            continue
        hashes.add(sha1)
        tables = stock_flash.chip_tables(data)
        if not tables or len(tables[0]['chips']) == 16:
            continue  # not an SGOLD stock
        _, model = stock_flash.identity(data)
        result = scan(data, tables[0]['chips'])
        result = {'file': path, 'sha1': sha1[:12], 'model': model, **result}
        results.append(result)
        print(json.dumps(result), flush=True)
    if not args.check:
        return 0
    problems, notes = check(results)
    for n in notes:
        print('NOTE', n, file=sys.stderr)
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    print(f'{len(results)} SGOLD stocks, {len(problems)} mismatches', file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
