#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The keypad map an SGOLD stock firmware uses on its own board: matrix position -> key code, read
from a fullflash (raw, read only, facts only: doc/hw/sgold-board-facts.md, facts 7-14).

    tools/re/stock_keypad.py FULLFLASH...           one JSON object per file
    tools/re/stock_keypad.py --check FULLFLASH...   also compare with the board's bsp key matrix

The stock picks its key table by mobile type (straps & 1F) in a switch: `cmp r0,#n;
addls pc,pc,r0,lsl #2` right after the call that returns the type. Each case stores a table
pointer (RAM, an initialised-data copy) at +4 of a state record, a pointer to two counts at +8
and a kind byte at +0 (0 or 1: the KEYPAD matrix, 2: the keypad expander's event codes). The tool
follows each case through its literal loads, stores and branches (no other instruction is
interpreted), finds the RAM copy's offset from the tables themselves and decodes the table:
records of a 32-bit value and a 32-bit code, the first count of them at +0, the second at +1E0.
A matrix record's value is the KEYPAD port word with one bit low (bit 8c + n: KP_OUTc, KP_INn;
bsp [out, in] = [n, c]); a ground record's value is the third port word (bsp [n, 10]); an
expander record's value is the event code (row = bits 6-4 minus 2 mod 8, line = low nibble minus
1, 9 a ground contact: bsp [row, 10]). The table used is the one for the mobile type the stock's
own hardware check requires (tools/re/stock_hwid.py), or the bsp straps' type when it has none.
--check fails when the board's bsp key matrix (boardgen's r65_board, or the bsp board) has
another set of positions or another key at a position whose stock code FW89 names.
"""
import argparse
import importlib.util
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = 0xA0000000
GROUND_AT = 0x1E0
# The stock's key codes, as the EL71 and S75 stocks name them (doc/hw/keypad.md facts 17-18) and
# as the S66's tables place them on the bsp's positions (sgold-board-facts.md fact 11).
CODES = {0x30 + i: f'NUM{i}' for i in range(10)}
CODES.update({0x2A: 'STAR', 0x23: 'HASH', 0x3B: 'NAV_UP', 0x3C: 'NAV_DOWN', 0x3D: 'NAV_LEFT',
              0x3E: 'NAV_RIGHT', 0x1A: 'NAV_CENTER', 0x0B: 'SEND', 0x0C: 'END_CALL',
              0x01: 'SOFT_LEFT', 0x04: 'SOFT_RIGHT', 0x0D: 'VOLUME_UP', 0x0E: 'VOLUME_DOWN',
              0x11: 'BROWSER', 0x14: 'CAMERA', 0x15: 'PLAY_PAUSE', 0x1D: 'MUSIC'})
BSP_OF = {'sp65': 's65', 'c6v': 'c65'}
ADDLS_PC = 0x908FF100  # addls pc,pc,r0,lsl #2


def _load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools/re' / f'{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


stock_card = _load('stock_card')


def word(data, addr):
    off = addr - BASE
    return struct.unpack_from('<I', data, off)[0] if 0 <= off <= len(data) - 4 else None


def imm(w):
    rot = (w >> 8 & 0xF) * 2
    v = w & 0xFF
    return ((v >> rot) | (v << (32 - rot))) & 0xFFFFFFFF if rot else v


def step(data, pc, regs, stores):
    """Runs the instruction at PC; returns the next PC or None at a return or an unknown one."""
    w = word(data, pc)
    if w is None:
        return None
    if w & 0x0F7F0000 == 0x051F0000 and w >> 28 == 0xE:  # ldr rd,[pc,#+-imm]
        off = w & 0xFFF
        regs[w >> 12 & 0xF] = word(data, pc + 8 + (off if w & 0x00800000 else -off))
    elif w & 0xFFF00000 == 0xE3A00000:  # mov rd,#imm
        regs[w >> 12 & 0xF] = imm(w)
    elif w & 0xFFB00000 in (0xE5800000, 0xE5C00000):  # str/strb rs,[rb,#imm]
        stores[(w >> 16 & 0xF, w & 0xFFF, bool(w & 0x00400000))] = regs.get(w >> 12 & 0xF)
    elif w & 0xFF000000 == 0xEA000000:  # b
        off = w & 0xFFFFFF
        return pc + 8 + ((off - (1 << 24) if off & 0x800000 else off) << 2)
    elif w & 0xFF000000 == 0xEB000000:  # bl: the callee may change r0-r3 and r12
        for r in (0, 1, 2, 3, 12):
            regs.pop(r, None)
    elif w & 0xFF000000 == 0xEF000000:  # swi
        pass
    else:
        return None
    return pc + 4


def walk(data, pc, regs):
    regs, stores = dict(regs), {}
    for _ in range(40):
        pc = step(data, pc, regs, stores)
        if pc is None:
            break
    return stores


def selectors(data):
    """Every type switch right after a call: (address of the cmp, n, {case: stores}, default)."""
    out = []
    addls = struct.pack('<I', ADDLS_PC)
    start = 0
    while (i := data.find(addls, start)) >= 0:
        start = i + 1
        if i % 4 or i < 0x40:
            continue
        cmp = struct.unpack_from('<I', data, i - 4)[0]
        if cmp & 0xFFFFF000 != 0xE3500000 or not 7 <= imm(cmp) <= 31:
            continue
        # The literal loads and moves between the call and the cmp.
        back = i - 8
        while back > i - 40 and struct.unpack_from('<I', data, back)[0] >> 24 != 0xEB:
            back -= 4
        if struct.unpack_from('<I', data, back)[0] >> 24 != 0xEB:
            continue
        regs = {}
        for at in range(back + 4, i - 4, 4):
            if step(data, BASE + at, regs, {}) is None:
                break
        n = imm(cmp)
        cases = {k: walk(data, BASE + i + 8 + 4 * k, regs) for k in range(n + 1)}
        out.append((BASE + i - 4, n, cases, walk(data, BASE + i + 4, regs)))
    return out


def is_record(data, off):
    if not 0 <= off <= len(data) - 8:
        return False
    value, code = struct.unpack_from('<II', data, off)
    low = ~value & 0xFFFFFFFF
    return code < 0x100 and low and not low & (low - 1)


def choice(data, stores):
    """(table RAM pointer, counts pointer, kind) of one case, or None."""
    vals = {(off, byte): v for (_, off, byte), v in stores.items()}
    table, counts, kind = vals.get((4, False)), vals.get((8, False)), vals.get((0, True))
    if table is None or counts is None or word(data, counts) is None:
        return None
    return table, counts, kind


def records(data, flash, counts, kind):
    """The table's (value, code) records, None unless every one has its kind's shape."""
    off, cnt = flash - BASE, counts - BASE
    if not (0 <= cnt < len(data) - 2 and 0 <= off < len(data) - GROUND_AT - 0x30):
        return None
    main = [struct.unpack_from('<II', data, off + 8 * k) for k in range(data[cnt])]
    ground = [struct.unpack_from('<II', data, off + GROUND_AT + 8 * k)
              for k in range(data[cnt + 1])]
    if len(main) > GROUND_AT // 8 or len(ground) > 6 or not main:
        return None
    main = [r for r in main if r != (0, 0)]
    if kind == 2:
        ok = all(v < 0x80 and c < 0x100 for v, c in main)
    else:
        ok = all(is_record(data, off + 8 * k) for k in range(len(main)))
    ok = ok and all(c < 0x100 and v | 0xFF == 0xFFFFFFFF and
                    is_record(data, off + GROUND_AT + 8 * k)
                    for k, (v, c) in enumerate(ground))
    return (main, ground) if ok else None


def ram_offset(data, picks):
    """The offset of the tables' RAM copy from their flash image: the one under which every
    case's table has its records, or None."""
    picks = [p for p in picks if p]
    starts = []
    at = 0
    while (i := data.find(b'\xfe\xff\xff\xff', at)) >= 0:
        at = i + 1
        if i % 4 == 0 and is_record(data, i) and is_record(data, i + 8):
            starts.append(BASE + i)
    matrix = {p[0] for p in picks if p[2] != 2}
    for delta in sorted({t - s for t in matrix for s in starts}):
        if all(records(data, t - delta, c, k) for t, c, k in picks):
            return delta
    return None


def decode(data, flash, counts, kind):
    main, ground = records(data, flash, counts, kind)
    keys = []
    for value, code in main:
        if kind == 2:
            row, line = ((value >> 4 & 7) - 2) % 8, (value & 0xF) - 1
            keys.append((code, row, 10 if line == 8 else line))
        else:
            low = (~value & 0xFFFFFFFF).bit_length() - 1
            keys.append((code, low % 8, low // 8))
    for value, code in ground:
        keys.append((code, (~value & 0xFF).bit_length() - 1, 10))
    return keys


def scan(path, mobile_type=None):
    """The stock's tables per mobile type, and the keys of the one for MOBILE_TYPE (default: the
    type its hardware check requires, else the bsp straps' type)."""
    data = Path(path).read_bytes()
    board, model = stock_card.identity(data)
    result = {'file': str(path), 'model': model, 'board': board, 'selector': None,
              'types': {}, 'mobile_type': mobile_type, 'type_from': 'given', 'kind': None,
              'keys': None}
    for at, n, cases, default in selectors(data):
        picks = {k: choice(data, s) for k, s in cases.items()}
        picks['default'] = choice(data, default)
        if len({p[0] for p in picks.values() if p}) < 2:
            continue
        delta = ram_offset(data, picks.values())
        if delta is None:
            continue
        result['selector'] = f'{at:08X}'
        for k, p in picks.items():
            if p:
                result['types'][str(k)] = {'table': f'{p[0] - delta:08X}', 'counts': f'{p[1]:08X}',
                                           'kind': p[2]}
        break
    if not result['selector']:
        return result
    if mobile_type is None:
        result['type_from'] = 'stock check'
        mobile_type = stock_type(path)
        if mobile_type is None and board:
            found = board_keys(board)
            result['type_from'] = 'bsp straps'
            mobile_type = found[1] if found else None
        result['mobile_type'] = mobile_type
    t = result['types'].get(str(mobile_type), result['types'].get('default'))
    if mobile_type is not None and t:
        keys = decode(data, int(t['table'], 16), int(t['counts'], 16), t['kind'])
        result['keys'] = [{'code': c, 'name': CODES.get(c), 'pos': [o, i]} for c, o, i in keys]
        result['kind'] = 'expander' if t['kind'] == 2 else 'matrix'
    return result


def stock_type(path):
    """The mobile type the stock's own hardware check requires, None if it has none."""
    checks = _load('stock_hwid').scan(path)['checks']
    return next((c['value'] for c in checks if c['field'] == 0x2A), None)


def _boardgen():
    sys.path.insert(0, str(ROOT / 'tools/boardgen'))
    try:
        import boardgen
        import overlay
        from bsp import load_board, cpu_gpios
    finally:
        sys.path.pop(0)
    return boardgen, overlay, load_board, cpu_gpios


def board_keys(board):
    """The board's key matrix [(name, out, in)] (SK65: [US, RU]) and its straps' mobile type; None
    if FW89 has no SGOLD board of that name."""
    boardgen, overlay, load_board, cpu_gpios = _boardgen()
    bsp = 'siemens-' + BSP_OF.get(board, board)
    try:
        doc, _ = load_board(boardgen.DEFAULT_BSP_DATA, bsp)
    except Exception:
        return None
    inputs = doc.get('gpio', {}).get('inputs', {})
    straps = sum(inputs.get(f'HW_DET_MOB_TYPE{i + 1}', 0) << i for i in range(5))
    periph = doc['peripheral']
    if board == 'sk65':
        ru, _ = load_board(boardgen.DEFAULT_BSP_DATA, 'siemens-sk65ru')
        layouts = [boardgen.sk65_keys(periph, False), boardgen.sk65_keys(ru['peripheral'], True)]
        return layouts, straps
    if board in boardgen.R65:
        return [boardgen.r65_board(board).keys], straps
    pins = cpu_gpios(boardgen.DEFAULT_BSP_DATA, doc['board']['cpu']['type'])
    _, _, keys = overlay._keypad(overlay._Checker(board), periph, pins.__getitem__)
    return [keys], straps


def compare(stock, layout):
    """Differences of one bsp layout [(name, out, in)] from the stock's keys."""
    problems = []
    mine = {(o, i): n for n, o, i in layout}
    theirs = {tuple(k['pos']): k for k in stock if k['name'] != 'END_CALL'}
    for pos in sorted(set(theirs) - set(mine)):
        k = theirs[pos]
        problems.append(f'stock key {k["name"] or hex(k["code"])} at {list(pos)} is not in the bsp')
    for pos in sorted(set(mine) - set(theirs)):
        problems.append(f'bsp key {mine[pos]} at {list(pos)} is not in the stock table')
    for pos in sorted(set(mine) & set(theirs)):
        name = theirs[pos]['name']
        if name and name != mine[pos]:
            code = theirs[pos]['code']
            problems.append(f'at {list(pos)} the stock has code {code:02X} ({name}), '
                            f'the bsp {mine[pos]}')
    return problems


def check(result):
    if not result['board']:
        print('SKIP', result['file'], 'has no SGOLD model string', file=sys.stderr)
        return []
    found = board_keys(result['board'])
    if found is None:
        return []
    layouts, _ = found
    if result['keys'] is None:
        return [f'{result["board"]}: no key table found']
    problems = []
    end = [k['pos'] for k in result['keys'] if k['name'] == 'END_CALL']
    # The End key reaches KP_IN1 through the PMIC, on the SK65 the expander's PX_IN0 (bsp).
    want = [[0, 10]] if result['kind'] == 'expander' else [[1, 10]]
    if end != want:
        problems.append(f'END at {end}, the bsp has it at {want[0]}')
    for n, layout in enumerate(layouts):
        tag = ['', ' (RU)'][n] if len(layouts) > 1 else ''
        if result['kind'] == 'expander':
            # The expander table's codes are the US layout's; RU differs in names only.
            mine = {(o, i) for _, o, i in layout}
            theirs = {tuple(k['pos']) for k in result['keys'] if k['name'] != 'END_CALL'}
            problems += [f'position {list(p)} only in the stock' for p in sorted(theirs - mine)]
            problems += [f'position {list(p)} only in the bsp' for p in sorted(mine - theirs)]
            if n == 0:
                named = [k for k in result['keys'] if k['name'] and k['name'] != 'END_CALL']
                problems += compare(named, [k for k in layout if not k[0].startswith('QWERTY_')])
                problems = [p for p in problems if 'is not in the' not in p]
        else:
            problems += [p + tag for p in compare(result['keys'], layout)]
    return [f'{result["board"]}: {p}' for p in problems]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        result = scan(path)
        if args.check:
            found = check(result)
            problems += found
        print(json.dumps(result), flush=True)
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
