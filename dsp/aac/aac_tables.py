#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fixed-point tables of FW89's AAC-LC synthesis (doc/aac-dsp.md), shared by the DSP program and
the C model in services/audiod/decoder/src/aac_synth.c. Every value is computed here.

The tables lie at the XRAM addresses of dsp/aac/layout.inc; the C model reads them by those
addresses too, so the window runs and slots mean the same to both.
"""

import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LAYOUT = ROOT / "dsp/aac/layout.inc"
HEADER = ROOT / "services/audiod/decoder/src/aac_synth_tables.h"
sys.path.insert(0, str(ROOT / "dsp/mp3"))
from tables import c_array  # noqa: E402

P43_BITS = 19
FRAC_BITS = 14

# Window run words (doc/aac-dsp.md "Windows")
Y_BACK, NEG = 0x4000, 0x8000
W_BACK, SLOT_SHIFT = 0x4000, 11
ADD, CARRY = 0x4000, 0x8000
LONG_PREV, LONG_CUR, SHORT_PREV, SHORT_CUR, ONE, ZERO = range(6)


def layout():
	out = {}
	for line in LAYOUT.read_text().splitlines():
		m = re.match(r"^\.equ\s+(\w+)\s+((?:0x)?[0-9A-Fa-f]+)", line.split("//")[0].strip())
		if m:
			out[m.group(1)] = int(m.group(2), 16)
	return out


def q15(value):
	return max(-32768, min(32767, round(value * 32768)))


def so():
	return [q15(math.sin(math.pi * (2 * n + 1) / 4096)) for n in range(1024)]


def se():
	return [q15(math.sin(math.pi * m / 1024)) for m in range(513)]


def bessel_i0(x):
	total, term, k = 1.0, 1.0, 1
	while term > 1e-17 * total:
		term *= (x / (2 * k)) ** 2
		total += term
		k += 1
	return total


def kbd(length, alpha):
	"""The rising half of the KBD window of `length` samples (ISO 14496-3 4.6.11.3.2)."""
	quarter = length / 4
	kernel = [bessel_i0(math.pi * alpha * math.sqrt(1 - ((n - quarter) / quarter) ** 2))
		for n in range(length // 2 + 1)]
	total = sum(kernel)
	acc, out = 0.0, []
	for n in range(length // 2):
		acc += kernel[n]
		out.append(q15(math.sqrt(acc / total)))
	return out


def p43():
	return [round(q ** (4 / 3) * 2**P43_BITS) for q in range(352)]


def frac():
	return [round(2 ** (i / 4) * 2**FRAC_BITS) for i in range(4)]


def run(y, slot, w, count, p, y_back=False, neg=False, w_back=False, add=False, carry=False):
	return [y | (Y_BACK if y_back else 0) | (NEG if neg else 0),
		w | slot << SLOT_SHIFT | (W_BACK if w_back else 0),
		count | (ADD if add else 0) | (CARRY if carry else 0), p]


def templates():
	"""Window runs of the four window sequences: for each output position p of the frame's 2048
	(the first 1024 add the overlap and become PCM, the rest the new overlap), the IMDCT output
	x[p] = +-y[...] of the DCT-IV y, times the window."""
	rise = [run(512, LONG_PREV, 0, 512, 0),
		run(1023, LONG_PREV, 512, 512, 512, y_back=True, neg=True)]
	fall = [run(511, LONG_CUR, 1023, 512, 1024, y_back=True, neg=True, w_back=True),
		run(0, LONG_CUR, 511, 512, 1536, neg=True, w_back=True)]
	start = rise + [run(511, ONE, 0, 448, 1024, y_back=True, neg=True),
		run(63, SHORT_CUR, 127, 64, 1472, y_back=True, neg=True, w_back=True),
		run(0, SHORT_CUR, 63, 64, 1536, neg=True, w_back=True),
		run(64, ZERO, 0, 448, 1600, neg=True)]
	stop = [run(512, ZERO, 0, 448, 0), run(960, SHORT_PREV, 0, 64, 448),
		run(1023, SHORT_PREV, 64, 64, 512, y_back=True, neg=True),
		run(959, ONE, 0, 448, 576, y_back=True, neg=True)] + fall
	short = [run(0, ZERO, 0, 448, 0)]
	for w in range(8):
		b, pw, rising = 128 * w, 448 + 128 * w, SHORT_PREV if w == 0 else SHORT_CUR
		short += [run(b + 64, rising, 0, 64, pw, add=w > 0),
			run(b + 127, rising, 64, 64, pw + 64, y_back=True, neg=True, add=w > 0),
			run(b + 63, SHORT_CUR, 127, 64, pw + 128, y_back=True, neg=True, w_back=True,
				carry=True),
			run(b, SHORT_CUR, 63, 64, pw + 192, neg=True, w_back=True, carry=True)]
	short += [run(0, ZERO, 0, 64, 1472, add=True), run(0, ZERO, 0, 64, 1536, add=True),
		run(0, ZERO, 0, 448, 1600)]
	return [rise + fall, start, short, stop]


def check_runs(seqs):
	for seq, runs in enumerate(seqs):
		at = 0
		for words in runs:
			count, p = words[2] & 0x3FF, words[3]
			if p % 64 or count % 64 or (p < 1024 < p + count):
				raise ValueError(f"sequence {seq}: run at {p} breaks a chunk or crosses 1024")
			if words[2] & CARRY:
				continue
			if p != at:
				raise ValueError(f"sequence {seq}: output {at} skipped")
			at = p + count
		if at != 2048:
			raise ValueError(f"sequence {seq}: ends at {at}")


def regions():
	"""The table words by address: [(address, words)]."""
	lay = layout()
	seqs = templates()
	check_runs(seqs)
	words32 = [w for v in p43() for w in (v & 0xFFFF, v >> 16)]
	shapes = [lay["SO"], 1, lay["KBDL"], 1, lay["SE"] + 2, 4, lay["KBDS"], 1]
	tpl, runs = [], []
	for seq in seqs:
		tpl += [lay["RUNS"] + len(runs), len(seq)]
		runs += [w for r in seq for w in r]
	# V_M, V_E, V_PF, V_FS, V_PB, V_QS, V_BLK of the long and the short transforms
	params = [1024, -1, lay["SO"], 1, lay["SO"] + 1023, 1, 1,
		128, 2, lay["SE"] + 2, 4, lay["SE"] + 510, 8, 8]
	slots = [0] * 8 + [lay["ONE"], 0, lay["ZERO"], 0]
	a = {lay["SO"]: so(), lay["SE"]: se(), lay["KBDS"]: kbd(256, 6), lay["P43"]: words32[:512],
		lay["FRAC"]: frac(), lay["ONE"]: [0x7FFF], lay["ZERO"]: [0], lay["SHAPES"]: shapes,
		lay["TPL"]: tpl, lay["RUNS"]: runs, lay["PARAMS"]: params, lay["SLOTS"]: slots}
	order = sorted(a)
	for at, nxt in zip(order, order[1:]):
		if at + len(a[at]) > nxt:
			raise ValueError(f"table at {at:04X} overlaps {nxt:04X}")
	if order[-1] + len(a[order[-1]]) > lay["TABLES_END"]:
		raise ValueError("tables pass TABLES_END")
	base = order[0]
	flat = [0] * (order[-1] + len(a[order[-1]]) - base)
	for at, words in a.items():
		flat[at - base:at - base + len(words)] = [w & 0xFFFF for w in words]
	kbdl = kbd(2048, 4)
	if lay["KBDL"] + len(kbdl) > lay["KBDL_END"]:
		raise ValueError("KBDL too long")
	if lay["P43_HIGH"] < lay["C_END"] or lay["P43_HIGH"] + len(words32) - 512 > 0x3ACA:
		raise ValueError("high P43 outside reserved XRAM")
	return [(base, flat), (lay["KBDL"], [w & 0xFFFF for w in kbdl]), (lay["P43_HIGH"], words32[512:])]


def header():
	(a_base, a_words), (b_base, b_words), (_, high) = regions()
	lay = layout()
	names = ("SO", "SE", "KBDS", "KBDL", "P43", "FRAC", "ONE", "ZERO", "SHAPES", "TPL", "RUNS",
		"OV0", "OV1", "X0", "X1", "C", "T", "JOB")
	parts = [
		"/* SPDX-License-Identifier: MIT */",
		"/* Generated by dsp/aac/aac_tables.py (dsp/aac/gen.py); do not edit. */",
		"#pragma once",
		"#include <stdint.h>",
		"",
		*[f"#define AAC_DSP_{n} 0x{lay[n]:04X}u" for n in names],
		f"#define AAC_DSP_TAB_A 0x{a_base:04X}u",
		f"#define AAC_DSP_TAB_B 0x{b_base:04X}u",
		"",
		c_array("aac_synth_tab_a", "uint16_t", a_words, 16),
		c_array("aac_synth_tab_b", "uint16_t", b_words, 16),
		c_array("aac_synth_high", "uint16_t", high, 16),
		"",
	]
	return "\n".join(parts)


if __name__ == "__main__":
	HEADER.write_text(header())
