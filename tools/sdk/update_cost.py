# SPDX-License-Identifier: MIT
"""Estimate the on-phone updater's work for successive firmware binaries."""
import argparse
import collections
from dataclasses import dataclass
import os
from pathlib import Path
import re
import shutil
import subprocess


# os/updater/plan.h and main.c. The last block can also contain bytes outside the image.
@dataclass
class Cost:
    blocks: int = 0
    touched: int = 0
    changed: int = 0
    erased: int = 0
    written: int = 0
    programmed: int = 0
    quiet: int = 0

    def summary(self):
        return (f'{self.touched} of {self.blocks} blocks, {self.quiet} of them with under 4 KiB '
                f'of changes, {self.changed} changed bytes, {self.erased} erases, '
                f'{self.written} update bytes counted as written, '
                f'{self.programmed} bytes programmed (assuming blank outside images)')


def ranges(path):
    """Input sections in the final GNU ld map, at flash load offsets including RAM initializers."""
    output = re.compile(r'^(\.\w+)\s+0x(\w+)\s+0x\w+(?: load address 0x(\w+))?')
    item = re.compile(r'^ (\.\S+)\s+0x(\w+)\s+0x(\w+) (\S+)')
    base = delta = None
    pending = ''
    with path.open(errors='replace') as f:
        for line in f:
            if line.startswith('Linker script and memory map'):
                break
        for line in f:
            if line.startswith('.'):
                delta = None
                m = output.match(line)
                if m and m[1] in ('.text', '.sdram_text', '.data'):
                    vma = int(m[2], 16)
                    if m[1] == '.text':
                        base = vma
                    if base is not None:
                        delta = int(m[3] or m[2], 16) - vma - base
            if delta is None:
                continue
            m = item.match(pending + line)
            pending = line.rstrip() if line.startswith(' .') and len(line.split()) == 1 else ''
            if m and int(m[3], 16):
                start = int(m[2], 16) + delta
                yield start, start + int(m[3], 16), f'{Path(m[4]).name} {m[1]}'


def owners(start, x, y, sections):
    counts = collections.Counter()
    at = 0
    for lo, hi, name in sections:
        if hi <= start or lo >= start + len(y):
            continue
        left, right = max(at, lo - start), min(len(y), hi - start)
        counts['other'] += differences(x[at:left], y[at:left])
        counts[name] += differences(x[left:right], y[left:right])
        at = max(at, right)
    counts['other'] += differences(x[at:], y[at:])
    return ', '.join(f'{k} ({n})' for k, n in counts.most_common() if n)


def differences(x, y):
    return 0 if x == y else sum(p != q for p, q in zip(x, y))


def measure(old, new, block=None, buffer=None, detail=False, sections=(), cost=None):
    if cost is None:
        cost = Cost()
    if block is None:
        block = 0x40000 if new[0x54:0x5b] == b'240x320' else 0x20000
    if buffer is None:
        buffer = 1024 if block == 0x40000 else 64
    if min(buffer, block) <= 0 or block % buffer:
        raise ValueError('block must be a positive multiple of the write buffer')
    # SGOLD's .upd89 covers Start and the body, excluding the large gap in the flat .img.
    flat = new[0xe0:0xe4] == b'STRT' and new[0x7c00e0:0x7c00e4] == b'BODY'
    if flat:
        measure(old[:0x20000], new[:0x20000], block, buffer, detail, cost=cost)
        old, new = old[0x7c0000:], new[0x7c0000:]
    blank = b'\xff' * buffer
    for start in range(0, len(new), block):
        cost.blocks += 1
        y = new[start:start + block]
        x = old[start:start + len(y)].ljust(len(y), b'\xff')
        if x == y:
            continue
        n = differences(x, y)
        cost.touched += 1
        cost.quiet += n < 4096
        cost.changed += n
        cost.written += len(y)
        x = old[start:start + block].ljust(block, b'\xff')
        y += x[len(y):]
        dirty = [i for i in range(0, block, buffer) if x[i:i + buffer] != y[i:i + buffer]]
        erase = any(x[i:i + buffer] != blank for i in dirty)
        cost.erased += erase
        pieces = sum(y[i:i + buffer] != blank for i in range(0, block, buffer)) if erase else len(dirty)
        cost.programmed += pieces * buffer
        if detail:
            print(f'  {"body " if flat else ""}{start:#08x} {"erase" if erase else "program"} '
                  f'{n} changed, {pieces * buffer} programmed  {owners(start, x, y, sections)}')
    return cost


def report(paths, block=None, buffer=None, detail=False, show_total=False):
    total = Cost()
    for a, b in zip(paths, paths[1:]):
        path = b.with_suffix('.map')
        sections = sorted(ranges(path)) if detail and path.exists() else []
        print(f'{a} -> {b}')
        cost = measure(a.read_bytes(), b.read_bytes(), block, buffer, detail, sections)
        print(cost.summary())
        for field in vars(total):
            setattr(total, field, getattr(total, field) + getattr(cost, field))
    if show_total:
        print('Total', total.summary())
    return total


def compare_builds(builds, baseline, release=None, save=False):
    """On a branch, read main's last local save. Only save-layout.sh advances it."""
    if save:
        baseline.mkdir(parents=True, exist_ok=True)
    for build in builds:
        image = build / f'fw89-{build.name}.img'
        for folder in (baseline, release):
            if folder and (folder / image.name).is_file():
                report([folder / image.name, image])
        if save:
            temp = baseline / (image.name + '.new')
            shutil.copyfile(image, temp)
            temp.replace(baseline / image.name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('builds', nargs='+', type=Path)
    parser.add_argument('--save', action='store_true')
    args = parser.parse_args()
    common = subprocess.check_output(['git', 'rev-parse', '--path-format=absolute',
                                      '--git-common-dir'], text=True).strip()
    main = Path(common).parent
    release = os.environ.get('LAYOUT_RELEASE')
    compare_builds(args.builds, (Path.cwd() if args.save else main) / 'build/layout-main',
                   Path(release) if release else None, args.save)
