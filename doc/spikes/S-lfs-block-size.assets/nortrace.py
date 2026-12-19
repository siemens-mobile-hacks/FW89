#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reads a pmb887x-emu NOR trace (emu.py start --trace 'FLASH*' --trace-time) and summarises the
program and erase traffic in FW89's data region, per phase.

  nortrace.py TRACE --board el71|s75 [--marks FILE] [--json OUT] [--whole]

MARKS is a JSON list of [name, byte offset into TRACE] in order (measure.py writes it): a phase
runs from its offset to the next one's. Per phase it prints: block erases (physical erase
commands and data blocks), buffered programs and bytes, how many distinct data blocks were erased
and the most any one was erased, and for the EL71 the M18 program-region check:

The EL71's M58PR512LE divides every 256 KiB block into 256 program regions of 1 KiB, each split
into 32 segments of 32 bytes with an 'A' half (bytes 0-15) and a 'B' half (bytes 16-31). A
region that gets any programmed bit in a 'B' half is in object mode: it can't be programmed
again until its block is erased, and a buffered program into it must start on the region's
first byte. A region programmed in 'A' halves only is in control mode and takes further
programs there, but no 'B' half data (ST datasheet M58PR256LE/512LE/001LE, sections 4.7, 4.9,
5.1, 5.2). The emulator didn't enforce this when this spike ran (doc/emu-gaps/README.md, "Fixed upstream"),
so this script replays the rules on the trace and counts the programs a real chip would refuse
(SR4 with SR8 or SR9).
"""
import argparse
import collections
import json
import re

BOARDS = {
    # data region (CPU addresses), littlefs block, chips: trace name -> CPU address of offset 0
    # (the emulator prints every chip's offsets from the start of the flash window)
    'el71': dict(start=0xA1800000, size=0x2740000, block=0x40000, m18=True,
                 chips={'FLASH0': 0xA0000000}),
    's75': dict(start=0xA1800000, size=0x27A0000, block=0x20000, m18=False,
                chips={'FLASH0': 0xA0000000, 'FLASH1': 0xA0000000}),
}

LINE = re.compile(rb'^\[\s*([\d.]+)\] \[(FLASH\d)\]: <\d+> (.*)$')
WORD = re.compile(rb'program word \[([24])\]: ([0-9A-F]+) to ([0-9A-F]+)')
SINGLE = re.compile(rb'program single word \[2\]: ([0-9A-F]+) to ([0-9A-F]+)')
ERASE = re.compile(rb'confirm erase block ([0-9A-F]+)\.\.\.([0-9A-F]+)')
BUF = re.compile(rb'buffered program (\d+) words')
REGION = 1024


class Phase:
    def __init__(self, name):
        self.name = name
        self.erases = 0          # physical erase commands in the data region
        self.erase_kib = 0
        self.block_erases = collections.Counter()  # data block -> erases (any part of it)
        self.programs = 0
        self.prog_bytes = 0
        self.prog_sizes = collections.Counter()
        self.words = 0           # of programs: single-word programs (0x41/0x40)
        self.outside = 0         # programs or erases outside the data region
        self.m18 = collections.Counter()

    def summary(self, blocks):
        most = max(self.block_erases.values()) if self.block_erases else 0
        d = dict(phase=self.name, erase_cmds=self.erases, erased_kib=self.erase_kib,
                 data_blocks_erased=sum(self.block_erases.values()),
                 distinct_blocks=len(self.block_erases), most_per_block=most,
                 programs=self.programs, word_programs=self.words, prog_bytes=self.prog_bytes,
                 outside=self.outside,
                 median_program=sorted(self.prog_sizes.elements())[self.programs // 2]
                 if self.programs else 0)
        if self.m18 is not None:
            d['m18'] = dict(self.m18)
        return d


def analyse(path, board, marks, whole=False):
    b = dict(BOARDS[board])
    if whole:
        b.update(start=0xA0000000, size=0x4000000)
    end = b['start'] + b['size']
    data = open(path, 'rb').read()
    marks = marks or [['all', 0]]
    bounds = [(name, off, marks[i + 1][1] if i + 1 < len(marks) else len(data))
              for i, (name, off) in enumerate(marks)]
    phases = []
    region_mode = {}  # 1 KiB region CPU address -> 'control' | 'object'
    pending = None    # (cpu start, words [(addr, value)]) of a buffered program being listed

    def finish_program(ph):
        nonlocal pending
        if not pending:
            return
        chip_words = pending
        pending = None
        start = chip_words[0][0]
        nbytes = 2 * len(chip_words)
        if not (b['start'] <= start < end):
            ph.outside += 1
            return
        ph.programs += 1
        ph.prog_bytes += nbytes
        ph.prog_sizes[nbytes] += 1
        if not b['m18']:
            return
        region = start & ~(REGION - 1)
        bhalf = any(a & 0x10 and v != 0xFFFF for a, v in chip_words)
        mode = region_mode.get(region)
        if mode == 'object':
            ph.m18['program into an object-mode region'] += 1
        elif bhalf and mode == 'control':
            ph.m18['B-half data into a control-mode region'] += 1
        elif bhalf:
            if start != region:
                ph.m18['object-mode program not starting at the region'] += 1
            region_mode[region] = 'object'
        else:
            region_mode.setdefault(region, 'control')
            ph.m18['control-mode program (A halves only)'] += 1
        if bhalf and mode is None and start == region:
            ph.m18['first program of a region, object mode, aligned'] += 1

    def single_word(ph, addr, value):
        """A word program (0x41): control mode only (datasheet section 4.7)."""
        if not (b['start'] <= addr < end):
            ph.outside += 1
            return
        ph.programs += 1
        ph.prog_bytes += 2
        ph.prog_sizes[2] += 1
        ph.words += 1
        if not b['m18']:
            return
        region = addr & ~(REGION - 1)
        mode = region_mode.get(region)
        if mode == 'object':
            ph.m18['word program into an object-mode region'] += 1
        elif addr & 0x10 and value != 0xFFFF:
            ph.m18['word program with B-half data'] += 1
        else:
            region_mode.setdefault(region, 'control')
            ph.m18['control-mode program (A halves only)'] += 1

    for name, lo, hi in bounds:
        ph = Phase(name)
        if not b['m18']:
            ph.m18 = None
        for raw in data[lo:hi].split(b'\n'):
            m = LINE.match(raw)
            if not m or m.group(2).decode() not in b['chips']:
                continue
            base = b['chips'][m.group(2).decode()]
            msg = m.group(3)
            w = WORD.match(msg)
            if w:
                if pending is not None:
                    addr, value = base + int(w.group(3), 16), int(w.group(2), 16)
                    pending.append((addr, value & 0xFFFF))
                    if w.group(1) == b'4':
                        pending.append((addr + 2, value >> 16))
                continue
            w = SINGLE.match(msg)
            if w:
                finish_program(ph)
                single_word(ph, base + int(w.group(2), 16), int(w.group(1), 16))
                continue
            if BUF.match(msg):
                finish_program(ph)
                pending = []
                continue
            if pending is not None and not msg.startswith(b'program word'):
                if msg.startswith(b'buffered program finished') or msg.startswith(b'confirm'):
                    finish_program(ph)
            e = ERASE.match(msg)
            if e:
                lo_a, hi_a = base + int(e.group(1), 16), base + int(e.group(2), 16)
                if not (b['start'] <= lo_a < end):
                    ph.outside += 1
                    continue
                ph.erases += 1
                ph.erase_kib += (hi_a - lo_a + 1) // 1024
                if (lo_a - b['start']) % b['block'] == 0:
                    ph.block_erases[(lo_a - b['start']) // b['block']] += 1
                for r in range(lo_a, hi_a + 1, REGION):
                    region_mode.pop(r, None)
        finish_program(ph)
        phases.append(ph)
    return phases


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('trace')
    ap.add_argument('--board', required=True, choices=BOARDS)
    ap.add_argument('--marks')
    ap.add_argument('--json')
    ap.add_argument('--whole', action='store_true',
                    help='the whole flash, not only the data region (stock-firmware traces)')
    a = ap.parse_args()
    marks = json.load(open(a.marks)) if a.marks else None
    b = BOARDS[a.board]
    phases = analyse(a.trace, a.board, marks, a.whole)
    out = [p.summary(b['size'] // b['block']) for p in phases]
    for d in out:
        print(json.dumps(d))
    if a.json:
        json.dump(out, open(a.json, 'w'), indent=1)


if __name__ == '__main__':
    main()
