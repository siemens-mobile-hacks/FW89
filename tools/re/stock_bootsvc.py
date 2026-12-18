#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The bootcore's service-hook header and the boot key it leads to, read from a fullflash (raw,
read only, facts only: doc/hw/uart-boot.md facts 21-28).

    tools/re/stock_bootsvc.py FULLFLASH...           one JSON object per file
    tools/re/stock_bootsvc.py --check FULLFLASH...   also compare with what FW89's hook serves

A cable loader without the phone's boot key runs only when the firmware in the slot answers the
bootcore's hook: a header ("LS", version 02xx, the hook's address) at an address fixed in the
bootcore, and the hook returns the boot key, whose MD5 the bootcore compares with its HASH. This
finds the header address in the bootcore's own code (the literal passed to its "LS" check), the
stock's header there, the bootcore's version and HASH offset, and the EELITE block 52 (else 320)
whose MD5 is the HASH. --check fails when FW89's image would put its header elsewhere or its hook
would look for EELITE where the stock doesn't keep it; it prints which of the header, the EELITE
placement and the key it compared (CHECKED) and which it could not (UNCHECKED). Without a usable
key the EELITE placement is still compared, from the partition's own header. Offsets only: the key
and the HASH are the phone's and are never printed.
"""
import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stock_identity import Verdict, report  # noqa: E402

BASE = 0xA0000000
BOOTCORE_SIZE = 0x40000
CJKT = 0x544B4A43
LS = 0x534C
INTERFACE_OFFSETS = (0x200, 0x1200)  # pmb887x-emu src/siemens/fullflash.cpp readBootcoreVersion
VENDOR_OFFSETS = (0x8FC80, 0x220, 0x880, 0xC80)
HASH_OFFSET = {0x0200: 0x238, 0x0202: 0x23C, 0x0300: 0x3E400}
# The "LS" check: ldrh r2, [r0]; ldrh r0, [r0, #2]; sub ip, r0, #0x5000; subs ip, ip, #0x34C.
LS_CHECK = (0xE1D020B0, 0xE1D000B2, 0xE240CC50, 0xE25CCFD3)
MOV_R3_R2 = 0xE1A03002
MOV_R1_0X200 = 0xE3A01F80
KEY_BLOCKS = (52, 320)
KEY_SIZE = 16

# What FW89's image serves, per image group (platform/power/bootsvc.c, its placement in
# os/nuttx/boards/pmb887x/scripts/ld.script): the header addresses and the EELITE regions the hook
# searches. Every flash image has the header at 0xA0080100, the SGOLD2 ones also at 0xA008FE00.
# Keep in step with bootsvc.c.
SGOLD2_HOOK = {'headers': (0xA0080100, 0xA008FE00),
               'eelite': ((0xA0040000, 0x40000), (0xA0040000, 0x20000))}
FW89_HOOK = {
    'sgold': {'headers': (0xA0080100,),
              'eelite': ((0xA0FE0000, 0x20000), (0xA0020000, 0x20000))},
    'el71': SGOLD2_HOOK,
    'e71': SGOLD2_HOOK,
    's75': SGOLD2_HOOK,
    's68': SGOLD2_HOOK,
}
SGOLD2_BOARDS = ('el71', 'e71', 's75', 's68')


def u16(d, o):
    return struct.unpack_from('<H', d, o)[0]


def u32(d, o):
    return struct.unpack_from('<I', d, o)[0]


def bl_target(insn, addr):
    if insn & 0x0F000000 != 0x0B000000 or insn >> 28 == 0xF:
        return None
    off = insn & 0xFFFFFF
    if off & 0x800000:
        off -= 1 << 24
    return (addr + 8 + off * 4) & 0xFFFFFFFF


def ldr_pc_literal(w, i):
    """The literal's address for `ldr Rd, [pc, #+imm]` at word i, else None."""
    insn = w[i]
    if insn & 0x0FFF0000 != 0x059F0000:
        return None
    return BASE + i * 4 + 8 + (insn & 0xFFF)


def bootcore_version(d):
    for off in INTERFACE_OFFSETS:
        if len(d) >= off + 4 and u16(d, off + 2) == LS:
            return d[off + 1] << 8 | d[off]
    return None


def model(d):
    for off in VENDOR_OFFSETS:
        vendor = d[off:off + 16].split(b'\0')[0]
        if vendor in (b'SIEMENS', b'BENQ-SIEMENS'):
            name = d[off - 16:off].split(b'\0')[0]
            if name and name.isascii():
                return name.decode()
    name = d[0x210:0x218].split(b'\0')[0]
    return name.decode() if name and name.isascii() and name.isalnum() else None


def family(name):
    """FW89_HOOK's key for this model: 'sgold' for every R65 board, the board for the SGOLD2."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from boardgen import boardgen
    name = (name or '').lower()
    if name in boardgen.R65:
        return 'sgold'
    return name if name in SGOLD2_BOARDS else None


def header_addresses(d):
    """Header addresses the bootcore passes to its "LS" check, with the code that does it."""
    w = struct.unpack_from(f'<{min(len(d), BOOTCORE_SIZE) // 4}I', d)
    checks = {BASE + i * 4 for i in range(len(w) - 3) if tuple(w[i:i + 4]) == LS_CHECK}
    # The wrapper: mov r3, r2 (the word at +4) then bl to the check, right after its entry.
    wrappers = set()
    for i in range(len(w) - 1):
        if w[i] == MOV_R3_R2 and bl_target(w[i + 1], BASE + i * 4 + 4) in checks:
            wrappers.add(BASE + (i - 1) * 4)
    found = []
    for i in range(len(w)):
        if bl_target(w[i], BASE + i * 4) not in wrappers:
            continue
        window = range(max(0, i - 6), i)
        if not any(w[j] == MOV_R1_0X200 for j in window):
            continue
        for j in window:
            lit = ldr_pc_literal(w, j)
            if lit is not None and lit - BASE + 4 <= len(d):
                found.append({'caller': f'{BASE + i * 4:08X}', 'header': u32(d, lit - BASE)})
                break
    return sorted(checks), found


def stock_header(d, address):
    o = address - BASE
    if not 0 <= o <= len(d) - 12:
        return None
    hw0, hw1, hook = u16(d, o), u16(d, o + 2), u32(d, o + 4)
    valid = hw1 == LS and hw0 != 0xFFFF and hw0 >> 8 == 0x02 and hook not in (0, 0xFFFFFFFF)
    return {'valid': valid, 'hook': f'{hook:08X}' if valid else None}


# EELITE (platform/power/eelite.c, doc/hw/battery.md): SG partitions of 0x20000 with the header at
# their start, NSG partitions of 0x40000 with it at the end of their last 64 KiB.
def header_ok(h):
    return bytes(h[:8]) == b'EELITE\0\0' and u16(h, 10) == 0 and u32(h, 12) == 0xFFFFFFF0 and \
        all(b == 0xFF for b in h[16:])


def partitions(d):
    out = []
    for o in range(0, len(d) - 0x10000 + 1, 0x10000):
        if o + 0x20000 <= len(d) and header_ok(d[o:o + 16]):
            out.append((o, 0x20000, False))
        elif o >= 0x30000 and header_ok(d[o + 0x10000 - 32:o + 0x10000]):
            out.append((o - 0x30000, 0x40000, True))
    return out


def strided(o, i):
    return o + i + (((o & 15) + i) // 16) * 16


def find_block(p, nsg, bid):
    """(data offset, size, contiguous) of the valid block bid in partition p, else None."""
    es = 32 if nsg else 16
    found = None
    for n in range(1, len(p) // es):
        at = len(p) - es * n - (es if nsg else 0)
        state = u32(p, at) & 0xAAAAAAAA
        if state not in (0xAAAAAAAA, 0xAAAAAAA8, 0xAAAAAA80, 0xAAAAAA00):
            if nsg:
                continue
            return None
        if not nsg and state == 0xAAAAAAAA:
            break
        if state != 0xAAAAAA80 or (u16(p, at + 4) if nsg else u32(p, at + 4)) != bid:
            continue
        if not nsg:
            found = (u32(p, at + 12), u32(p, at + 8) - 1, True)
            break
        stored = u16(p, at + 8)
        if stored > 16:
            found = (u32(p, at + 12), stored, True)
        else:
            reserved = 16 + stored + (stored & ~15)
            off = at - reserved
            if off & 15:
                off += 32 - (off & 31)
            if off < 0 or strided(off, max(stored, KEY_SIZE) - 1) >= len(p):
                continue
            found = (off, stored, strided(off, KEY_SIZE - 1) == off + KEY_SIZE - 1)
    if found and (found[0] < 0 or found[0] + found[1] > len(p)):
        return None
    return found


def boot_key(d, hash_):
    for start, size, nsg in partitions(d):
        p = d[start:start + size]
        for bid in KEY_BLOCKS:
            b = find_block(p, nsg, bid)
            if b is None or b[1] < KEY_SIZE:
                continue
            off, _, contiguous = b
            key = p[off:off + KEY_SIZE]
            if key == b'\xff' * KEY_SIZE:
                continue
            return {'eelite': f'{BASE + start:08X}', 'eelite_size': size, 'block': bid,
                    'key': f'{BASE + start + off:08X}', 'contiguous': contiguous,
                    'md5_matches': hash_ is not None and hashlib.md5(key).digest() == hash_}
    return None


def scan(path):
    d = Path(path).read_bytes()
    name = model(d)
    version = bootcore_version(d)
    hash_off = HASH_OFFSET.get(version)
    hash_ = d[hash_off:hash_off + 16] if hash_off is not None and hash_off + 16 <= len(d) else None
    if hash_ == b'\xff' * 16:
        hash_ = None
    checks, callers = header_addresses(d)
    headers = sorted({c['header'] for c in callers})
    result = {'file': str(path), 'model': name, 'family': family(name),
              'bootcore': f'{version:04X}' if version is not None else None,
              'cjkt': len(d) > 0x80040 and u32(d, 0x8003C) == CJKT,
              'hash': f'{hash_off:X}' if hash_ is not None else None,
              'ls_check': [f'{c:08X}' for c in checks], 'callers': [c['caller'] for c in callers],
              'header': [f'{h:08X}' for h in headers],
              'stock_header': stock_header(d, headers[0]) if len(headers) == 1 else None,
              'eelite': [{'address': f'{BASE + start:08X}', 'size': size}
                         for start, size, _ in partitions(d)],
              'key': boot_key(d, hash_)}
    return result


def check(result):
    """(verdict, whether FW89's hook must serve this dump) for FW89's hook where the stock's own
    hook serves this bootcore.

    A dump whose stock has no valid header isn't served by the stock either, and a key whose MD5
    doesn't match the HASH is another phone's EEPROM: both are reported, not failed.
    """
    fam = result['family']
    name = result['model']
    if fam is None:
        return Verdict([], [f'{name}: no FW89 board'], []), False
    if not (result['stock_header'] or {}).get('valid'):
        return Verdict([], ['header: the stock has no valid hook header'], []), False
    want = FW89_HOOK[fam]
    checked, unchecked = [], []
    headers = [f'{h:08X}' for h in want['headers']]
    if len(result['header']) != 1 or result['header'][0] not in headers:
        return Verdict([], [], [f'{name}: the bootcore reads its hook header at '
                                f'{result["header"]}, FW89 puts it at {headers}']), True
    checked.append(f'header {result["header"][0]}')
    key = result['key']
    usable = key is not None and key['md5_matches']
    regions = [(f'{a:08X}', s) for a, s in want['eelite']]
    found = [(key['eelite'], key['eelite_size'])] if usable else \
        [(e['address'], e['size']) for e in result.get('eelite', [])]
    if not found:
        unchecked.append('eelite: no EELITE partition found')
    elif not any(e in regions for e in found):
        where = ', '.join(f'{a} ({s:#x})' for a, s in found)
        return Verdict(checked, [], [f'{name}: EELITE at {where}, FW89\'s hook searches '
                                     f'{regions}']), True
    else:
        checked.append('eelite ' + next(a for a, s in found if (a, s) in regions))
    if key is None:
        unchecked.append(f'key: blocks {" and ".join(map(str, KEY_BLOCKS))} blank or absent')
    elif not usable:
        unchecked.append('key: its MD5 is not the bootcore\'s HASH (another phone\'s EEPROM)')
    elif not key['contiguous']:
        return Verdict(checked, unchecked, [f'{name}: block {key["block"]} is not stored '
                                            'contiguously, FW89\'s hook returns it in place']), True
    else:
        checked.append(f'key block {key["block"]}')
    return Verdict(checked, unchecked, []), True


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('--check', action='store_true')
    p.add_argument('files', nargs='+', type=Path)
    args = p.parse_args()
    failed = False
    for path in args.files:
        r = scan(path)
        print(json.dumps(r), flush=True)
        if args.check:
            failed |= report(path, *check(r))
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
