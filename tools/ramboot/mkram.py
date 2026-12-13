#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Makes a RAM-boot payload for the bsp's boot.sh from a FW89 ELF linked to SDRAM (doc/ramboot.md).

  tools/ramboot/mkram.py --elf ELF --board el71|e71|s75|s68|s66 --out PAYLOAD [--debug] [--git-id HEX]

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
boot.sh would look for its header elsewhere.

With --base FULLFLASH, the board's accepted audio script (boards/<board>.toml [audio], D85) is
copied from the fullflash into the payload's placeholder (platform/dsp/routing.c, payload_stock)
as a stock region with one entry (tools/fw89img/README.md, "Stock region layout"). FW89 uses it
when the phone's own firmware holds no accepted script, for example after a vkp patch changed
bytes inside it. The payload is an install package (D84): the script is the user's, never
committed.
"""

import argparse
import hashlib
import struct
import subprocess
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import imgcrc  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
LINK_BASE = 0xA8000000
LOAD_BASE = 0xB0000000
SDRAM_SIZE = 0x01000000
ENTRY_OFFSET = 0x100
FLAG_DIRTY = 1 << 0
FLAG_DEBUG = 1 << 1
FLAG_RAM = 1 << 2
HEADER_VERSION = 1
BOARDS = {'el71': 'siemens-el71', 'e71': 'siemens-e71', 's75': 'siemens-s75', 's68': 'siemens-s68', 's66': 'siemens-s66'}


FLASH_BASE = 0xA0000000
# routing.c's placeholder: this marker, then its size (u32), then zeros.
STOCK_MARKER = b'FW89-RAM-STO'
STOCK_MAGIC = b'F89S'
STOCK_VERSION = 1
STOCK_INDEX_HEADER = 0x10
STOCK_ENTRY = 0x40
STOCK_ALIGN = 0x100
TYPE_AUDIO_SCRIPT = 4
SCRIPT_FORMAT = bytes([0x02, 0x00, 0x16, 0x00, 0x01, 0x00, 0x04, 0x00])
SCRIPT_FORMAT_AT = 0x15 * 2


class MkramError(Exception):
    pass


def board_audio(board):
    """The board file's [audio]: (address or None, [(sha256, words)])."""
    toml = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())
    audio = toml.get('audio', {})
    return audio.get('script'), list(zip(audio.get('script_sha256', []),
                                         audio.get('script_words', [])))


def find_audio_script(base, address, accepted):
    """(offset, bytes) of an accepted script in BASE: at ADDRESS, else wherever the header's
    format words are (fw89img's findAudioScript); None if there is none."""
    def length(at):
        for sha, words in accepted:
            if 0 <= at and at + words * 2 <= len(base) and \
                    hashlib.sha256(base[at:at + words * 2]).hexdigest() == sha:
                return words * 2
        return 0

    hint = address - FLASH_BASE if address is not None else -1
    if (n := length(hint)):
        return hint, n
    p = base.find(SCRIPT_FORMAT, SCRIPT_FORMAT_AT)
    while p >= 0:
        at = p - SCRIPT_FORMAT_AT
        if p % 2 == 0 and at != hint and (n := length(at)):
            return at, n
        p = base.find(SCRIPT_FORMAT, p + 1)
    return None


def script_region(script, source):
    """A stock region holding SCRIPT alone (tools/fw89img/src/stock.ts buildStock)."""
    offset = (STOCK_INDEX_HEADER + STOCK_ENTRY + STOCK_ALIGN - 1) & ~(STOCK_ALIGN - 1)
    region = bytearray(b'\xff' * (offset + len(script)))
    struct.pack_into('<4sHHI', region, 0, STOCK_MAGIC, STOCK_VERSION, 1,
                     STOCK_INDEX_HEADER + STOCK_ENTRY)
    entry = STOCK_INDEX_HEADER
    region[entry:entry + 16] = b'audio-script'.ljust(16, b'\0')
    struct.pack_into('<HHIII', region, entry + 16, TYPE_AUDIO_SCRIPT,
                     struct.unpack_from('<H', script)[0], offset, len(script), source)
    region[entry + 32:entry + 64] = hashlib.sha256(script).digest()
    region[offset:] = script
    return bytes(region)


def base_stock(base, board):
    """The stock region for the payload from the fullflash BASE, or None when the board accepts
    no script."""
    address, accepted = board_audio(board)
    if not accepted:
        return None
    found = find_audio_script(base, address, accepted)
    if not found:
        where = f'{address:#010x}' if address is not None else 'its address'
        raise MkramError(f'the base has no audio script that boards/{board}.toml accepts (not '
                         f'at {where} nor elsewhere): another firmware version, or patched?')
    at, n = found
    return script_region(base[at:at + n], FLASH_BASE + at)


def put_stock(image, region):
    """Writes REGION into the payload's placeholder."""
    at = image.find(STOCK_MARKER)
    if at < 0 or image.find(STOCK_MARKER, at + 1) >= 0:
        raise MkramError('no single audio-script placeholder in the image (platform/dsp/routing.c)')
    size = struct.unpack_from('<I', image, at + len(STOCK_MARKER))[0]
    if len(region) > size:
        raise MkramError(f'the audio script ({len(region)} bytes with its index) does not fit '
                         f'the placeholder ({size} bytes)')
    image[at:at + len(region)] = region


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


def make_payload(elf, board, debug=False, git_id=None, stock=None):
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
    if stock is not None:
        put_stock(image, stock)

    dirty = False
    if git_id is None:
        git_id, dirty = git_state()
    struct.pack_into('<I', image, 0, 0xEA000000 | ((ENTRY_OFFSET - 8) >> 2))
    chip = b'PMB8875' if board == 's66' else b'PMB8876'
    struct.pack_into('<7sBI20s', image, 0x04, chip, 0, LOAD_BASE, BOARDS[board].encode())
    image[0x24:0x40] = b'\xff' * 0x1C
    struct.pack_into('<4sBBHIIHH8sII', image, 0x40, b'FW89', HEADER_VERSION, 0, 0, 0, git_id,
                     FLAG_RAM | (FLAG_DIRTY if dirty else 0) | (FLAG_DEBUG if debug else 0), 0,
                     board.encode(), len(image), 0)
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
    p.add_argument('--base', type=Path, help="fullflash to copy the board's audio script from")
    a = p.parse_args()
    try:
        if a.out.exists():
            for source in (a.elf, a.base):
                if source is not None and a.out.samefile(source):
                    raise MkramError(f'refusing to overwrite input {source}')
        stock = base_stock(a.base.read_bytes(), a.board) if a.base else None
        payload = make_payload(a.elf.read_bytes(), a.board, a.debug, a.git_id, stock)
    except MkramError as e:
        sys.exit(f'mkram: {a.elf}: {e}')
    a.out.write_bytes(payload)
    script = ''
    if stock:
        source, length = struct.unpack_from('<II', stock, STOCK_INDEX_HEADER + 24)[::-1]
        script = f', audio script from {source:#010x} ({length // 2} words)'
    print(f'mkram: wrote {a.out}: {len(payload)} bytes, load and exec {LOAD_BASE:#010x}{script}')


if __name__ == '__main__':
    main()
