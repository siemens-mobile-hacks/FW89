# SPDX-License-Identifier: MIT
"""Blocks of a fullflash's EELITE and EEFULL partitions, read only: a port of the lookup in
platform/power/eelite.c (eelite_find, eefull_read; the SG and the NSG layout, doc/hw/battery.md
"EELITE"). Used at build time (tools/imei_cipher.py) and by the tests; the values it returns are
each phone's and are never committed."""
import struct

PART_BLOCK = 0x10000
CHUNK = 16
FREE, WRITING, VALID, OBSOLETE = 0xAAAAAAAA, 0xAAAAAAA8, 0xAAAAAA80, 0xAAAAAA00
FULL_ID_BASE = 5000


def _u16(p, o):
    return struct.unpack_from('<H', p, o)[0]


def _u32(p, o):
    return struct.unpack_from('<I', p, o)[0]


def _header_ok(h, full):
    return (bytes(h[:8]) == (b'EEFULL\0\0' if full else b'EELITE\0\0') and _u16(h, 10) == 0 and
            _u32(h, 12) == 0xFFFFFFF0 and all(b == 0xFF for b in h[16:]))


def strided(o, i):
    """Byte i of an NSG inline block whose data starts at o: 16 bytes of every 32."""
    return o + i + (((o & (CHUNK - 1)) + i) // CHUNK) * CHUNK


def _locate(p, at, nsg, full):
    """(offset, stored bytes, strided) of the entry at AT, or None when it points outside."""
    size = len(p)
    if not nsg:
        stored, off = _u32(p, at + 8), _u32(p, at + 12)
        ok = stored and off < size and stored <= size - off
        return (off, stored, False) if ok else None
    stored = _u32(p, at + 8) if full else _u16(p, at + 8)
    if not stored:
        return None
    if stored > (0x200 if full else 16):
        off = _u32(p, at + 12)
        return (off, stored, False) if off < size and stored <= size - off else None
    reserved = CHUNK + stored + (stored & ~(CHUNK - 1))
    if at < reserved:
        return None
    off = at - reserved
    if off & CHUNK:
        off += 2 * CHUNK - (off & (2 * CHUNK - 1))
    return (off, stored, True) if strided(off, stored - 1) < size else None


def _find_in(p, nsg, full, bid):
    """The entry of block BID (SG: the first valid one; NSG: the last), or None."""
    es = 32 if nsg else 16
    found = None
    for n in range(1, len(p) // es):
        at = len(p) - es * n - (es if nsg else 0)
        state = _u32(p, at) & 0xAAAAAAAA
        if state not in (FREE, WRITING, VALID, OBSOLETE):
            if nsg:
                continue
            raise ValueError('damaged index')
        if not nsg and state == FREE:
            break
        if state != VALID:
            continue
        eid = _u16(p, at + 4) if nsg and not full else _u32(p, at + 4)
        if eid + (FULL_ID_BASE if full else 0) != bid or _locate(p, at, nsg, full) is None:
            continue
        found = at
        if not nsg:
            break
    return found


def partitions(region, full):
    """Each partition of the region as (offset in the region, bytes, nsg)."""
    for off in range(0, len(region) - PART_BLOCK + 1, PART_BLOCK):
        if off + 2 * PART_BLOCK <= len(region) and _header_ok(region[off:off + 16], full):
            yield off, region[off:off + 2 * PART_BLOCK], False
        elif off >= 3 * PART_BLOCK and _header_ok(region[off + PART_BLOCK - 32:off + PART_BLOCK],
                                                  full):
            yield off - 3 * PART_BLOCK, region[off - 3 * PART_BLOCK:off + PART_BLOCK], True


def read(region, bid, full=None):
    """Block BID of an EELITE (ids below 5000) or EEFULL region as (data, version), or None.
    EEFULL's data is after its version byte (6 bytes of metadata when the version has bit 7)."""
    full = bid >= FULL_ID_BASE if full is None else full
    for _, p, nsg in partitions(region, full):
        at = _find_in(p, nsg, full, bid)
        if at is None:
            continue
        off, stored, inline = _locate(p, at, nsg, full)
        data = bytes(p[strided(off, i)] if inline else p[off + i] for i in range(stored))
        if full:
            v = data[0]
            meta = 6 if v & 0x80 and v != 0xFF else 1
            return (data[meta:], v) if stored >= meta else None
        if not nsg:
            return data[:-1], data[-1]
        return data, p[at + 7]
    return None
