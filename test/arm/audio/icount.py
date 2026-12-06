#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Counts the guest instructions qemu-arm executes, from its -d in_asm,exec,nochain log.

  icount.py LOG [START END]

LOG is usually a FIFO that qemu-arm writes to. Every translated block is listed once by
in_asm: its address, then its code, disassembled or (qemu without a disassembler) as
"OBJD-T: <hex>" lines, 4 bytes per instruction in ARM mode. Every execution of a block logs a
"Trace" line with its address. With START and END (hex), only blocks inside [START, END) are counted as well, so the
decoder's share can be told from the harness's. Prints JSON: total and in-range counts.
"""
import json
import re
import sys

TRACE = re.compile(rb"^Trace \d+: 0x[0-9a-f]+ \[[0-9a-f]+/([0-9a-f]+)/")
START = re.compile(rb"^0x([0-9a-f]+):")
OBJD = re.compile(rb"^OBJD-[A-Z]: ([0-9a-f]+)")


def main():
    lo = int(sys.argv[2], 16) if len(sys.argv) > 3 else 0
    hi = int(sys.argv[3], 16) if len(sys.argv) > 3 else 1 << 64
    size = {}
    block, n = None, 0
    total = ranged = 0
    with open(sys.argv[1], "rb", buffering=1 << 20) as f:
        for line in f:
            if line.startswith(b"Trace"):
                m = TRACE.match(line)
                if m:
                    pc = int(m.group(1), 16)
                    k = size.get(pc, 0)
                    total += k
                    if lo <= pc < hi:
                        ranged += k
                continue
            m = START.match(line)
            if m:
                if block is None:
                    block = int(m.group(1), 16)
                if line.rstrip().endswith(b":"):
                    continue  # raw bytes follow
                n += 1
                continue
            m = OBJD.match(line)
            if m:
                n += len(m.group(1)) // 8
            elif (line.startswith(b"---") or not line.strip()) and block is not None:
                size[block] = n
                block, n = None, 0
    print(json.dumps({"instructions": total, "in_range": ranged, "blocks": len(size)}))


if __name__ == "__main__":
    main()
