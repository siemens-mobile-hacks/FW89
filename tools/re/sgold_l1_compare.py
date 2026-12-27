#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Is the radio code of the SGOLD stocks the same? (doc/hw/gsm-l1-sgold.md, "The phones' stocks")

    sgold_l1_compare.py FULLFLASH_S65v58 FULLFLASH... [-v]

Takes the functions of tools/re/sgold_l1_functions.txt (address, size and name in S65v58) and looks
for each in the other fullflashes. Compared are the instructions, Thumb or ARM, with everything a linker
moves left out: call targets, and flash and RAM addresses in the literal pools. Other literals
count. Prints a line per fullflash and, with -v, every function that differs or isn't found.
Reads the user's own fullflashes; nothing of them is kept."""
import argparse
import collections
import difflib
import os
import struct

try:
    import capstone
except ImportError:
    raise SystemExit('needs capstone: pip install capstone')

BASE = 0xA0000000
LIST = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sgold_l1_functions.txt')
md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
arm = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_ARM)


def half(d, i):
    return struct.unpack_from('<H', d, i)[0]


def is_address(v):
    return 0xA0000000 <= v < 0xAA000000 or 0x20000 <= v < 0xA0000


def arm_tokens(d, start, size):
    pool, out = set(), []
    for i in range(start, start + size, 4):
        w = struct.unpack_from('<I', d, i)[0]
        if i in pool:
            continue
        if w & 0x0F7F0000 == 0x051F0000:
            p = i + 8 + (w & 0xFFF if w >> 23 & 1 else -(w & 0xFFF))
            pool.add(p)
            v = struct.unpack_from('<I', d, p)[0]
            out.append('ldr%x r%d, =%s' % (w >> 28, w >> 12 & 15, 'address' if is_address(v) else hex(v)))
        elif w >> 25 & 7 == 5:
            # A branch in the function counts with its length.
            to = i + 8 + (((w & 0xFFFFFF) ^ 0x800000) - 0x800000) * 4
            out.append('b.%x' % (w >> 28) + ('l' if w >> 24 & 1 else ' %d' % (to - i) if start <= to < start + size
                                             else ''))
        else:
            ins = next(arm.disasm(d[i:i + 4], 0), None)
            out.append('%s %s' % (ins.mnemonic, ins.op_str) if ins else '%08x' % w)
    return out


def is_arm(d, start):
    return start % 4 == 0 and d[start + 3] >> 4 == 0xE and d[start + 1] >> 1 != 0x5A


def reached(d, entry, others):
    """The addresses of a Thumb function's instructions, followed from its entry. A literal pool can lie in
    the middle, and the list's size end there."""
    todo, seen = [entry], set()
    while todo:
        i = todo.pop()
        while i not in seen and 0 <= i < len(d) - 4:
            h = half(d, i)
            seen.add(i)
            if h >> 11 == 0x1E and half(d, i + 2) >> 11 in (0x1D, 0x1F):
                i += 4
            elif h >> 12 == 13 and (h >> 8 & 15) < 14:
                todo.append(i + 4 + 2 * (((h & 0xFF) ^ 0x80) - 0x80))
                i += 2
            elif h >> 11 == 0x1C:
                to = i + 4 + 2 * (((h & 0x7FF) ^ 0x400) - 0x400)
                if to in others and to != entry:
                    break
                i = to
            elif h >> 8 == 0xBD or h >> 7 == 0x8E or h >> 8 in (0x44, 0x46) and h & 0x87 == 0x87:
                break  # pop pc, bx, and a switch, whose cases only the linear comparison sees
            else:
                i += 2
    return sorted(seen)


def tail(d, start, size, others):
    """The instructions behind the listed size."""
    if is_arm(d, start):
        return []
    return [text for i in reached(d, start, others) if not start <= i < start + size
            for text in tokens(d, i, 4 if half(d, i) >> 11 == 0x1E else 2)]


def tokens(d, start, size):
    """The function's instructions without its literals, up to its last return."""
    if size > 4 and is_arm(d, start):
        return arm_tokens(d, start, size)
    pool = set()
    for i in range(start, start + size, 2):
        h = half(d, i)
        if h >> 11 == 9:
            p = ((i + 4) & ~3) + (h & 0xFF) * 4
            pool |= {p, p + 2}
    out, last = [], 0
    i = start
    while i < start + size and i + 4 < len(d):
        h = half(d, i)
        n = 2
        if i in pool:
            i += 2
            continue
        if h >> 11 == 0x1E and half(d, i + 2) >> 11 in (0x1D, 0x1F):
            out.append('bl')
            n = 4
        elif h >> 11 == 9:
            v = struct.unpack_from('<I', d, ((i + 4) & ~3) + (h & 0xFF) * 4)[0]
            out.append('ldr r%d, =%s' % (h >> 8 & 7, 'address' if is_address(v) else hex(v)))
        elif h >> 11 == 0x14:
            out.append('adr r%d' % (h >> 8 & 7))
        elif h >> 12 == 13 and (h >> 8 & 15) < 14:
            out.append('b.%x' % (h >> 8 & 15))
        elif h >> 11 == 0x1C:
            out.append('b')
            last = len(out)
        else:
            ins = next(md.disasm(d[i:i + 2], 0), None)
            out.append('%s %s' % (ins.mnemonic, ins.op_str) if ins else '%04x' % h)
            if h >> 8 == 0xBD or h == 0x4770:
                last = len(out)
        i += n
    return out[:last] or out


def anchors(ref, start, size):
    """Four halfwords in a row that no linker changes, with their offsets."""
    run = 0
    for i in range(start, start + size, 2):
        h = half(ref, i)
        run = 0 if h >> 11 in (9, 0x14, 0x1C, 0x1D, 0x1E, 0x1F) or h >> 12 == 13 else run + 1
        if run >= 4:
            yield i - 6, ref[i - 6:i + 2]


def find(ref, d, start, size, shift):
    """(similarity, shift, instructions) of the best place for the function in d."""
    want = tokens(ref, start, size)
    best = (0.0, 0, [])
    for reach in (0x20000, None):
        votes = collections.Counter({shift: 1})
        for at, word in anchors(ref, start, min(size, 0x600)):
            lo, hi = (max(0, at + shift - reach), at + shift + reach) if reach else (0, len(d))
            p, n = d.find(word, lo, hi), 0
            while p >= 0 and n < 8:
                votes[p - at] += 1
                n += 1
                p = d.find(word, p + 1, hi)
        for s, _ in votes.most_common(6):
            if not 0 <= start + s < len(d) - size - 4:
                continue
            got = tokens(d, start + s, size)
            same = difflib.SequenceMatcher(None, want, got, False)
            r = sum(b.size for b in same.get_matching_blocks()) / len(want)
            if r > best[0]:
                best = (r, s, got)
        if best[0] >= 0.95:
            break
    return want, best


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('ref')
    ap.add_argument('other', nargs='+')
    ap.add_argument('-v', action='store_true', help='list what differs')
    ap.add_argument('--list', default=LIST, help="another list of functions, such as sgold_call_functions.txt")
    a = ap.parse_args()
    ref = open(a.ref, 'rb').read()
    functions = []
    for line in open(a.list):
        if not line.startswith('#') and line.strip():
            at, size, name = line.split()
            functions.append((int(at, 16) - BASE, int(size, 16), name))
    if ref[functions[0][0]:functions[0][0] + 2] == b'\xff\xff':
        raise SystemExit('%s is not S65v58' % a.ref)
    starts = {start for start, _, _ in functions}
    tails = {start: tail(ref, start, size, starts) for start, size, _ in functions}
    for path in a.other:
        d = open(path, 'rb').read()
        shift, same, differ, missing = 0, 0, [], []
        for start, size, name in functions:
            want, (r, s, got) = find(ref, d, start, size, shift)
            if r >= 0.6 and tails[start]:
                # Compared by what it calls and does, as the others; a tail call's target moves like a call's.
                own = tail(d, start + s, size, {o + s for o in starts})
                if own != tails[start]:
                    want, got = want + ['behind the pool:'] + tails[start], got + ['behind the pool:'] + own
                    r = min(r, 0.99)
            if r == 1.0:
                same += 1
                if len(want) > 12:
                    shift = s
            elif r < 0.6:
                missing.append((name, start, want))
            else:
                differ.append((name, start, s, r, want, got))
                if r > 0.9 and len(want) > 12:
                    shift = s
        print('%s: %d of %d the same, %d differ, %d not found' % (
            os.path.basename(path), same, len(functions), len(differ), len(missing)))
        if not a.v:
            continue
        for name, start, s, r, want, got in differ:
            print('  %s %08x -> %08x: %d %%' % (name, start + BASE, start + s + BASE, 100 * r))
            for op, i1, i2, j1, j2 in difflib.SequenceMatcher(None, want, got, False).get_opcodes():
                if op != 'equal' and not (op == 'insert' and i1 == len(want)):
                    print('      %s | %s' % ('; '.join(want[i1:i2]), '; '.join(got[j1:j2])))
        for name, start, want in missing:
            print('  %s %08x: not found (%d instructions)' % (name, start + BASE, len(want)))


if __name__ == '__main__':
    main()
