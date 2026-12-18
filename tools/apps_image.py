# SPDX-License-Identifier: MIT
"""The apps-area image (D111): the second file a phone's install writes, after the core image.

It covers the apps area from its first span's start to its last span's end as one file, so a
flasher writes it in one go: the spans erased (a fresh apps store), and between them what the
phone's flash holds there once installed (on the NewSGold the stock region and the erased crash
log, from fw89img build-flash's output). The core image never reaches the apps area: on the EL71
and E71, whose image may run past the fw region, the first span starts at the erase block after
the image's end (tools/fw89img/src/board.ts appsSpans, os/nuttx/boards/pmb887x/src/fw89_apps_area.c).
"""

import sys
from pathlib import Path


def apps_spans(flashmap, image_size):
    """The apps area of a board's flashmap.json for an image of IMAGE_SIZE bytes: [(start, size)],
    CPU addresses, in address order."""
    flash = flashmap['flash']
    fw = next(r for r in flash['region'] if r['kind'] == 'fw')
    block = flash['block']
    end = fw['start'] + -(-image_size // block) * block
    spans = []
    for r in sorted((r for r in flash['region'] if r['kind'] == 'apps'), key=lambda r: r['start']):
        start = r['start']
        if start < end and fw['start'] < start + r['size']:
            if not flash.get('image_into_apps') or start != fw['start'] + fw['size']:
                raise ValueError(f'the image ({image_size} bytes) runs into the apps region at {start:#010x}')
            start = end
        if start < r['start'] + r['size']:
            spans.append((start, r['start'] + r['size'] - start))
    return spans


# Read-while-write partition size of the board's flash where its apps area lies
# (doc/hw/nor-flash.md facts 1 and 2; the E71 and S68 use the EL71's and S75's chips).
PARTITION = {'el71': 0x800000, 'e71': 0x800000, 's75': 0x200000, 's68': 0x200000}


def apps_pieces(spans, partition):
    """SPANS cut at PARTITION boundaries as the phone cuts them (fw89_apps_flash.c): [(start,
    size, writable)]. A piece is writable at run time when its whole partition is apps area;
    else only the flasher fills it (its partition also holds what FW89 reads: the stock region,
    the crash log or the image's tail)."""
    def covered(a, b):
        return sum(max(0, min(b, s + n) - max(a, s)) for s, n in spans) == b - a
    out = []
    for start, size in sorted(spans):
        a = start
        while a < start + size:
            pstart = a - a % partition
            end = min(pstart + partition, start + size)
            w = covered(pstart, pstart + partition)
            if out and out[-1][0] + out[-1][1] == a and out[-1][2] == w:
                out[-1] = (out[-1][0], end - out[-1][0], w)
            else:
                out.append((a, end - a, w))
            a = end
    return out


def apps_area_image(spans, out_path, packages=(), *, flash=None, flash_base=0xA0000000,
                    core=None, partition=None, block=None, shift=0):
    """Writes the apps-area image of SPANS ([(start, size)], CPU addresses) to OUT_PATH and returns
    (its start address, its bytes). FLASH (the whole flash's bytes from FLASH_BASE) supplies the
    bytes between the spans; without it they are erased. PACKAGES (.elf or .pkg89 paths) are
    installed with lib/appstore (tools/appstore/appstore.py) for CORE (the text of
    appstore.core_description), flasher-only pieces first so the run-time space stays free;
    PARTITION and BLOCK are the flash's. SHIFT (tests) links them for another core, as a core
    update leaves them: the phone relinks them on its first start."""
    if not spans:
        raise ValueError('no apps area')
    spans = sorted(spans)
    start, end = spans[0][0], spans[-1][0] + spans[-1][1]
    if flash is None:
        data = bytearray(b'\xff' * (end - start))
    else:
        if start < flash_base or end > flash_base + len(flash):
            raise ValueError(f'the apps area {start:#010x}-{end:#010x} lies outside the flash')
        data = bytearray(flash[start - flash_base:end - flash_base])
    for s, size in spans:
        if s < start or size <= 0:
            raise ValueError(f'bad apps span {s:#010x}+{size:#x}')
        data[s - start:s - start + size] = b'\xff' * size
    if packages:
        sys.path.insert(0, str(Path(__file__).resolve().parent / 'appstore'))
        import appstore
        pieces = apps_pieces(spans, partition)
        order = [p for p in pieces if not p[2]] + [p for p in pieces if p[2]]
        print(appstore.install(data, start, [(a, n, block, False) for a, n, _ in order], core,
                               packages, shift=shift), end='')
    Path(out_path).write_bytes(data)
    return start, bytes(data)
