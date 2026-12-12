#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Transmit power against the stock (G6, D38): the stock firmware of the base flash and the FW89
debug image each boot on the emulator's built-in cell with the TPU and RF traced, up to their first
uplink burst (the access burst at MS_TXPWR_MAX_CCH, PCL 5 on the built-in cell). Compared, each
taken from the two traces at run time (no committed values: they are the phone's calibration):
  - the RF init telegrams up to R7, the R6 sub-registers 4-7 with the AM loop's calibration
    (doc/hw/gsm-l1-rf.md fact 25);
  - the burst's telegrams: the transmit R1, R3 (the PA telegram) and the R4 after it, and their
    times from the R1 (the strobes, within 2 us);
  - the power ramp in the TPU's ramp RAM (TPU RAM 0x380-0x40C) when the R1 goes out
    (doc/hw/gsm-l1-calibration.md fact 36).

  test/emu/tx_power_test.py [--board el71|s75 ...] [--arfcn N ...] [--name PREFIX] [--no-build]

--arfcn picks the built-in cell's channel (512, DCS 1800, by default; 1-124 GSM 900); several
run one after another. Needs FW89_FULLFLASH_<BOARD>; exits 77 ("skip") without any. The traces
are build/run/<name>-<board>-<arfcn>-{stock,fw89}/trace.log; the instances are stopped.
"""
import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SKIP = 77
RAMP_FIRST, RAMP_LAST = 0x380, 0x40C
STROBE_US = 2.0
LINE = re.compile(r"\[\s*([0-9.]+)\] \[(TPU|RF)\]\s+WRITE\[\d\] (\S+): ([0-9A-F]+)")


def emu(*args):
	return subprocess.run([sys.executable, str(ROOT / "tools/emu/emu.py"), *map(str, args)], cwd=ROOT,
	                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")


class Burst:
	"""Reads a trace as it grows, up to the first burst's R4."""

	def __init__(self):
		self.init = []      # RF telegrams up to the first R7
		self.init_done = False
		self.ram = {}       # ramp RAM offset -> value
		self.last_r1 = None
		self.burst = []     # (t, reg, value): R1, R3, R4
		self.ramp = None

	def done(self):
		return len(self.burst) == 3

	def line(self, text):
		m = LINE.search(text)
		if not m:
			return
		t, unit, where, value = float(m.group(1)), m.group(2), m.group(3), int(m.group(4), 16)
		if unit == "TPU":
			off = int(where, 16) - 0xF6401000
			if RAMP_FIRST <= off <= RAMP_LAST:
				self.ram[off] = value
			return
		reg = int(where.rstrip(":"), 16)
		if not self.init_done:
			self.init.append((reg, value))
			self.init_done = reg == 7
			return
		if self.burst:
			if len(self.burst) < 3:
				self.burst.append((t, reg, value))
			return
		if reg == 1:
			self.last_r1 = (t, reg, value)
		elif reg == 3 and self.last_r1:
			self.burst = [self.last_r1, (t, reg, value)]
			self.ramp = dict(self.ram)


def trace(inst, flash, board, arfcn, timeout):
	"""Boots flash with the traces until the first burst; the trace's Burst, or a failure."""
	run_dir = ROOT / "build/run" / inst
	log = run_dir / "trace.log"
	log.unlink(missing_ok=True)
	cell = ["--gsm-arfcn", arfcn] if arfcn != 512 else []
	r = emu("start", inst, "--device", f"siemens-{board}", "--flash", flash, "--accessory", "data-cable",
	        "--serial", "--trace-io", "TPU,RF", "--trace-time", *cell)
	if r.returncode != 0:
		return None, f"{inst}: the emulator didn't start: {r.stdout.strip()[-200:]}"
	b = Burst()
	end = time.monotonic() + timeout
	try:
		while not log.exists() and time.monotonic() < end:
			time.sleep(0.5)
		with open(log, errors="replace") as f:
			rest = ""
			while not b.done() and time.monotonic() < end:
				chunk = f.read(1 << 22)
				if not chunk:
					time.sleep(0.5)
					continue
				lines = (rest + chunk).split("\n")
				rest = lines.pop()
				for text in lines:
					b.line(text)
					if b.done():
						break
	finally:
		emu("stop", inst)
	if not b.done():
		return None, f"{inst}: no uplink burst in the trace within {timeout:.0f} s"
	return b, None


def compare(stock, fw):
	failures = []
	if stock.init != fw.init:
		failures.append("RF init telegrams differ: stock " +
		                " ".join(f"R{r}={v:06X}" for r, v in stock.init) + "; FW89 " +
		                " ".join(f"R{r}={v:06X}" for r, v in fw.init))
	for i, what in enumerate(["transmit R1", "R3", "R4 after the burst"]):
		(ts, rs, vs), (tf, rf, vf) = stock.burst[i], fw.burst[i]
		if (rs, vs) != (rf, vf):
			failures.append(f"{what}: stock R{rs}={vs:06X}, FW89 R{rf}={vf:06X}")
		ds = (ts - stock.burst[0][0]) * 1e6
		df = (tf - fw.burst[0][0]) * 1e6
		if abs(ds - df) > STROBE_US:
			failures.append(f"{what}: {df:.1f} us after the R1, the stock's {ds:.1f} us")
	differ = [off for off in range(RAMP_FIRST, RAMP_LAST + 4, 4)
	          if stock.ramp.get(off, 0) != fw.ramp.get(off, 0)]
	if differ:
		failures.append(f"ramp RAM differs at {len(differ)} words (TPU RAM " +
		                ", ".join(f"0x{o:03X}" for o in differ[:6]) + ")")
	if not any(stock.ramp.get(off, 0) for off in range(RAMP_FIRST, RAMP_LAST + 4, 4)):
		failures.append("the stock wrote no ramp before its burst: nothing compared")
	return failures


def main():
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--board", action="append", choices=["el71", "s75"])
	parser.add_argument("--arfcn", action="append", type=int)
	parser.add_argument("--name", default="tx-power")
	parser.add_argument("--timeout", type=float, default=900,
	                    help="host seconds per boot: a guard only; the trace decides")
	parser.add_argument("--no-build", action="store_true")
	args = parser.parse_args()

	ran, ok = 0, True
	for board in args.board or ["el71", "s75"]:
		base = os.environ.get(f"FW89_FULLFLASH_{board.upper()}")
		if not base:
			print(f"{board}: skipped (FW89_FULLFLASH_{board.upper()} not set)")
			continue
		ran += 1
		if not args.no_build and subprocess.run(
		        [sys.executable, str(ROOT / "tools/fw89.py"), "build", "--board", board, "--debug"],
		        cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT).returncode != 0:
			print(f"FAIL {board}: the build failed")
			ok = False
			continue
		flash = ROOT / "tmp" / f"{args.name}-{board}-flash" / "flash.bin"
		flash.parent.mkdir(parents=True, exist_ok=True)
		if subprocess.run([sys.executable, str(ROOT / "tools/fw89.py"), "flash", "--board", board, "--debug",
		                   "--no-samples", "--out", str(flash)], cwd=ROOT, stdout=subprocess.DEVNULL,
		                  stderr=subprocess.STDOUT).returncode != 0:
			print(f"FAIL {board}: flash failed")
			ok = False
			continue
		for arfcn in args.arfcn or [512]:
			name = f"{args.name}-{board}-{arfcn}"
			stock, err = trace(f"{name}-stock", base, board, arfcn, args.timeout)
			fw, err2 = (None, None) if err else trace(f"{name}-fw89", flash, board, arfcn, args.timeout)
			failures = [e for e in (err, err2) if e] or compare(stock, fw)
			for f in failures:
				print(f"FAIL {board} ARFCN {arfcn}: {f}")
			if failures:
				ok = False
				continue
			r1, r3, r4 = fw.burst
			print(f"PASS {board} ARFCN {arfcn}: init telegrams ({len(fw.init)}), R1 {r1[2]:06X}, "
			      f"R3 {r3[2]:06X} at +{(r3[0] - r1[0]) * 1e6:.1f} us, R4 at +{(r4[0] - r1[0]) * 1e6:.1f} us, "
			      f"ramp RAM ({(RAMP_LAST - RAMP_FIRST) // 4 + 1} words) as the stock's")
	if not ran:
		return SKIP
	return 0 if ok else 1


if __name__ == "__main__":
	sys.exit(main())
