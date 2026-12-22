#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generates FW89's MP3 synthesis (doc/mp3-dsp.md): platform/dsp/dsp_mp3_code.h (the worker,
the job program, the idle-loop hook and the tables as records) from dsp/mp3/*.asm, and
services/audiod/decoder/src/mp3_synth_tables.h (the C model's tables) from tables.py. Both
headers are committed, so a firmware build needs no Teakra tools.

  dsp/mp3/gen.py                    write the headers
  dsp/mp3/gen.py --check            exit 1 if a committed header differs, 77 without the tools
  dsp/mp3/gen.py --container FILE   also write every record as one container (host tests)
"""

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "dsp/tools"))
sys.path.insert(0, str(ROOT / "dsp/mp3"))
import dspasm  # noqa: E402
import dspstream  # noqa: E402
import tables  # noqa: E402

HEADER = ROOT / "platform/dsp/dsp_mp3_code.h"
SKIP = 77
EXPORTED = ("EQ_COUNT", "EQ_STATE", "EQ_COEFF", "EQ_CODE", "HOOK", "WORKER", "worker_end", "SYNTH", "synth_end", "OVERLAY_END", "OV0", "STATE_END",
	"X0", "X_END", "Y", "SCRATCH_END", "P43", "CONTROL_END", "FROM", "PENDING", "DONE", "POS0",
	"WR", "CUR", "JOB", "JOB_END", "FIFO_A", "FIFO_A_WORDS", "FIFO_B", "FIFO_END", "FIFO_WORDS", "REQ",
	"TAKE", "ACK", "GAIN", "WIN", "YRAM_END", "MAGIC", "SILENCE", "APPEND")


def words32(values):
	out = []
	for v in values:
		out += [v & 0xFFFF, (v >> 16) & 0xFFFF]
	return out


def table_records(symbols):
	cs, ca = tables.alias()
	rows, col_a, col_b = tables.window()
	flat = lambda rows: [v & 0xFFFF for row in rows for v in row]  # noqa: E731
	data = [
		("P43", words32(tables.p43()[:256])),
		("P43_HIGH", words32(tables.p43()[256:])),
		("DCT", flat(tables.dct())),
		("COLS", [w & 0xFFFF for a, b in zip(col_a, col_b) for w in (64 * a, 64 * b - 2)]),
		("WIN", flat(rows)),
		("IL", flat(tables.imdct_long())),
		("IS", flat(tables.imdct_short())),
		("LW", flat(tables.long_windows())),
		("SW", [v & 0xFFFF for v in tables.short_window()]),
		("AL", [v & 0xFFFF for i in range(8) for v in (cs[i], -ca[i], cs[i], ca[i])]),
	]
	return [dspstream.Record(dspstream.DLOAD, symbols[name], words) for name, words in data]


def check_layout(symbols, tabs):
	ends = {"P43": "DCT", "DCT": "COLS", "COLS": "FROM", "WIN": "IL", "IL": "IS", "IS": "LW",
		"LW": "SW", "SW": "AL", "AL": "YRAM_END"}
	for record in tabs:
		if record.address == symbols["P43_HIGH"]:
			if record.address < symbols["X_END"] or record.end > 0x3ACA:
				raise dspasm.AsmError("high P43 outside reserved XRAM")
			continue
		name = next(k for k, v in symbols.items() if v == record.address and k in ends)
		if record.end > symbols[ends[name]]:
			raise dspasm.AsmError(f"table {name} overlaps {ends[name]}")


def generate():
	core, symbols, _ = dspasm.assemble(ROOT / "dsp/mp3/core.asm")
	synth, synth_symbols, _ = dspasm.assemble(ROOT / "dsp/mp3/synth.asm")
	hook, _, _ = dspasm.assemble(ROOT / "dsp/mp3/hook.asm")
	eq, _, _ = dspasm.assemble(ROOT / "dsp/mp3/eq.asm")
	if len(eq) != 1 or eq[0].end > symbols["WORKER"]:
		raise ValueError("EQ overlaps PCM worker")
	symbols.update(synth_symbols)
	if symbols["synth_end"] > symbols["OVERLAY_END"] or symbols["worker_end"] > 0x1FC0:
		raise dspasm.AsmError("MP3 program outside its P-RAM")
	tabs = table_records(symbols)
	check_layout(symbols, tabs)
	exported = {name: symbols[name] for name in EXPORTED}
	def body(name, records):
		return dspstream.header(name, records).split("#endif\n", 1)[1]
	text = dspstream.header("fw89_dsp_mp3_core", dspstream.coalesce(core), exported)
	text += body("fw89_dsp_mp3_synth", dspstream.coalesce(synth))
	text += body("fw89_dsp_mp3_eq", eq)
	text += body("fw89_dsp_mp3_hook", hook)
	text += body("fw89_dsp_mp3_tables", tabs)
	return text, core + synth + tabs


def main():
	parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
	parser.add_argument("--check", action="store_true")
	parser.add_argument("--container")
	args = parser.parse_args()
	model = tables.header()
	if args.check and tables.HEADER.read_text() != model:
		print(f"gen.py: {tables.HEADER.relative_to(ROOT)} is stale; run dsp/mp3/gen.py",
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
			print(f"gen.py: {HEADER.relative_to(ROOT)} is stale; run dsp/mp3/gen.py",
				file=sys.stderr)
			return 1
		print("gen.py: MP3 headers are current")
		return 0
	HEADER.write_text(text)
	tables.HEADER.write_text(model)
	return 0


if __name__ == "__main__":
	sys.exit(main())
