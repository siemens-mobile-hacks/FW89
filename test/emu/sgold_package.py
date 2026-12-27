#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Validate the shared SGOLD shell packages without starting any emulators."""
import argparse
import hashlib
from pathlib import Path
import struct
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'sgold'))
import package  # noqa: E402
from sgold_shell import fullflash  # noqa: E402


def require(ok, message):
    if not ok:
        raise ValueError(message)


def reject(why, action, *args):
    try:
        action(*args)
    except ValueError:
        return
    raise ValueError(f'accepted {why}')


def flip(data, offset):
    return data[:offset] + bytes([data[offset] ^ 1]) + data[offset + 1:]


def sign_digest(data):
    result = bytearray(data)
    result[0x64:0x84] = bytes(32)
    result[0x64:0x84] = hashlib.sha256(result).digest()
    return bytes(result)


def change_file(path, offset):
    with path.open('r+b') as f:
        f.seek(offset)
        value = f.read(1)[0]
        f.seek(offset)
        f.write(bytes([value ^ 1]))


def profile(name, base, image, cable, tmp):
    start = package.START
    end = start + len(image)
    sk = name in ('sk65', 'sk65ru')
    tag = {'sk65': b'SK65-US\0', 'sk65ru': b'SK65-RU\0'}.get(name, b'')
    out = tmp / f'{name}.bin'
    package.package(name, base, image, out)
    package.package(name, base, image, out, True)
    with out.open('rb') as f:
        f.seek(start)
        require(f.read(len(image)) == image, f'{name}: firmware differs')
        require(f.read(len(tag)) == tag, f'{name}: incorrect keyboard metadata')
    # Mutate only the disposable copy. Check both boundaries and the entry.
    for offset in (start - 1, start + 0x100, end + len(tag)):
        change_file(out, offset)
        reject('overlay change', package.package, name, base, image, out, True)
        change_file(out, offset)
    if sk:
        other = 'sk65' if name == 'sk65ru' else 'sk65ru'
        reject('wrong keyboard', package.package, other, base, image, out, True)
        payload = tmp / f'{name}-ram.bin'
        package.ram_layout(name, base, cable, payload, False)
        require(payload.read_bytes() == cable + tag, 'RAM firmware or metadata differs')
        reject('wrong RAM keyboard', package.ram_layout, other, base, cable, payload, True)
        reject('damaged RAM', package.ram_layout, name, base, flip(cable, 0x100), payload, True)
        # A matching digest must not admit an image for a different SoC.
        other_cpu = sign_digest(cable[:10] + b'6' + cable[11:])
        reject('wrong CPU', package.ram_layout, name, base, other_cpu, tmp / 'wrong.bin', False)
        payload.unlink()
    out.unlink()
    reject('wrong capacity', package.check_base, name, base[:-1])
    reject('wrong model', package.check_base, name, flip(base, 0x210))
    reject('changed descriptor', package.check_image, image, name, flip(base, package.R65[name][2]))
    reject('corrupt payload', package.check_image, flip(image, 0x100), name, base)
    reject('truncated payload', package.check_image, image[:-1], name, base)
    oversize = bytearray(image.ljust(0x200000 - start + 1, b'\0'))
    struct.pack_into('<I', oversize, 0x5C, len(oversize))
    reject('valid digest outside slot', package.check_image, sign_digest(oversize), name, base)
    print(f'PASS {name}: overlay, boundaries, descriptors, capacity and integrity')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.parse_args()
    image = (ROOT / 'build/s66/fw89-s66.img').read_bytes()
    cable = (ROOT / 'build/s66-ram/fw89-s66.bin').read_bytes()
    print('flash:', hashlib.sha256(image).hexdigest())
    print('cable:', hashlib.sha256(cable).hexdigest())
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='sgold-pack-') as tmp:
        done = 0
        for name in package.R65:
            path = fullflash(name)
            if not path:
                continue
            base = path.read_bytes()
            # The M65's stock slot is only packaged over a stock with the bootcore's word
            # (doc/hw/sgold-flash.md fact 4: the v58 has none).
            if name == 'm65' and not base.startswith(b'CJKT', package.START + 0x3C):
                print(f'skipped {name}: its stock has no CJKT at 8003C')
                continue
            profile(name, base, image, cable, Path(tmp))
            done += 1
    if not done:
        sys.exit(77)


if __name__ == '__main__':
    try:
        main()
    except (KeyError, ValueError, OSError) as exc:
        sys.exit(f'FAIL {exc}')
