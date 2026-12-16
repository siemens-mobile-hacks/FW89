#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build or check the committed MP3 synthesis program using the pinned Teakra assembler."""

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
        records, names, _ = dspasm.assemble(Path(__file__).with_name("window.asm"))
    except dspasm.AsmError as error:
        print(error, file=sys.stderr)
        return 77 if args.check and "not found" in str(error) else 1
    symbols = {key: names[key] for key in ("CODE", "mp3_end", "BLOCKS", "TAPS", "COEFF", "OUT")}
    text = dspstream.header("fw89_dsp_mp3", records, symbols)
    target = ROOT / "platform/dsp/dsp_mp3_code.h"
    if not args.check:
        target.write_text(text)
    elif target.read_text() != text:
        sys.exit("MP3 DSP code differs, run dsp/mp3/gen.py")


if __name__ == "__main__":
    sys.exit(main())
