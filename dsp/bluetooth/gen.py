#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Assemble FW89's wireless gain script with audioscript-tool 0.0.2."""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TARGET = HERE.parents[1] / 'platform/audio/bluetooth_gain.h'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / 'script.bin'
        subprocess.run(['audioscript-tool', 'asm', HERE / 'gain.asm', '-o', binary], check=True)
        data = binary.read_bytes()
    words = struct.unpack(f'<{len(data) // 2}H', data)
    text = ('/* SPDX-License-Identifier: MIT */\n'
            '/* Generated from dsp/bluetooth/gain.asm by dsp/bluetooth/gen.py. */\n'
            'static const uint16_t wireless_gain_script[] = {\n')
    for start in range(0, len(words), 10):
        text += '\t' + ', '.join(f'0x{x:04x}' for x in words[start:start+10]) + ',\n'
    text += '};\n'
    if args.check:
        if TARGET.read_text() != text:
            raise SystemExit('Run dsp/bluetooth/gen.py')
    else:
        TARGET.write_text(text)


if __name__ == '__main__':
    main()
