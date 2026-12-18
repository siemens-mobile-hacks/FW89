#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generates FW89's AAC-LC synthesis (doc/aac-dsp.md): platform/dsp/dsp_aac_code.h (the job
program and the tables as records) from dsp/aac/synth.asm and aac_tables.py, and
services/audiod/decoder/src/aac_synth_tables.h (the C model's tables). Both headers are
committed, so a firmware build needs no Teakra tools. The worker that runs the job is MP3's
(dsp/mp3/core.asm).

  dsp/aac/gen.py                    write the headers
  dsp/aac/gen.py --check            exit 1 if a committed header differs, 77 without the tools
  dsp/aac/gen.py --container FILE   also write the program and tables as one container (host tests)
"""

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "dsp/tools"))
sys.path.insert(0, str(ROOT / "dsp/aac"))
import aac_tables  # noqa: E402
import dspasm  # noqa: E402
import dspstream  # noqa: E402

HEADER = ROOT / "platform/dsp/dsp_aac_code.h"
SKIP = 77
EXPORTED = ("SYNTH", "synth_end", "OVERLAY_END", "OV0", "OV1", "STATE_END", "X0", "X1", "X1_END",
	"C", "C_END", "SO", "SE", "KBDS", "P43", "FRAC", "ONE", "ZERO", "SHAPES", "TPL", "RUNS",
	"TABLES_END", "KBDL", "KBDL_END", "VARS", "VARS_END", "JOB", "JOB_END", "T", "T_END", "MAGIC")


def check_layout(symbols):
	if symbols["synth_end"] > symbols["OVERLAY_END"]:
		raise dspasm.AsmError(f"the AAC program ends at {symbols['synth_end']:04X}, after "
			f"OVERLAY_END {symbols['OVERLAY_END']:04X}")
	if symbols["VARS_USED"] > symbols["VARS_END"]:
		raise dspasm.AsmError("the variables pass VARS_END")
	if symbols["VARS"] >> 8 != symbols["V_PAGE"] or symbols["VARS_END"] - 1 >> 8 != symbols["V_PAGE"]:
		raise dspasm.AsmError("the variables leave their data page")
	if symbols["T_END"] > symbols["JOB_END"] or symbols["T"] < symbols["JOB"] + 2048:
		raise dspasm.AsmError("the rounding terms must lie in the job, after its PCM")


def generate():
	synth, symbols, _ = dspasm.assemble(ROOT / "dsp/aac/synth.asm")
	check_layout(symbols)
	tabs = [dspstream.Record(dspstream.DLOAD, at, words) for at, words in aac_tables.regions()]
	synth = dspstream.coalesce(synth)
	text = dspstream.header("fw89_dsp_aac_synth", synth)
	text += dspstream.header("fw89_dsp_aac_tables", tabs).split("#endif\n", 1)[1]
	text += "".join(f"#define FW89_DSP_AAC_{name.upper()} 0x{symbols[name]:04X}\n"
		for name in sorted(EXPORTED, key=str.upper))
	return text, synth + tabs


def main():
	parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
	parser.add_argument("--check", action="store_true")
	parser.add_argument("--container")
	args = parser.parse_args()
	model = aac_tables.header()
	if args.check and aac_tables.HEADER.read_text() != model:
		print(f"gen.py: {aac_tables.HEADER.relative_to(ROOT)} is stale; run dsp/aac/gen.py",
			file=sys.stderr)
		return 1
	try:
		text, records = generate()
	except dspasm.AsmError as error:
		print(f"gen.py: {error}", file=sys.stderr)
		return SKIP if args.check and "not found" in str(error) else 1
	if args.container:
		Path(args.container).write_bytes(dspstream.serialize(records))
	if args.check:
		if HEADER.read_text() != text:
			print(f"gen.py: {HEADER.relative_to(ROOT)} is stale; run dsp/aac/gen.py",
				file=sys.stderr)
			return 1
		print("gen.py: AAC headers are current")
		return 0
	HEADER.write_text(text)
	aac_tables.HEADER.write_text(model)
	return 0


if __name__ == "__main__":
	sys.exit(main())
