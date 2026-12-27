#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Builds or checks the SGOLD's PCM recorder with the pinned Teakra assembler."""

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "dsp/tools"))
import dspasm  # noqa: E402
import dspstream  # noqa: E402

KEYS = ("CODE", "STOCK", "NONE", "HOOK", "COUNT", "PLACE", "SLOTS", "END")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    try:
        records, names, _ = dspasm.assemble(Path(__file__).with_name("recorder.asm"))
    except dspasm.AsmError as error:
        print(error, file=sys.stderr)
        return 77 if args.check and "not found" in str(error) else 1
    text = dspstream.header("fw89_dsp_recorder", records, {key: names[key] for key in KEYS})
    target = ROOT / "platform/dsp/dsp_recorder_code.h"
    if not args.check:
        target.write_text(text)
    elif target.read_text() != text:
        sys.exit("the recorder's DSP code differs, run dsp/recorder/gen.py")
    return 0


if __name__ == "__main__":
    sys.exit(main())
