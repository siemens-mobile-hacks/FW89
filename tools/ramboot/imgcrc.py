#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Page CRCs of a RAM-boot payload, which FW89 checks at start (doc/ramboot.md, "Image check").

  imgcrc.py check PAYLOAD        verify a payload's table on the host (exit 1 if a page differs)
  imgcrc.py explain PAYLOAD LOG  read a phone's "imgcheck:" report against the payload it was
                                 loaded from: each bad page, and the first differing word of
                                 every dumped block, with the payload's word next to it

The layout (hal/src/boot/imgcheck.h): a descriptor at 0x84 (magic "ICRC", the table's offset,
the page count, the page and block shifts), and after the loaded image, inside the header's image
size, the CRC-32 of every 4 KiB page, the low 16 bits of the CRC-32 of every 256-byte block of
each page, and the CRC-32 of those two arrays; then the same bytes again (the descriptor's copy
count, 2), so that one damaged copy can't hide the rest. Page 0 and its first block are computed
with the header's SHA-256 field (0x64-0x83) zeroed, as the SHA-256 itself is.
"""

import re
import struct
import sys
import zlib
from pathlib import Path

DESC = 0x84
MAGIC = 0x43524349  # "ICRC"
PAGE_SHIFT, BLOCK_SHIFT = 12, 8
PAGE, BLOCK = 1 << PAGE_SHIFT, 1 << BLOCK_SHIFT
BLOCKS = PAGE // BLOCK
SHA = slice(0x64, 0x84)
SIZE = 0x5C
COPIES = 2


def table_size(covered):
    pages = -(-covered // PAGE)
    return pages * (4 + 2 * BLOCKS) + 4


def _zero_sha(image):
    view = bytearray(image[:PAGE])
    view[SHA] = bytes(32)
    return bytes(view) + bytes(image[PAGE:])


def page_table(image, covered):
    """(page CRCs, block checks) of image[:covered], the SHA-256 field read as zeros."""
    data = _zero_sha(image[:covered])
    crcs, blocks = [], []
    for start in range(0, covered, PAGE):
        page = data[start:start + PAGE]
        crcs.append(zlib.crc32(page))
        checks = [zlib.crc32(page[b:b + BLOCK]) & 0xFFFF for b in range(0, len(page), BLOCK)]
        blocks.append(checks + [0xFFFF] * (BLOCKS - len(checks)))
    return crcs, blocks


def add_table(image):
    """Appends the table to a payload whose header fields are set but whose SHA-256 field is still
    zero, and fills in the descriptor and the image size. Returns the new payload (SHA-256 still
    zero: the caller computes it last)."""
    image = bytearray(image)
    covered = len(image)
    if covered & 3 or covered < 0x100:
        raise ValueError(f'payload length {covered:#x}: not a multiple of 4 above the header')
    if image[DESC:DESC + 16] != b'\xff' * 16:
        raise ValueError('the descriptor slot at 0x84 is not erased')
    pages = -(-covered // PAGE)
    struct.pack_into('<IIIBBH', image, DESC, MAGIC, covered, pages, PAGE_SHIFT, BLOCK_SHIFT, COPIES)
    struct.pack_into('<I', image, SIZE, covered + COPIES * table_size(covered))
    crcs, blocks = page_table(image, covered)
    table = struct.pack(f'<{pages}I', *crcs)
    table += b''.join(struct.pack(f'<{BLOCKS}H', *b) for b in blocks)
    table += struct.pack('<I', zlib.crc32(table))
    image += table * COPIES
    assert len(image) == struct.unpack_from('<I', image, SIZE)[0]
    return bytes(image)


def read_table(payload):
    """(covered, page CRCs, block checks) from a payload's descriptor and the first table copy
    whose CRC holds, or None without a table. Raises ValueError when no copy is good."""
    magic, covered, pages, ps, bs, copies = struct.unpack_from('<IIIBBH', payload, DESC)
    if magic != MAGIC:
        if payload[DESC:DESC + 16] == b'\xff' * 16:
            return None
        raise ValueError(f'descriptor magic {magic:#010x}')
    copies = copies or 1
    if (ps, bs) != (PAGE_SHIFT, BLOCK_SHIFT) or copies > 2 or pages != -(-covered // PAGE):
        raise ValueError('descriptor fields')
    size = table_size(covered)
    end = covered + copies * size
    if end > len(payload) or struct.unpack_from('<I', payload, SIZE)[0] != end:
        raise ValueError('table end and image size disagree')
    for c in range(copies):
        start = covered + c * size
        body = payload[start:start + size - 4]
        if zlib.crc32(body) == struct.unpack_from('<I', payload, start + size - 4)[0]:
            break
    else:
        raise ValueError('table CRC')
    crcs = list(struct.unpack_from(f'<{pages}I', body))
    blocks = [list(struct.unpack_from(f'<{BLOCKS}H', body, 4 * pages + 2 * BLOCKS * k))
              for k in range(pages)]
    return covered, crcs, blocks


def bad_pages(payload, image=None):
    """Pages of `image` (default: the payload itself) that differ from the payload's table."""
    covered, want, _ = read_table(payload)
    got, _ = page_table(image if image is not None else payload, covered)
    return [k for k, (g, w) in enumerate(zip(got, want)) if g != w]


DUMP = re.compile(r'imgcheck: ([ab]) \+([0-9a-f]{8}):((?: [0-9a-f]{8})+)')
PAGE_LINE = re.compile(r'imgcheck: ([ab]) page \+([0-9a-f]{8}) crc ([0-9a-f]{8}) want ([0-9a-f]{8})'
                       r'(?: from ([0-9a-f]{8}))?(?:: (.*))?')


def explain(payload, log_text):
    """Lines describing a phone's report against the payload it was loaded from."""
    out, found = [], set()
    for line in log_text.splitlines():
        m = PAGE_LINE.search(line)
        if m:
            off = int(m.group(2), 16)
            src = f', read into {m.group(5)}' if m.group(5) else ''
            what = f': {m.group(6)}' if m.group(6) else ''
            out.append(f'check {m.group(1)}: page {off:#010x} (SDRAM {0xA8000000 + off:#010x}{src}) '
                       f'crc {m.group(3)}, the payload\'s {m.group(4)}{what}')
            continue
        m = DUMP.search(line)
        if not m:
            continue
        off = int(m.group(2), 16)
        page = (m.group(1), off >> PAGE_SHIFT)
        if page in found:
            continue
        words = [int(w, 16) for w in m.group(3).split()]
        for i, got in enumerate(words):
            a = off + 4 * i
            want = struct.unpack_from('<I', payload, a)[0] if a + 4 <= len(payload) else None
            if got != want:
                out.append(f'check {m.group(1)}: first differing word in the dump at {a:#010x} '
                           f'(SDRAM {0xA8000000 + a:#010x}): {got:08x}, the payload has '
                           f'{"none" if want is None else f"{want:08x}"}')
                found.add(page)
                break
    return out


def main():
    if len(sys.argv) == 3 and sys.argv[1] == 'check':
        payload = Path(sys.argv[2]).read_bytes()
        t = read_table(payload)
        if t is None:
            sys.exit(f'{sys.argv[2]}: no page CRC table')
        bad = bad_pages(payload)
        print(f'{sys.argv[2]}: {len(t[1])} pages, {t[0]} bytes, '
              f'{"ok" if not bad else f"{len(bad)} differ: " + " ".join(f"{k << PAGE_SHIFT:#x}" for k in bad)}')
        sys.exit(1 if bad else 0)
    if len(sys.argv) == 4 and sys.argv[1] == 'explain':
        lines = explain(Path(sys.argv[2]).read_bytes(),
                        Path(sys.argv[3]).read_text(errors='replace'))
        print('\n'.join(lines) if lines else 'no imgcheck report in the log')
        return
    sys.exit(__doc__)


if __name__ == '__main__':
    main()
