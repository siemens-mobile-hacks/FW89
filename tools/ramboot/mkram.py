#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Makes a RAM-boot payload for the bsp's boot.sh from a FW89 ELF linked to SDRAM (doc/ramboot.md).

  tools/ramboot/mkram.py --elf ELF --board el71|e71|s75|s68|c81|s66 --out PAYLOAD [--debug] [--git-id HEX]

The payload is the ELF's loadable segments from 0xA8000000, gaps filled with zeros, with:

  0x00  ARM "b 0x100", the entry boot.sh jumps to (head.S, RAM-boot path);
  0x04  the bsp's PMB887x header: "PMB8876" ("PMB8875" on S66), platform 0 (siemens), load address 0xB0000000
        (where the preloader maps SDRAM), board "siemens-<board>"; boot.sh takes its write and
        exec addresses from it (third_party/bsp/host/src/header.ts);
  0x40  FW89's header fields as fw89img mkimage writes them (tools/fw89img/README.md), with
        flags bit 2 set (RAM-boot image), no flash map, and the SHA-256 over the payload;
  0x84  in the flash map's place, the descriptor of the page CRC table (tools/ramboot/imgcrc.py),
        which follows the loaded image inside the image size; FW89 checks it at start;
  0x100 head.S.

Nothing at 0x28 or 0x3C may look like a stock bootcode header ("SIEMENS_BOOTCODE", "CJKT"):
boot.sh would look for its header elsewhere. The phone's stock data (DSP stream, audio script,
MIDI bank, ...) is compiled into the ELF at build time (tools/embedded_audio.py, D124).
"""

import argparse
import hashlib
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import imgcrc  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import image_files  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
LINK_BASE = 0xA8000000
LOAD_BASE = 0xB0000000
SDRAM_SIZE = 0x01000000
ENTRY_OFFSET = 0x100
FLAG_DIRTY = 1 << 0
FLAG_DEBUG = 1 << 1
FLAG_RAM = 1 << 2
HEADER_VERSION = 2
BOARDS = {'el71': 'siemens-el71', 'e71': 'siemens-e71', 's75': 'siemens-s75', 's68': 'siemens-s68', 'c81': 'siemens-c81',
          's66': 'siemens-s66'}


class MkramError(Exception):
    pass


def load_segments(elf):
    """(physical address, bytes) of every PT_LOAD segment with file data, and e_entry."""
    if len(elf) < 0x34 or elf[:4] != b'\x7fELF' or elf[4] != 1 or elf[5] != 1:
        raise MkramError('not a 32-bit little-endian ELF')
    if struct.unpack_from('<H', elf, 0x12)[0] != 40:
        raise MkramError('not an ARM ELF')
    entry, phoff = struct.unpack_from('<II', elf, 0x18)
    phentsize, phnum = struct.unpack_from('<HH', elf, 0x2A)
    if phentsize < 0x20 or phoff + phnum * phentsize > len(elf):
        raise MkramError('damaged ELF program header table')
    segments = []
    for i in range(phnum):
        ptype, offset, _vaddr, paddr, filesz = struct.unpack_from('<IIIII', elf, phoff + i * phentsize)
        if ptype == 1 and filesz:
            if offset + filesz > len(elf):
                raise MkramError(f'segment {i} runs past the end of the ELF')
            segments.append((paddr, elf[offset:offset + filesz]))
    return entry, segments


def git_state():
    try:
        head = subprocess.run(['git', '-C', str(ROOT), 'rev-parse', 'HEAD'], check=True,
                              capture_output=True, text=True).stdout
        status = subprocess.run(['git', '-C', str(ROOT), 'status', '--porcelain',
                                 '--untracked-files=no'], check=True, capture_output=True,
                                text=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return 0, False
    return int(head[:8], 16), bool(status.strip())


def make_payload(elf, board, debug=False, git_id=None):
    entry, segments = load_segments(elf)
    if entry != LINK_BASE + ENTRY_OFFSET:
        raise MkramError(f'entry {entry:#010x}, expected {LINK_BASE + ENTRY_OFFSET:#010x}: '
                         'not linked for RAM boot (CONFIG_FW89_RAMBOOT)')
    limit = 8 << 20 if board == 's66' else SDRAM_SIZE
    segments.sort(key=lambda segment: segment[0])
    end = LINK_BASE
    for addr, data in segments:
        if not LINK_BASE <= addr or addr + len(data) > LINK_BASE + limit:
            raise MkramError(f'segment at {addr:#010x} ({len(data)} bytes) is outside SDRAM: '
                             'a RAM-boot image may only load into SDRAM')
        if addr < end:
            raise MkramError(f'overlapping ELF segments at {addr:#010x}')
        end = addr + len(data)
    if not any(addr <= entry and entry + 4 <= addr + len(data) for addr, data in segments):
        raise MkramError('entry instruction missing from ELF load segments')
    covered = (end - LINK_BASE + 3) & ~3
    if covered + imgcrc.COPIES * imgcrc.table_size(covered) > limit:
        raise MkramError('payload including CRC tables exceeds SDRAM')
    image = bytearray(covered)
    for addr, data in segments:
        image[addr - LINK_BASE:addr - LINK_BASE + len(data)] = data
    if any(image[:ENTRY_OFFSET]):
        raise MkramError('the first 0x100 bytes are not free for the headers')

    dirty = False
    if git_id is None:
        git_id, dirty = git_state()
    struct.pack_into('<I', image, 0, 0xEA000000 | ((ENTRY_OFFSET - 8) >> 2))
    chip = b'PMB8875' if board == 's66' else b'PMB8876'
    struct.pack_into('<7sBI20s', image, 0x04, chip, 0, LOAD_BASE, BOARDS[board].encode())
    image[0x24:0x40] = b'\xff' * 0x1C
    struct.pack_into('<4sBBHIIHH8sII', image, 0x40, b'FW89', HEADER_VERSION, 0, 0, 0, git_id,
                     FLAG_RAM | (FLAG_DIRTY if dirty else 0) | (FLAG_DEBUG if debug else 0), 0,
                     board.encode(), len(image), 0xFFFFFFFF)
    image[0x84:0x100] = b'\xff' * 0x7C
    image = bytearray(imgcrc.add_table(image))
    if len(image) > limit:
        raise MkramError(f'payload including CRC tables ({len(image)} bytes) exceeds SDRAM')
    image[0x64:0x84] = hashlib.sha256(image).digest()
    assert image[0x3C:0x40] != b'CJKT' and image[0x28:0x38] != b'SIEMENS_BOOTCODE'
    return bytes(image)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--elf', required=True, type=Path)
    p.add_argument('--board', required=True, choices=BOARDS)
    p.add_argument('--out', required=True, type=Path)
    p.add_argument('--debug', action='store_true')
    p.add_argument('--git-id', type=lambda s: int(s, 16))
    a = p.parse_args()
    try:
        image_files.check_outputs([a.out], [a.elf])
        payload = make_payload(a.elf.read_bytes(), a.board, a.debug, a.git_id)
    except (MkramError, ValueError) as e:
        sys.exit(f'mkram: {a.elf}: {e}')
    a.out.write_bytes(payload)
    print(f'mkram: wrote {a.out}: {len(payload)} bytes, load and exec {LOAD_BASE:#010x}')


if __name__ == '__main__':
    main()
