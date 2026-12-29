# SPDX-License-Identifier: MIT
"""Bundle the stock's IMEI cipher (doc/hw/imei.md, "The IMEI in the EEPROM") into
OUT/gen/fw89_imei_cipher.h from each of the image's fullflashes (FW89_FULLFLASH_<PHONE>, or
FW89_AUDIO_<PHONE>), as D124 bundles the audio. The two 16-entry nibble tables and the eight
round keys are stock data: they are found in the fullflash by the shape of the code that uses
them, checked against a SHA-256, and verified by decrypting that fullflash's own EELITE 76 and
EEFULL 5009 into a valid IMEI. Without a dump the build uses the same verified vendor constants."""
import hashlib
import json
import os
from pathlib import Path
import struct
import tempfile

if __package__:
    from . import eeprom, stock_resources
else:
    import eeprom
    import stock_resources

BASE = 0xA0000000
# SHA-256 of the 16-byte high-nibble table, the low-nibble table and the 8 keys, concatenated:
# the same in every stock checked (EL71v45, E71v45, S75v40, S68v52, S66v34).
SHA256 = '114238bdddfced7c17efb6a06b6bd087a7d7e1425e86e97ea190474056a57fb0'
# EELITE and EEFULL of the SGOLD phones with stock layout A (doc/hw/sgold-flash.md), which have no
# flash map: the S65 and S66.
LAYOUT_A = {'EELITE': (0xFE0000, 0x20000), 'EEFULL': (0x220000, 0x40000)}
# EELITE 76 decrypts with keys 1, 3, 5, 7; EEFULL 5009 with keys 0, 2, 4, 6
# (doc/hw/imei.md fact 16).
BLOCKS = ((76, 1), (5009, 0))


def _bl_target(data, at):
    w = struct.unpack_from('<I', data, at)[0]
    if w >> 24 != 0xEB:
        return None
    off = w & 0xFFFFFF
    return at + 8 + 4 * (off - (1 << 24) if off & 0x800000 else off)


def find(data):
    """(high table, low table, keys) of the fullflash DATA, or None. The decrypt calls the round
    function eight times in a row, each `mov r1,#key; add r0,sp,#0xC` or `mov r0,sp`, `bl round`
    (doc/hw/imei.md fact 20); the round function loads the low table into r3 and the high one
    into lr from its literal pool (fact 17)."""
    for at in range(0, len(data) - 96, 4):
        w = struct.unpack_from('<I', data, at)[0]
        if w & 0xFFFFFF00 != 0xE3A01000:
            continue
        keys, target = [], None
        for r in range(8):
            mov, arg = struct.unpack_from('<II', data, at + 12 * r)
            t = _bl_target(data, at + 12 * r + 8)
            if (mov & 0xFFFFFF00 != 0xE3A01000 or arg != (0xE1A0000D if r & 1 else 0xE28D000C)
                    or t is None or (target is not None and t != target)):
                break
            target = t
            keys.append(mov & 0xFF)
        if len(keys) != 8 or not 0 <= target < len(data) - 64:
            continue
        tables = {}
        for i in range(16):
            w = struct.unpack_from('<I', data, target + 4 * i)[0]
            if w & 0x0F7F0000 != 0x051F0000:
                continue
            imm = w & 0xFFF
            lit = target + 4 * i + 8 + (imm if w & 0x800000 else -imm)
            if 0 <= lit <= len(data) - 4:
                addr = struct.unpack_from('<I', data, lit)[0] - BASE
                if 0 <= addr <= len(data) - 16:
                    tables.setdefault((w >> 12) & 15, data[addr:addr + 16])
        if 3 in tables and 14 in tables:
            return tables[14], tables[3], bytes(keys)
    return None


def _round(x, key, hi, lo):
    t = [(hi[b >> 4] << 4 & 0xF0) | lo[b & 15] for b in x[5:]]
    f = [((~t[i] if i & 1 else t[i]) ^ key) & 0xFF for i in range(5)]
    return x[5:] + [f[i] ^ x[i] for i in range(5)]


def decrypt(block, first, hi, lo, keys):
    """The 10 plain bytes of a 10-byte block: four rounds with keys FIRST, FIRST+2, ..."""
    x = list(block)
    for k in keys[first::2]:
        x = _round(x, k, hi, lo)
    return bytes(x)


def imei_of(plain, bid):
    """The 15-digit IMEI of a decrypted block, or None (doc/hw/imei.md fact 18)."""
    odd = even = 0
    for i, b in enumerate(plain[:8]):
        if i & 1:
            odd ^= b
        else:
            even ^= b
    if plain[8] != (even if bid == 76 else odd) or plain[9] != ~(odd ^ even) & 0xFF:
        return None
    digits = ''.join(f'{b & 15}{b >> 4}' for b in plain[:7])
    if not digits.isdigit():
        return None
    total = 0
    for i, c in enumerate(digits):
        v = int(c) * (2 if i & 1 else 1)
        total += v - 9 if v > 9 else v
    check = (10 - total % 10) % 10
    return digits + str(check) if plain[7] == check << 4 else None


def _regions(phone, gen):
    name = gen / ('flashmap.json' if (gen / 'flashmap.json').is_file() and
                  not (gen / f'flashmap-{phone}.json').is_file() else f'flashmap-{phone}.json')
    if not name.is_file():
        return LAYOUT_A
    m = json.loads(name.read_bytes())
    flash = m.get('flash', {})
    found = {r['name']: (r['start'] - flash['base'], r['size'])
             for r in flash.get('region', []) if r['name'] in ('EELITE', 'EEFULL')}
    return found if len(found) == 2 else LAYOUT_A


def check(phone, data, gen):
    """The cipher of one fullflash, verified on its own blocks: (hi, lo, keys)."""
    found = find(data)
    if found is None:
        raise ValueError(f'{phone}: no IMEI cipher in the fullflash')
    hi, lo, keys = found
    if hashlib.sha256(hi + lo + keys).hexdigest() != SHA256:
        raise ValueError(f'{phone}: the IMEI cipher found is not the accepted one')
    regions = _regions(phone, gen)
    decoded = 0
    for bid, first in BLOCKS:
        off, size = regions['EELITE' if bid < 5000 else 'EEFULL']
        got = eeprom.read(data[off:off + size], bid)
        if got is None:
            continue
        block, version = got
        if version != 0 or len(block) != 10 or imei_of(decrypt(block, first, hi, lo, keys),
                                                       bid) is None:
            raise ValueError(f'{phone}: its block {bid} does not decrypt into an IMEI')
        decoded += 1
    if not decoded:
        raise ValueError(f'{phone}: neither block 76 nor 5009 in the fullflash to check the cipher')
    return found


def generate(phones, gen):
    gen = Path(gen)
    cipher = None
    for phone in phones:
        path = os.environ.get('FW89_FULLFLASH_' + phone.upper()) or os.environ.get(
            'FW89_AUDIO_' + phone.upper())
        if path:
            cipher = check(phone, Path(path).read_bytes(), gen)
    if cipher is None:
        raw = stock_resources.vendor('imei.tables')
        if hashlib.sha256(raw).hexdigest() != SHA256:
            raise ValueError('unexpected vendor IMEI tables')
        cipher = struct.unpack('16s16s8s', raw)
    hi, lo, keys = cipher
    lines = ['/* SPDX-License-Identifier: MIT */', '#pragma once',
             '/* Generated by tools/imei_cipher.py from the stock fullflash. Do not commit. */',
             '#include <platform/imei.h>', '#define FW89_IMEI_CIPHER_BUILTIN 1',
             'static const struct platform_imei_cipher fw89_imei_cipher = {']
    for name, value in (('hi', hi), ('lo', lo), ('keys', keys)):
        lines.append(f'\t.{name} = {{' + ', '.join(f'0x{x:02x}' for x in value) + '},')
    lines += ['};', '']
    content = '\n'.join(lines).encode()
    target = gen / 'fw89_imei_cipher.h'
    if target.is_file() and target.read_bytes() == content:
        return
    target.parent.mkdir(parents=True, exist_ok=True)
    fd, name = tempfile.mkstemp(dir=target.parent)
    with os.fdopen(fd, 'wb') as out:
        out.write(content)
    os.replace(name, target)


def main():
    """tools/imei_cipher.py FULLFLASH...: the IMEI each fullflash's EEPROM holds (local only)."""
    import sys
    for path in sys.argv[1:]:
        data = Path(path).read_bytes()
        found = find(data)
        print(path, 'cipher', 'found' if found else 'not found',
              hashlib.sha256(b''.join(found)).hexdigest() if found else '')


if __name__ == '__main__':
    main()
