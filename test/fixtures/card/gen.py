#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generates memory-card fixtures for the card tests (test/emu/card_test.py, haltest --sdcard).

  gen.py dir OUTDIR                 OUTDIR/card/: the tree, for emu.py --sdcard DIR
  gen.py image OUT.img [--mib N]    an N MiB card image (default 128): an MBR with one FAT32
                                    partition at 1 MiB holding the same tree
  gen.py fsck IMG                   fsck.vfat -n on the image's partition; exit status of fsck
  gen.py get IMG PATH OUT           copies PATH out of the image's partition (mtools)

Every command that writes a tree also writes OUT/manifest.json (dir) or OUT.json (image): for
each file its path in the card, size, seed and CRC-32. File contents are the pseudo-random
stream of `fw89 fs write PATH SIZE SEED` (services/init/src/data_test.c), so the phone can check
a file with `fw89 fs check` as well as by checksum. The tree has long names, Cyrillic and CJK
names, deep directories, a directory of many files and a 4 MiB file for read throughput. In an
image, the names in SHORT_ONLY (two of them full-length 8.3 names) are plain 8.3 entries without
a long-name entry, as Windows stores them; `image` fails if mtools stored them otherwise.

Needs mkfs.vfat, fsck.vfat and mtools (doc/development.md). Nothing generated is committed.
"""

import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

PART_START = 2048  # sectors: the partition starts at 1 MiB, as on SD cards
SECTOR = 512
VOLUME_ID = '46573839'
LABEL = 'FW89CARD'
BENCH = 'bench.dat'
BENCH_SIZE = 4 << 20
SHORT_ONLY = ('readme.txt', 'fullname.dat', 'UPPERNAM.TXT')

# (path in the card, size, seed)
TREE = [
    ('readme.txt', 300, 1),
    ('fullname.dat', 1200, 11),
    ('UPPERNAM.TXT', 777, 12),
    ('Long file name with spaces and more than 64 characters in it, to need 6 entries.txt',
     1000, 2),
    ('Документы/Отчёт за декабрь.txt', 5000, 3),
    ('Документы/Фото/Ёлка на площади.dat', 70000, 4),
    ('音楽/日本語のファイル名.dat', 12345, 5),
    ('中文目录/文件.dat', 513, 6),
    ('Mixed Ünïcödé — 名前 и имя.txt', 4096, 7),
    ('deep/a/b/c/d/nested file.dat', 1, 8),
    ('empty.dat', 0, 9),
    (BENCH, BENCH_SIZE, 10),
] + [(f'many/file number {i:03d}.dat', 100 + i, 100 + i) for i in range(120)]


def stream(size, seed):
    """The bytes of data_test.c's write_file(): xorshift32 from seed * 2654435761 + 0x9E3779B9."""
    s = (seed * 2654435761 + 0x9E3779B9) & 0xFFFFFFFF
    out = bytearray(size)
    for i in range(size):
        s ^= (s << 13) & 0xFFFFFFFF
        s ^= s >> 17
        s ^= (s << 5) & 0xFFFFFFFF
        out[i] = s & 0xFF
    return bytes(out)


def write_tree(root):
    manifest = []
    for path, size, seed in TREE:
        data = stream(size, seed)
        dest = root / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        manifest.append({'path': path, 'size': size, 'seed': seed,
                         'crc32': f'{zlib.crc32(data):08X}'})
    return manifest


def run(cmd, **kw):
    env = dict(os.environ, LANG='C.UTF-8', LC_ALL='C.UTF-8', MTOOLS_SKIP_CHECK='1')
    return subprocess.run(cmd, check=True, env=env, **kw)


def mbr(total_sectors):
    """One FAT32 (LBA) partition from PART_START to the end."""
    sectors = total_sectors - PART_START
    entry = struct.pack('<B3sB3sII', 0, b'\xFE\xFF\xFF', 0x0C, b'\xFE\xFF\xFF', PART_START,
                        sectors)
    return bytes(446) + entry + bytes(48) + b'\x55\xAA'


def part_spec(img):
    return f'{img}@@{PART_START * SECTOR}'


def short_only(img):
    """Names in the image's root directory stored as 8.3 entries without a long-name entry, in
    the case their NT flags give."""
    with open(img, 'rb') as f:
        def read(sector, count=1):
            f.seek(PART_START * SECTOR + sector * bps)
            return f.read(count * bps)
        f.seek(PART_START * SECTOR)
        bpb = f.read(SECTOR)
        bps, spc, rsvd = struct.unpack_from('<HBH', bpb, 11)
        nfats, fatsz, cluster = bpb[16], *struct.unpack_from('<I4xI', bpb, 36)
        data = rsvd + nfats * fatsz
        entries = b''
        while cluster < 0x0FFFFFF8:
            entries += read(data + (cluster - 2) * spc, spc)
            fat = read(rsvd + cluster * 4 // bps)
            cluster = struct.unpack_from('<I', fat, cluster * 4 % bps)[0] & 0x0FFFFFFF
    names, lfn = set(), False
    for i in range(0, len(entries), 32):
        e = entries[i:i + 32]
        if e[0] == 0:
            break
        if e[0] == 0xE5:
            lfn = False
        elif e[11] == 0x0F:
            lfn = True
        else:
            if not lfn and not e[11] & 0x08:
                base, ext = e[:8].decode().rstrip(), e[8:11].decode().rstrip()
                base = base.lower() if e[12] & 0x08 else base
                ext = ext.lower() if e[12] & 0x10 else ext
                names.add(f'{base}.{ext}' if ext else base)
            lfn = False
    return names


def make_image(out, mib):
    # FAT32 wants 65525 clusters; the emulator takes at most 1 GiB as a standard-capacity card
    # (an SD card needs a power of two above that) and makes cards over 2 GiB high capacity.
    if not (64 <= mib <= 1024 or mib in (2048, 4096)):
        sys.exit('gen.py: the size must be 64 to 1024, 2048 or 4096 MiB')
    size = mib << 20
    with open(out, 'wb') as f:
        f.truncate(size)
        f.write(mbr(size // SECTOR))
    run(['mkfs.vfat', '-F', '32', '-S', str(SECTOR), '-s', '2', '-i', VOLUME_ID, '-n', LABEL,
         '--offset', str(PART_START), str(out), str((size - PART_START * SECTOR) // 1024)],
        stdout=subprocess.DEVNULL)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        manifest = write_tree(Path(tmp))
        names = sorted(p.name for p in Path(tmp).iterdir())
        run(['mcopy', '-s', '-i', part_spec(out)] + [str(Path(tmp) / n) for n in names] + ['::'])
    missing = set(SHORT_ONLY) - short_only(out)
    if missing:
        sys.exit(f'gen.py: mtools stored {sorted(missing)} with long-name entries; the card '
                 'tests need them as plain 8.3 entries')
    return manifest


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    d = sub.add_parser('dir')
    d.add_argument('out', type=Path)
    i = sub.add_parser('image')
    i.add_argument('out', type=Path)
    i.add_argument('--mib', type=int, default=128)
    f = sub.add_parser('fsck')
    f.add_argument('img', type=Path)
    g = sub.add_parser('get')
    g.add_argument('img', type=Path)
    g.add_argument('path')
    g.add_argument('out', type=Path)
    a = p.parse_args()

    if a.cmd == 'dir':
        card = a.out / 'card'
        shutil.rmtree(card, ignore_errors=True)
        card.mkdir(parents=True)
        (a.out / 'manifest.json').write_text(
                json.dumps(write_tree(card), ensure_ascii=False, indent=1) + '\n')
        print(card)
    elif a.cmd == 'image':
        a.out.parent.mkdir(parents=True, exist_ok=True)
        manifest = make_image(a.out, a.mib)
        a.out.with_suffix('.json').write_text(
                json.dumps(manifest, ensure_ascii=False, indent=1) + '\n')
        print(a.out)
    elif a.cmd == 'fsck':
        # fsck.vfat has no offset option: check a copy of the partition.
        with tempfile.TemporaryDirectory(dir=a.img.parent) as tmp:
            part = Path(tmp) / 'part.img'
            with open(a.img, 'rb') as src, open(part, 'wb') as dst:
                src.seek(446 + 8)
                src.seek(struct.unpack('<I', src.read(4))[0] * SECTOR)
                shutil.copyfileobj(src, dst, 1 << 20)
            r = subprocess.run(['fsck.vfat', '-n', str(part)])
        sys.exit(r.returncode)
    elif a.cmd == 'get':
        run(['mcopy', '-n', '-i', part_spec(a.img), '::' + a.path, str(a.out)])


if __name__ == '__main__':
    main()
