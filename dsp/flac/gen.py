#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generates platform/dsp/dsp_flac_code.h, the DSP FLAC decoder's records and layout, from
dsp/flac/flac.asm. The header is committed, so a firmware build needs no Teakra tools; this
script needs them (dsp/tools/build-teakra.sh).

  dsp/flac/gen.py            write the header
  dsp/flac/gen.py --check    exit 1 if the committed header differs, 77 without the tools
"""

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "dsp/tools"))
import dspasm  # noqa: E402
import dspstream  # noqa: E402

SOURCE = ROOT / "dsp/flac/flac.asm"
HEADER = ROOT / "platform/dsp/dsp_flac_code.h"
NAME = "fw89_dsp_flac"
# The layout the ARM side needs (dsp/flac/layout.inc).
EXPORTED = ("FW89_CODE", "flac_end", "ROUTE_FLAC_FRAME", "ROUTE_FLAC_RUN", "FRAME", "STATE_PAGE",
	"OUT", "BUDGET_MAX", "APPEND_LIMIT", "APPEND_BUDGET", "CH0", "WH", "FRAME_END")
SKIP = 77


def generate():
	records, symbols, _ = dspasm.assemble(SOURCE)
	exported = {name: symbols[name] for name in EXPORTED}
	return dspstream.header(NAME, dspstream.coalesce(records), exported)


def main():
	parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
	parser.add_argument("--check", action="store_true")
	args = parser.parse_args()
	try:
		text = generate()
	except dspasm.AsmError as error:
		print(f"gen.py: {error}", file=sys.stderr)
		return SKIP if args.check and "not found" in str(error) else 1
	if args.check:
		if HEADER.read_text() != text:
			print(f"gen.py: {HEADER.relative_to(ROOT)} is stale; run dsp/flac/gen.py",
				file=sys.stderr)
			return 1
		print(f"gen.py: {HEADER.relative_to(ROOT)} is current")
		return 0
	HEADER.write_text(text)
	return 0


if __name__ == "__main__":
	sys.exit(main())
