#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The heap of a running emulator instance, block by block (doc/development.md, "The heap, block
by block").

Saves the heap through the monitor (pmemsave) while the phone is stopped, walks NuttX's heap
nodes (mm/mm_heap: an 8-byte header of the preceding node's size and this one's, bit 0 set when
allocated) and names each block that is a talloc chunk (Osmocom's allocations) by its talloc
name and its ancestors', read from the ELF.

  heapmap.py save NAME --elf ELF --out FILE      the heap and its address into FILE
  heapmap.py show FILE --elf ELF [--min BYTES]   the used and free blocks of at least BYTES
                                                 (default 16384) in address order
  heapmap.py diff A B --elf ELF [--min BYTES]    the used blocks in B that A doesn't have
"""
import argparse
import collections
import struct
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import emu  # noqa: E402

HEAP_STRUCT = 256  # more than struct mm_heap_s's start (lock, sizes, start and end pointers)
TC_HDR = 48  # talloc 2.5.0's struct talloc_chunk on a 32-bit target, aligned to 16
TC_NAME, TC_SIZE, TC_PARENT, TC_PREV = 28, 32, 12, 8


class Elf:
    def __init__(self, path):
        self.path = path
        out = subprocess.run(['arm-none-eabi-nm', path], check=True, capture_output=True,
                             text=True).stdout
        self.syms = {}
        for line in out.splitlines():
            f = line.split()
            if len(f) == 3:
                self.syms.setdefault(f[2], int(f[0], 16))
        self.sections = []
        out = subprocess.run(['arm-none-eabi-objdump', '-h', path], check=True,
                             capture_output=True, text=True).stdout
        for line in out.splitlines():
            f = line.split()
            if len(f) >= 7 and f[0].isdigit():
                self.sections.append((f[1], int(f[3], 16), int(f[2], 16), int(f[5], 16)))
        self.data = Path(path).read_bytes()

    def string(self, addr):
        """A NUL-terminated string at a load address in the ELF's initialised sections."""
        for _name, vma, size, off in self.sections:
            if vma <= addr < vma + size and off:
                end = self.data.find(b'\0', off + addr - vma, off + size)
                if end < 0 or end - (off + addr - vma) > 80:
                    return None
                s = self.data[off + addr - vma:end]
                try:
                    text = s.decode()
                except UnicodeDecodeError:
                    return None
                return text if text.isprintable() else None
        return None


def pmemsave(name, addr, size, path):
    path.unlink(missing_ok=True)
    out = emu.monitor(name, f'pmemsave 0x{addr:x} {size} "{path}"', 60)
    for _ in range(600):
        if path.exists() and path.stat().st_size == size:
            return path.read_bytes()
        time.sleep(0.1)
    raise SystemExit(f'heapmap: pmemsave failed: {out!r}')


def cmd_save(a):
    elf = Elf(a.elf)
    out = Path(a.out).resolve()
    tmp = out.with_suffix('.part')
    emu.monitor(a.name, 'stop')
    try:
        heap = struct.unpack('<I', pmemsave(a.name, elf.syms['g_mmheap'], 4, tmp))[0]
        words = struct.unpack(f'<{HEAP_STRUCT // 4}I', pmemsave(a.name, heap, HEAP_STRUCT, tmp))
        # mm_heapsize, mm_maxused, mm_curused, mm_heapstart[0], mm_heapend[0] follow the lock.
        for i in range(len(words) - 4):
            start, end = words[i + 3], words[i + 4]
            if start < end and end - start + 2 * 8 >= words[i] >= end - start > 0x10000:
                break
        else:
            raise SystemExit('heapmap: no heap start and end in struct mm_heap_s')
        mem = pmemsave(a.name, start, end - start + 8, tmp)
    finally:
        emu.monitor(a.name, 'cont')
        tmp.unlink(missing_ok=True)
    out.write_bytes(struct.pack('<II', start, end) + mem)
    print(f'heapmap: {out}: heap 0x{start:08x}-0x{end:08x}', flush=True)


def walk(path):
    raw = Path(path).read_bytes()
    start, end = struct.unpack_from('<II', raw)
    mem = raw[8:]
    nodes, off = [], 0
    while start + off < end:
        size_word = struct.unpack_from('<I', mem, off + 4)[0]
        size = size_word & ~3
        if size < 8 or off + size > len(mem):
            raise SystemExit(f'heapmap: bad node at 0x{start + off:08x}: size 0x{size_word:x}')
        nodes.append((start + off, size, bool(size_word & 1)))
        off += size
    return start, mem, nodes


def namer(elf, start, mem, nodes):
    """talloc names: a chunk header right at the start of a used block, its magic the most
    common header word among the blocks; the name, then its ancestors' (a parent is linked from
    its first child only, so each step walks back through prev first)."""
    def word(addr, at):
        o = addr - start + at
        return struct.unpack_from('<I', mem, o)[0] if 0 <= o <= len(mem) - 4 else 0

    def in_heap(tc):
        return 0 <= tc - start <= len(mem) - TC_HDR

    flags = collections.Counter(word(a, 8) & ~0xF for a, s, used in nodes
                                if used and s >= 8 + TC_HDR)
    magic = flags.most_common(1)[0][0] if flags else None

    def chunk_name(tc):
        if not in_heap(tc):
            return f'@{tc:08x}'
        n = word(tc, TC_NAME)
        s = elf.string(n)
        if s is None and in_heap(n):
            o = n - start
            e = mem.find(b'\0', o, o + 80)
            s = mem[o:e].decode(errors='replace') if e > o else None
        return s or f'@{n:08x}'

    def name(addr):
        tc = addr + 8
        f = word(tc, 0)
        if magic is None or not in_heap(tc) or (f & ~0xF) != magic or f & 1:
            return None
        names = [f'{chunk_name(tc)} [{word(tc, TC_SIZE)}]']
        cur = tc
        for _ in range(8):
            first = cur
            for _ in range(100000):
                prev = word(first, TC_PREV)
                if not in_heap(prev):
                    break
                first = prev
            parent = word(first, TC_PARENT)
            if not parent:
                break
            names.append(chunk_name(parent))
            if not in_heap(parent):
                break
            cur = parent
        return ' < '.join(names)

    return name


def cmd_show(a):
    elf = Elf(a.elf)
    start, mem, nodes = walk(a.file)
    name = namer(elf, start, mem, nodes)
    used = sum(s for _, s, u in nodes if u)
    free = [s for _, s, u in nodes if not u]
    print(f'heap 0x{start:08x}+{len(mem)}: used {used} free {sum(free)} largest '
          f'{max(free, default=0)} in {len(free)} free blocks, {len(nodes) - len(free)} used')
    small = 0  # used and free blocks under --min between two listed ones
    for addr, size, u in nodes:
        if size < a.min:
            small += size
            continue
        if small:
            print(f'  {"":10} {small:>9} in smaller blocks')
            small = 0
        print(f'  0x{addr:08x} {size:>9} {"used " + (name(addr) or "") if u else "FREE"}')
    if small:
        print(f'  {"":10} {small:>9} in smaller blocks')


def cmd_diff(a):
    elf = Elf(a.elf)
    _, _, na = walk(a.a)
    start, mem, nb = walk(a.b)
    name = namer(elf, start, mem, nb)
    before = {(addr, size) for addr, size, u in na if u}
    new = [(addr, size) for addr, size, u in nb if u and (addr, size) not in before]
    total = sum(s for _, s in new)
    print(f'{len(new)} used blocks in {a.b} not in {a.a}, {total} bytes:')
    by_name = collections.Counter()
    for addr, size in new:
        n = name(addr) or ''
        by_name[n.split(' [')[0] if n else '(not talloc)'] += size
        if size >= a.min:
            print(f'  0x{addr:08x} {size:>9} {n}')
    print('by name:')
    for n, s in by_name.most_common(25):
        print(f'  {s:>9} {n}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest='cmd', required=True)
    sp = sub.add_parser('save')
    sp.add_argument('name')
    sp.add_argument('--elf', required=True)
    sp.add_argument('--out', required=True)
    sp.set_defaults(func=cmd_save)
    sp = sub.add_parser('show')
    sp.add_argument('file')
    sp.add_argument('--elf', required=True)
    sp.add_argument('--min', type=int, default=16384)
    sp.set_defaults(func=cmd_show)
    sp = sub.add_parser('diff')
    sp.add_argument('a')
    sp.add_argument('b')
    sp.add_argument('--elf', required=True)
    sp.add_argument('--min', type=int, default=4096)
    sp.set_defaults(func=cmd_diff)
    a = p.parse_args()
    a.func(a)


if __name__ == '__main__':
    main()
