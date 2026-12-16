#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build or check the committed AAC transform programs using the pinned Teakra assembler."""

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
    try:
        records, names, _ = dspasm.assemble(Path(__file__).with_name("rotate.asm"))
        fft, fft_names, _ = dspasm.assemble(Path(__file__).with_name("fft.asm"))
        split, split_names, _ = dspasm.assemble(Path(__file__).with_name("split.asm"))
    except dspasm.AsmError as error:
        print(error, file=sys.stderr)
        return 77 if args.check and "not found" in str(error) else 1
    symbols = {key: names[key] for key in ("CODE", "aac_end", "SHARED")}
    text = dspstream.header("fw89_dsp_aac", records, symbols)
    fft_symbols = {key: fft_names[key] for key in
                   ("CODE", "fft_end", "fft_return", "SHARED", "TWIDDLE", "SCRATCH")}
    if fft_names["SPLIT_CODE"] != split_names["split"] or split_names["TWIDDLE"] != names["SHARED"] + 320:
        sys.exit("AAC split program or twiddle address mismatch")
    fft_symbols.update({key: split_names[key] for key in ("split", "split_end")})
    # Install the shared route only after both targets are ready.
    text += "\n" + dspstream.header("fw89_dsp_aac_fft", [*split, *fft], fft_symbols)
    target = ROOT / "platform/dsp/dsp_aac_code.h"
    if not args.check:
        target.write_text(text)
    elif target.read_text() != text:
        sys.exit("AAC DSP code differs, run dsp/aac/gen.py")


if __name__ == "__main__":
    sys.exit(main())
