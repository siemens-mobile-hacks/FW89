#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89 TeakLite assembler front end.

Wraps Teakra's teak-assembler (siemens-mobile-hacks fork, see dsp/tools/teakra.lock) and adds what
it lacks: labels, constants and relative branch offsets.

Source syntax is teak-assembler's, one instruction per line, plus:
  .include "FILE"        insert FILE (relative to the including file)
  .equ NAME VALUE        constant (hex without prefix, or 0x.., or decimal with a trailing 'd')
  name:                  label at the current program or data address
  {NAME} / {NAME+N}      replaced by the 4-digit hex value of a label or constant (N hex)
  brr {label} COND       relative branch; the offset is computed from the label

Teakra assembles for the 3DS's Teak, which the PMB887x's TeakLite doesn't match everywhere. Memory
operands through r6 or r7 are refused: the TeakLite addresses memory through r0-r5 only
(doc/hw/dsp-memory-map.md fact 23). So is a bkrep block of one word, which the TeakLite runs one
time fewer than asked (doc/hw/dsp-boot.md fact 28).

Output: a container of PLOAD/DLOAD records (no BRANCH; see dspstream.py), and a JSON symbol map.

  dspasm.py SOURCE.asm --out OUT.bin [--symbols OUT.json] [--listing OUT.lst]
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dspstream  # noqa: E402

TOOLS = Path(__file__).resolve().parent
DEFAULT_TEAKRA = TOOLS.parent.parent / "build" / "teakra" / "bin"

LABEL = re.compile(r"^([A-Za-z_]\w*):$")
EQU = re.compile(r"^\.equ\s+([A-Za-z_]\w*)\s+(\S+)$")
SEGMENT = re.compile(r"^segment\s+([pd])\s+(\S+)$")
BKREP = re.compile(r"^bkrep\s.*\$\{([A-Za-z_]\w*)\}$")
REF = re.compile(r"\{([A-Za-z_]\w*)(?:\s*([+-])\s*([0-9A-Fa-f]+))?\}")
BRR = re.compile(r"^brr\s+\{([A-Za-z_]\w*)\}\s+(\w+)$")
INCLUDE = re.compile(r'^\.include\s+"([^"]+)"$')
R67_OPERAND = re.compile(r"\[r[67]\b")


class AsmError(Exception):
	pass


def find_tool(name):
	env = os.environ.get("TEAK_" + name.split("-")[1].upper())
	for candidate in (env, DEFAULT_TEAKRA / name, shutil.which(name)):
		if candidate and Path(candidate).is_file() and os.access(candidate, os.X_OK):
			return str(candidate)
	raise AsmError(f"{name} not found; run dsp/tools/build-teakra.sh or set TEAK_"
		f"{name.split('-')[1].upper()}")


def parse_number(text):
	if text.lower().endswith("d") and text[:-1].isdigit():
		return int(text[:-1], 10)
	return int(text[2:] if text.lower().startswith("0x") else text, 16)


def read_source(path, depth=0):
	if depth > 8:
		raise AsmError(f"{path}: .include nested too deeply")
	lines = []
	for number, raw in enumerate(Path(path).read_text().splitlines(), 1):
		text = raw.split("//", 1)[0].strip()
		include = INCLUDE.match(text)
		if include:
			lines += read_source(Path(path).parent / include.group(1), depth + 1)
		elif R67_OPERAND.search(text):
			raise AsmError(f"{Path(path).name}:{number}: the TeakLite can't address memory through r6 or r7")
		elif text:
			lines.append((f"{Path(path).name}:{number}", text))
	return lines


def substitute(text, symbols, number, allow_missing=False):
	def value(match):
		name, sign, offset = match.groups()
		if name not in symbols:
			if allow_missing:
				return "0000"
			raise AsmError(f"line {number}: undefined symbol {name}")
		result = symbols[name] + (int(offset, 16) if offset else 0) * (-1 if sign == "-" else 1)
		if not 0 <= result <= 0xFFFF:
			raise AsmError(f"line {number}: {match.group(0)} out of range")
		return f"{result:04x}"

	return REF.sub(value, text)


def run_assembler(assembler, text, workdir):
	source = Path(workdir) / "in.asm"
	output = Path(workdir) / "out.bin"
	source.write_text(text)
	result = subprocess.run([assembler, "--entry", "0000", str(source), str(output)],
		capture_output=True, text=True)
	if result.returncode != 0:
		raise AsmError((result.stdout + result.stderr).strip())
	return output.read_bytes()


def instruction_sizes(assembler, instructions, workdir):
	"""Assemble each distinct instruction once, alone in its own segment, to learn its length."""
	distinct = sorted(set(instructions))
	if not distinct:
		return {}
	text = "".join(f"segment p {index * 4:04X}\n{line}\n" for index, line in enumerate(distinct))
	records = dspstream.parse(run_assembler(assembler, text, workdir))
	sizes = {}
	for record in records:
		if record.kind == dspstream.PLOAD:
			sizes[distinct[record.address // 4]] = len(record.words)
	missing = [line for line in distinct if line not in sizes]
	if missing:
		raise AsmError(f"teak-assembler produced no words for: {missing[0]}")
	return sizes


def placeholder(line):
	"""The instruction with references replaced by a value of the same width."""
	match = BRR.match(line)
	if match:
		return f"brr 0x0000 {match.group(2)}"
	return REF.sub("0000", line)


def layout(lines, sizes_of):
	"""First pass: addresses of every label, given the constants."""
	symbols = {}
	space, address = None, None
	sizes, repeats = {}, []
	for number, text in lines:
		equ = EQU.match(text)
		if equ:
			symbols[equ.group(1)] = parse_number(substitute(equ.group(2), symbols, number))
			continue
		segment = SEGMENT.match(text)
		if segment:
			space = segment.group(1)
			address = int(substitute(segment.group(2), symbols, number), 16)
			continue
		label = LABEL.match(text)
		if label:
			if address is None:
				raise AsmError(f"line {number}: label outside a segment")
			if label.group(1) in symbols:
				raise AsmError(f"line {number}: {label.group(1)} defined twice")
			symbols[label.group(1)] = address
			continue
		if address is None:
			raise AsmError(f"line {number}: instruction outside a segment")
		size = 1 if text.startswith("data ") else sizes_of(placeholder(text))
		sizes[address] = size
		end = BKREP.match(text)
		if end:
			repeats.append((number, address + size, end.group(1)))
		address += size
	for number, start, end in repeats:
		if end in symbols and symbols[end] - start + sizes.get(symbols[end], 0) < 2:
			raise AsmError(f"line {number}: bkrep block of one word")
	return symbols


def render(lines, symbols, sizes_of):
	"""Second pass: the teak-assembler source with every reference resolved, and the expected
	size of every segment."""
	out = []
	segments = {}
	key, address = None, None
	for number, text in lines:
		if EQU.match(text) or LABEL.match(text):
			continue
		segment = SEGMENT.match(text)
		if segment:
			if key:
				segments[key] = address - key[1]
			address = int(substitute(segment.group(2), symbols, number), 16)
			key = (segment.group(1), address)
			out.append(f"segment {segment.group(1)} {address:04X}")
			continue
		size = 1 if text.startswith("data ") else sizes_of(placeholder(text))
		branch = BRR.match(text)
		if branch:
			target = branch.group(1)
			if target not in symbols:
				raise AsmError(f"line {number}: undefined label {target}")
			offset = symbols[target] - (address + 1)
			if not -64 <= offset <= 63:
				raise AsmError(f"line {number}: brr to {target} out of range ({offset})")
			text = f"brr 0x{offset & 0xFFFF:04x} {branch.group(2)}"
		else:
			text = substitute(text, symbols, number)
		out.append(text)
		address += size
	if key:
		segments[key] = address - key[1]
	return "\n".join(out) + "\n", segments


def assemble(source, assembler=None, disassembler=None):
	"""Returns (records, symbols, listing)."""
	assembler = assembler or find_tool("teak-assembler")
	lines = read_source(source)
	instructions = [placeholder(text) for _, text in lines
		if not (EQU.match(text) or LABEL.match(text) or SEGMENT.match(text) or text.startswith("data "))]
	with tempfile.TemporaryDirectory(prefix="dspasm-", dir=os.environ.get("TMPDIR")) as workdir:
		sizes = instruction_sizes(assembler, instructions, workdir)
		symbols = layout(lines, sizes.__getitem__)
		text, segments = render(lines, symbols, sizes.__getitem__)
		records = dspstream.coalesce(r for r in dspstream.parse(run_assembler(assembler, text,
			workdir)) if r.kind != dspstream.BRANCH)
		built = {("p" if r.kind == dspstream.PLOAD else "d", r.address): len(r.words)
			for r in records}
		for (space, start), size in segments.items():
			if size and built.get((space, start)) != size:
				raise AsmError(f"segment {space} {start:04X}: expected {size} words, "
					f"teak-assembler produced {built.get((space, start))}")
		listing = None
		if disassembler:
			image = Path(workdir) / "image.bin"
			image.write_bytes(dspstream.serialize(records, branch=0))
			listing_path = Path(workdir) / "image.lst"
			subprocess.run([disassembler, str(image), str(listing_path)], check=True,
				capture_output=True)
			listing = listing_path.read_text()
			if "[ERROR]" in listing:
				raise AsmError("the disassembler rejects an instruction; see the listing")
	return records, symbols, listing


def main():
	parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
	parser.add_argument("source")
	parser.add_argument("--out", required=True, help="container of PLOAD/DLOAD records")
	parser.add_argument("--symbols", help="JSON map of labels and constants")
	parser.add_argument("--listing", help="disassembly of the output")
	args = parser.parse_args()
	try:
		disassembler = find_tool("teak-disassembler") if args.listing else None
		records, symbols, listing = assemble(args.source, disassembler=disassembler)
	except AsmError as error:
		print(f"dspasm: {args.source}: {error}", file=sys.stderr)
		return 1
	Path(args.out).write_bytes(dspstream.serialize(records))
	if args.symbols:
		Path(args.symbols).write_text(json.dumps(
			{name: f"{value:04X}" for name, value in sorted(symbols.items())}, indent=1) + "\n")
	if args.listing:
		Path(args.listing).write_text(listing)
	return 0


if __name__ == "__main__":
	sys.exit(main())
