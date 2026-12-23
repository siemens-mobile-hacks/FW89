# SPDX-License-Identifier: MIT
"""Extract the verified PASIC fallback curves from a build input (doc/hw/vibra.md)."""
import hashlib
import os
from pathlib import Path
import struct

DIGEST = 'c3e8070ac6d090de2e10c40d294ba756e523f1a53320e0d2f0725fc1915a88f1'


def extract(data):
    # Five samples from 3400 mV in steps of 200. Check the entire table, including padding.
    prefix = struct.pack('<BxHH', 5, 3400, 200)
    pos = data.find(prefix)
    while pos >= 0:
        table = data[pos:pos + 60]
        if hashlib.sha256(table).hexdigest() == DIGEST:
            payload = bytearray(10)
            payload[1] = 5
            for count, low, step, levels in struct.iter_unpack('<BxHH5sx', table):
                payload.extend(struct.pack('>BHH5s', count, low, step, levels))
            return payload
        pos = data.find(prefix, pos + 1)
    return None


def generate(phones, gen, log):
    for phone in phones:
        source = os.getenv('FW89_FULLFLASH_' + phone.upper()) or os.getenv('FW89_AUDIO_' + phone.upper())
        if source and (payload := extract(Path(source).read_bytes())):
            break
    else:
        log('WARNING: no verified vibra fallback, EELITE 147 required')
        payload = bytes(1)
    header = gen / 'fw89_vibra.h'
    content = 'static const uint8_t vibra_fallback[] = {' + ','.join(map(str, payload)) + '};\n'
    if not header.exists() or header.read_text() != content:
        header.write_text(content)


def check():
    """Verify the firmware writer anchor and table for each configured phone."""
    anchor = struct.pack('<6I', 0xe3a03070, 0xe58d3000, 0xe3a03001, 0xe3a00000,
                         0xe1a02004, 0xe3a01047)
    checked = 0
    for phone in ('EL71', 'E71', 'S75', 'S68', 'S66', 'S65'):
        source = os.getenv('FW89_FULLFLASH_' + phone)
        if not source:
            continue
        data = Path(source).read_bytes()
        table = extract(data)
        if not table or table[55] * 84 // 100 != 84 or table[59] * 84 // 100 != 31:
            raise SystemExit(f'{phone}: missing or unexpected vibra fallback')
        if data.count(anchor) != 1:
            raise SystemExit(f'{phone}: expected one PASIC vibra writer')
        address = 0xa0000000 + data.index(anchor) + len(anchor) - 4
        print(f'{phone}: register 0x47 at {address:08X}, fallback OK')
        checked += 1
    if not checked:
        raise SystemExit('set FW89_FULLFLASH_<PHONE> to a stock image')


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', required=True)
    parser.parse_args()
    check()
