#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""DSP boot-stream records: parse, check against the stock stream, append, split for WRITE_PROG.

A container is a sequence of little-endian 16-bit words: records `0 addr len words…` (PLOAD),
`1 addr len words…` (DLOAD), optionally closed by `2 addr` (BRANCH), as stored in the stock
firmware (doc/hw/dsp-boot.md facts 7–8).

FW89's DSP code is split in two (doc/spikes/S0.3-dsp-toolchain.md):
  boot records     DLOAD records and PLOADs of command routes (trampolines of IDs 53–66),
                   sent after the stock stream's records and before its BRANCH;
  runtime records  program code, copied into P-RAM with WRITE_PROG (ID 34) after the BRANCH,
                   because the stock start code clears the free P-RAM (dsp-memory-map.md fact 18).

  dspstream.py info CONTAINER
  dspstream.py check --stock STOCK FW89 [FW89 ...]
  dspstream.py append --stock STOCK --out OUT FW89 [FW89 ...]
  dspstream.py header --name NAME --out OUT.h [--symbols SYMS.json] FW89 [FW89 ...]
"""

import argparse
import json
import struct
import sys
from dataclasses import dataclass
from pathlib import Path

PLOAD, DLOAD, BRANCH = 0, 1, 2
MAX_RECORD_WORDS = 507
TRAMPOLINE_BASE = 0x1FC0
FIRST_ROUTED_ID, LAST_ROUTED_ID = 35, 66
FW89_IDS = range(53, 67)
P_RAM_END = 0x2000
D_SHARED = range(0xD000, 0xDC00)


class StreamError(Exception):
	pass


@dataclass
class Record:
	kind: int
	address: int
	words: list

	@property
	def end(self):
		return self.address + len(self.words)


def parse(data):
	if len(data) % 2:
		raise StreamError("odd container length")
	words = struct.unpack(f"<{len(data) // 2}H", data)
	records = []
	i = 0
	while i < len(words):
		kind = words[i]
		if kind == BRANCH:
			if i + 2 != len(words):
				raise StreamError(f"BRANCH at word {i} is not the last record")
			records.append(Record(BRANCH, words[i + 1], []))
			break
		if kind not in (PLOAD, DLOAD) or i + 3 > len(words):
			raise StreamError(f"bad record header at word {i}")
		address, count = words[i + 1], words[i + 2]
		if i + 3 + count > len(words) or address + count > 0x10000:
			raise StreamError(f"record at word {i} runs past the end")
		records.append(Record(kind, address, list(words[i + 3:i + 3 + count])))
		i += 3 + count
	return records


def serialize(records, branch=None):
	words = []
	for record in records:
		if record.kind == BRANCH:
			continue
		for start in range(0, len(record.words), MAX_RECORD_WORDS):
			chunk = record.words[start:start + MAX_RECORD_WORDS]
			words += [record.kind, record.address + start, len(chunk)] + chunk
	if branch is not None:
		words += [BRANCH, branch]
	return struct.pack(f"<{len(words)}H", *words)


def coalesce(records):
	"""Join records that continue each other (teak-assembler splits at 507 words)."""
	out = []
	for record in records:
		if out and out[-1].kind == record.kind and out[-1].end == record.address:
			out[-1].words += record.words
		else:
			out.append(Record(record.kind, record.address, list(record.words)))
	return out


def branch_of(records):
	return next((r.address for r in records if r.kind == BRANCH), None)


def load_map(records, kind):
	"""Sorted, merged (start, end) ranges loaded by records of one kind."""
	ranges = sorted((r.address, r.end) for r in records if r.kind == kind and r.words)
	merged = []
	for start, end in ranges:
		if merged and start <= merged[-1][1]:
			merged[-1] = (merged[-1][0], max(end, merged[-1][1]))
		else:
			merged.append((start, end))
	return merged


def free_program_range(stock):
	"""The P-RAM range below the trampoline table that the stock stream doesn't load."""
	end = max((e for s, e in load_map(stock, PLOAD) if s < TRAMPOLINE_BASE), default=0)
	return end, TRAMPOLINE_BASE


def trampoline_slot(address):
	"""The command ID whose two-word trampoline holds this P address, or None."""
	if TRAMPOLINE_BASE <= address < P_RAM_END:
		return FIRST_ROUTED_ID + (address - TRAMPOLINE_BASE) // 2
	return None


def split(records):
	"""(boot, runtime): routes and DLOADs go to boot, other program code to runtime."""
	boot, runtime = [], []
	for record in records:
		if record.kind == PLOAD and trampoline_slot(record.address) is None:
			runtime.append(record)
		elif record.kind != BRANCH:
			boot.append(record)
	return boot, runtime


def check(stock, fw89):
	"""Problems with FW89's records against the stock stream's layout, as strings."""
	problems = []
	free_start, free_end = free_program_range(stock)
	stock_p = load_map(stock, PLOAD)
	stock_d = load_map(stock, DLOAD)
	for record in fw89:
		where = f"{'PD'[record.kind]}:{record.address:04X}–{record.end - 1:04X}"
		if record.kind == PLOAD:
			if record.end > P_RAM_END:
				problems.append(f"{where}: beyond P-RAM")
			for address in range(record.address, record.end):
				route = trampoline_slot(address)
				if route is not None and route not in FW89_IDS:
					problems.append(f"{where}: overwrites the stock route of ID {route}")
					break
			if trampoline_slot(record.address) is None and not (
					free_start <= record.address and record.end <= free_end):
				problems.append(f"{where}: outside the free P-RAM "
					f"P:{free_start:04X}–{free_end - 1:04X}")
			if trampoline_slot(record.address) is not None and (record.address % 2 or len(
					record.words) % 2):
				problems.append(f"{where}: routes must be whole two-word trampolines")
		elif record.kind == DLOAD:
			if any(s < record.end and record.address < e for s, e in stock_d):
				problems.append(f"{where}: overlaps the stock stream's data")
			if record.address in D_SHARED or record.end - 1 in D_SHARED:
				problems.append(f"{where}: shared RAM is not loaded by DLOAD")
	for start, end in stock_p:
		for record in fw89:
			if record.kind == PLOAD and trampoline_slot(record.address) is None and \
					record.address < end and start < record.end:
				problems.append(f"P:{record.address:04X}: overlaps stock code "
					f"P:{start:04X}–{end - 1:04X}")
	return problems


def append(stock, boot):
	"""The stock stream with FW89's boot records inserted before its BRANCH."""
	branch = branch_of(stock)
	if branch is None:
		raise StreamError("the stock stream has no BRANCH")
	return [r for r in stock if r.kind != BRANCH] + list(boot) + [Record(BRANCH, branch, [])]


def c_array(name, words):
	lines = [f"static const uint16_t {name}[] = {{"]
	for start in range(0, len(words), 12):
		lines.append("\t" + ", ".join(f"0x{w:04X}" for w in words[start:start + 12]) + ",")
	lines.append("};")
	return lines


def header(name, records, symbols=None):
	"""C header with every record. `route` marks trampolines; other PLOADs are code that has to
	go through WRITE_PROG after the BRANCH (split())."""
	out = ["/* SPDX-License-Identifier: MIT */",
		"/* Generated by dsp/tools/dspstream.py from FW89's own DSP sources. Do not edit. */",
		"#pragma once", "", "#include <stdbool.h>", "#include <stdint.h>", "",
		"#ifndef FW89_DSP_RECORD_DEFINED", "#define FW89_DSP_RECORD_DEFINED",
		"struct fw89_dsp_record {", "\tuint16_t kind;\t/* 0 PLOAD, 1 DLOAD */",
		"\tuint16_t address;", "\tuint16_t words;", "\tbool route;", "\tconst uint16_t *data;",
		"};", "#endif", ""]
	for index, record in enumerate(records):
		out += c_array(f"{name}_record_{index}", record.words)
	out.append(f"static const struct fw89_dsp_record {name}_records[] = {{")
	for index, record in enumerate(records):
		route = record.kind == PLOAD and trampoline_slot(record.address) is not None
		out.append(f"\t{{ {record.kind}, 0x{record.address:04X}, {len(record.words)}, "
			f"{'true' if route else 'false'}, {name}_record_{index} }},")
	out.append("};")
	out.append(f"#define {name.upper()}_RECORDS {len(records)}")
	for symbol, value in sorted((symbols or {}).items()):
		out.append(f"#define {name.upper()}_{symbol.upper()} 0x{value:04X}")
	return "\n".join(out) + "\n"


def read(path):
	return parse(Path(path).read_bytes())


def describe(records):
	lines = []
	for record in records:
		if record.kind == BRANCH:
			lines.append(f"BRANCH P:{record.address:04X}")
		else:
			lines.append(f"{('PLOAD', 'DLOAD')[record.kind]} {'PD'[record.kind]}:{record.address:04X}"
				f" {len(record.words)} words")
	for kind in (PLOAD, DLOAD):
		ranges = ", ".join(f"{s:04X}–{e - 1:04X}" for s, e in load_map(records, kind))
		lines.append(f"{'PD'[kind]} loaded: {ranges or '-'}")
	return "\n".join(lines)


def main():
	parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
	sub = parser.add_subparsers(dest="command", required=True)
	info = sub.add_parser("info")
	info.add_argument("container")
	chk = sub.add_parser("check")
	chk.add_argument("--stock", required=True)
	chk.add_argument("fw89", nargs="+")
	app = sub.add_parser("append")
	app.add_argument("--stock", required=True)
	app.add_argument("--out", required=True)
	app.add_argument("fw89", nargs="+")
	hdr = sub.add_parser("header")
	hdr.add_argument("--name", required=True)
	hdr.add_argument("--out", required=True)
	hdr.add_argument("--symbols", help="JSON symbol map from dspasm.py, emitted as #defines")
	hdr.add_argument("fw89", nargs="+")
	args = parser.parse_args()
	try:
		if args.command == "info":
			print(describe(read(args.container)))
			return 0
		fw89 = coalesce(r for path in args.fw89 for r in read(path) if r.kind != BRANCH)
		if args.command == "header":
			symbols = None
			if args.symbols:
				symbols = {k: int(v, 16) for k, v in json.loads(Path(args.symbols).read_text()).items()}
			Path(args.out).write_text(header(args.name, fw89, symbols))
			return 0
		stock = read(args.stock)
		problems = check(stock, fw89)
		if args.command == "check" or problems:
			for problem in problems:
				print(f"dspstream: {problem}", file=sys.stderr)
			if args.command == "check" and not problems:
				start, end = free_program_range(stock)
				print(f"ok: free P-RAM P:{start:04X}–{end - 1:04X}")
			return 1 if problems else 0
		boot, runtime = split(fw89)
		if runtime:
			print(f"dspstream: {len(runtime)} program record(s) left out: the stock start code "
				"clears the free P-RAM; load them with WRITE_PROG", file=sys.stderr)
		Path(args.out).write_bytes(serialize(append(stock, boot), branch=branch_of(stock)))
		return 0
	except StreamError as error:
		print(f"dspstream: {error}", file=sys.stderr)
		return 1


if __name__ == "__main__":
	sys.exit(main())
