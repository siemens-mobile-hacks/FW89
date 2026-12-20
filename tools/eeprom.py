# SPDX-License-Identifier: MIT
"""Blocks of a fullflash's EELITE and EEFULL regions, read only, through the sieeeprom library's
host tool (third_party/sieeeprom, doc/format.md there; built here with make on first use). Every
record form the stock writes in the SG and the NSG layout, and the copy the stock's mount keeps.
Used at build time (tools/imei_cipher.py) and by the tests; the values it returns are each
phone's and are never committed."""
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hosttool  # noqa: E402

LIB = Path(__file__).resolve().parent.parent / 'third_party' / 'sieeeprom'
TOOL = LIB / 'build' / 'sieeeprom'
FULL_ID_BASE = 5000
# Entry states as the stock writes them (the low byte; the rest stays FF).
VALID, OBSOLETE = 0xFFFFFFC0, 0xFFFFFF00


def tool():
    """The host tool, built when missing or older than the library's sources, as the library's
    Makefile builds build/sieeeprom (hosttool: at once with other builds, never in place)."""
    src = [LIB / 'src' / f for f in ('sieeeprom.c', 'sieeeprom_check.c', 'sieeeprom_write.c')]
    sources = [*(LIB / 'src').iterdir(), LIB / 'include' / 'sieeeprom.h', LIB / 'tools' / 'sieeeprom.c']
    return hosttool.build(TOOL, sources, ['cc', '-std=c17', '-O2', '-g', '-Wall', '-Wextra',
                                          '-Werror', '-Wshadow', f'-I{LIB / "include"}',
                                          '-D_DEFAULT_SOURCE', *src, LIB / 'tools' / 'sieeeprom.c'])


def find(region, bid, full=None):
    """Block BID of an EELITE (ids below 5000) or EEFULL region as (data, version, at), or None:
    at is the data's offset in the region when it is one run there, else None. EEFULL's data is
    after its version byte (6 bytes of metadata when the version has bit 7)."""
    full = bid >= FULL_ID_BASE if full is None else full
    r = subprocess.run([str(tool()), 'get', '-', '0', f'{len(region):x}', 'full' if full else 'lite',
                        str(bid)], input=bytes(region), capture_output=True, check=False)
    if r.returncode:
        return None
    head, *rows = r.stdout.decode().split('\n')
    words = head.split()
    at = int(words[words.index('at') + 1], 16) if 'at' in words else None
    return bytes.fromhex(''.join(rows)), int(words[1]), at


def read(region, bid, full=None):
    """Block BID as (data, version), or None (find())."""
    out = find(region, bid, full)
    return out and out[:2]
