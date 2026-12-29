#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Convert a stock adbkey.pub into the single trusted FW89 PAN host file."""
import argparse
import base64
import struct
from pathlib import Path


def convert(public):
    raw = base64.b64decode(public.split()[0], validate=True)
    words, _, modulus, _, exponent = struct.unpack('<II256s256sI', raw)
    if words != 64 or exponent != 65537 or not modulus[-1] & 128:
        raise ValueError('Expected a 2048-bit Android ADB public key with exponent 65537')
    return modulus[::-1]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('public', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_bytes(convert(args.public.read_bytes()))
