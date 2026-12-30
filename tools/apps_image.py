# SPDX-License-Identifier: MIT
"""The apps-area files (D111): what a phone's install writes after the core image.

One file per contiguous run of the apps area, erased (a fresh apps store) or holding the packages
preinstalled. A file never covers anything else. It ends after the last block in use, but never
below apps_min (D154), up to where the phone looks for the file's stamp. Since flash map 5 the
NewSGold apps area is one run, so one file: its two apps regions touch. The core image never reaches
the apps area: on the EL71 and E71, whose image may run past the fw region, the first span starts at
the erase block after the image's end (tools/fw89img/src/board.ts appsSpans,
os/nuttx/boards/pmb887x/src/fw89_apps_area.c).
"""

import sys
from pathlib import Path


def apps_spans(flashmap, image_size):
    """The part of the apps area PC files may hold, of a board's flashmap.json for an image of
    IMAGE_SIZE bytes: [(start, size)], CPU addresses, in address order. It ends at the default
    place of the phone's /data (D154), below every stock volume."""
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
        top = r['start'] + r['size']
        if start < top:
            spans.append((start, top - start))
    return spans


# Read-while-write partition size of the board's flash where its apps area lies
# (doc/hw/nor-flash.md facts 1 and 2; the E71 and S68 have the EL71's chip, the
# C81 the S75's, doc/architecture.md).
PARTITION = {'el71': 0x800000, 'e71': 0x800000, 's75': 0x200000, 's68': 0x800000, 'c81': 0x200000}


def apps_pieces(spans, partition):
    """SPANS cut at PARTITION boundaries as the phone cuts them (fw89_apps_flash.c): [(start,
    size, writable)]. A piece is writable at run time when its partition holds only apps area;
    else only the flasher fills it (its partition also holds code)."""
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


def apps_runs(spans):
    """SPANS merged where they touch: [(start, size)], one per apps-area file."""
    runs = []
    for s, n in sorted(spans):
        if n <= 0 or (runs and s < runs[-1][0] + runs[-1][1]):
            raise ValueError(f'bad apps span {s:#010x}+{n:#x}')
        if runs and runs[-1][0] + runs[-1][1] == s:
            runs[-1] = (runs[-1][0], runs[-1][1] + n)
        else:
            runs.append((s, n))
    return runs


def file_name(pattern, n, start, flash_base=0xA0000000):
    """PATTERN with {n} (the file's number, from 1) and {from} (its flash offset in 64 KiB, four
    hex digits, as in a Flasher file name) filled in."""
    return pattern.format(n=n, **{'from': f'{(start - flash_base) >> 16:04X}'})


def apps_area_image(spans, out, packages=(), *, flash=None, flash_base=0xA0000000,
                    core=None, partition=None, block=None, shift=0, least=0):
    """Writes the apps-area files of SPANS ([(start, size)], CPU addresses), one per run
    (apps_runs), to OUT(n, start) -> path, and returns [(start, bytes, path)] in address order.
    PACKAGES (.elf, .so or .pkg89 paths) are installed with lib/appstore (tools/appstore/appstore.py)
    for CORE (the text of appstore.core_description), flasher-only pieces first so the run-time
    space stays free; PARTITION and BLOCK are the flash's. SHIFT (tests) links them for another
    core, as a core update leaves them: the phone relinks them on its first start. A file ends
    after the last BLOCK in use, at the address LEAST at the earliest. FLASH (the whole flash's
    bytes from FLASH_BASE) only bounds the area: no byte of it is written."""
    if not spans:
        raise ValueError('no apps area')
    runs = apps_runs(spans)
    start, end = runs[0][0], runs[-1][0] + runs[-1][1]
    if flash is not None and (start < flash_base or end > flash_base + len(flash)):
        raise ValueError(f'the apps area {start:#010x}-{end:#010x} lies outside the flash')
    # The store's view: the runs erased, the gaps between them never read nor written.
    data = bytearray(b'\xff' * (end - start))
    if packages:
        sys.path.insert(0, str(Path(__file__).resolve().parent / 'appstore'))
        import appstore
        pieces = apps_pieces(runs, partition)
        order = [p for p in pieces if not p[2]] + [p for p in pieces if p[2]]
        print(appstore.install(data, start, [(a, n, block, False) for a, n, _ in order], core,
                               packages, shift=shift, managed=True), end='')
    files = []
    for i, (s, n) in enumerate(runs, 1):
        path = Path(out(i, s))
        chunk = bytes(data[s - start:s - start + n])
        if block:
            used = -(-len(chunk.rstrip(b'\xff')) // block) * block
            chunk = chunk[:min(n, max(used, least - s, block))]
        path.write_bytes(chunk)
        files.append((s, chunk, path))
    return files
