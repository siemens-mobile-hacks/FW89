#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build or check the committed MP3 synthesis program using the pinned Teakra assembler."""

import argparse
import math
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "dsp/tools"))
import dspasm  # noqa: E402
import dspstream  # noqa: E402


def cosines():
    """Packed signed 16-bit halves of the PV synthesis butterfly constants."""
    values = []
    # One DCT16, factored into 8, 4 and 2-point stages, then the DCT32 split.
    for n in (16, *([8] * 2), *([4] * 4), *([2] * 8), 32):
        for i in range(n // 2):
            x = 0.5 / math.cos(math.pi * (2 * i + 1) / (2 * n))
            if n == 32 and i >= 10:  # Last six split products use Q27.
                x /= 16
            else:
                while x >= 1:
                    x /= 2
            values.append(int(struct.unpack("f", struct.pack("f", x))[0] * 2**31))
    # The last two four-point transforms are interleaved.
    values[21], values[22] = values[22], values[21]
    words = []
    for value in values:
        lo = value & 0xffff
        words.extend((lo, (value >> 16) + (lo >> 15)))
    return words


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    try:
        records, names, _ = dspasm.assemble(Path(__file__).with_name("window.asm"))
        dct, labels, _ = dspasm.assemble(Path(__file__).with_name("dct.asm"))
    except dspasm.AsmError as error:
        print(error, file=sys.stderr)
        return 77 if args.check and "not found" in str(error) else 1
    symbols = {key: names[key] for key in ("CODE", "mp3_end", "BLOCKS", "TAPS", "COEFF", "OUT")}
    text = dspstream.header("fw89_dsp_mp3", records, symbols)
    dct.insert(0, dspstream.Record(dspstream.DLOAD, labels["SCALE"], cosines()))
    symbols = {key: labels[key] for key in ("DCT", "dct_end", "WORK", "INPUT", "SCALE")}
    transform = dspstream.header("fw89_dsp_dct", dct, symbols)
    for name, src in (("dsp_mp3_code.h", text), ("dsp_mp3_dct.h", transform)):
        target = ROOT / "platform/dsp" / name
        if not args.check:
            target.write_text(src)
        elif target.read_text() != src:
            sys.exit(f"{name} differs, run dsp/mp3/gen.py")


if __name__ == "__main__":
    sys.exit(main())
