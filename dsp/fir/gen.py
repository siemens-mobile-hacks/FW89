#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build or check the interpolation and codec filters using the pinned Teakra assembler."""

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "dsp/tools"))
import dspasm  # noqa: E402
import dspstream  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    for name, source, keys in (
        ("fir", "upsample", ("CODE", "fir_end", "SHARED", "COEFF", "OUT")),
        ("codec", "codec", ("CODE", "codec_end", "SHARED", "COEFF")),
    ):
        result = generate(name, source, keys, args.check)
        if result:
            return result


def generate(name, source, keys, check):
    try:
        records, names, _ = dspasm.assemble(Path(__file__).with_name(source + ".asm"))
    except dspasm.AsmError as error:
        print(error, file=sys.stderr)
        return 77 if check and "not found" in str(error) else 1
    symbols = {key: names[key] for key in keys}
    text = dspstream.header(f"fw89_dsp_{name}", records, symbols)
    target = ROOT / f"platform/dsp/dsp_{name}_code.h"
    if not check:
        target.write_text(text)
    elif target.read_text() != text:
        sys.exit("FIR DSP code differs, run dsp/fir/gen.py")


if __name__ == "__main__":
    sys.exit(main())
