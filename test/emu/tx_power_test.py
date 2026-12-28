#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Transmit power against the stock (G6, D38): the stock firmware of the base flash and the FW89
debug image each boot on the emulator's built-in cell with the TPU and RF traced, up to their first
uplink burst (the access burst at MS_TXPWR_MAX_CCH, PCL 5 on the built-in cell). Compared, each
taken from the two traces at run time (no committed values: they are the phone's calibration):
  - the RF init telegrams up to R7, the R6 sub-registers 4-7 with the AM loop's calibration
    (doc/hw/gsm-l1-rf.md fact 25); on the E71's Bright 6PLA the first init window's, which starts
    with R4, R7 with the AFC sub-range and R5 sub-registers 3-6 with the AM loop's
    (doc/hw/gsm-l1-rf-bright6pla.md facts 8-10);
  - the burst's telegrams: the transmit R1, R3 (the PA telegram) and the R4 after it (the
    Bright's R6), and their times from the R1 (the strobes, within 2 us);
  - on the S68, the enabled transmit events including PA gating and the one-byte R3
    (board-s68.md, TPU windows). The S68 has no AM loop,
  - the power ramp in the TPU's ramp RAM (TPU RAM 0x380-0x40C) when the R1 goes out
    (doc/hw/gsm-l1-calibration.md fact 36).
Both run at the emulator's board temperature input (analog M_0, 9300 Ohm, about 22 C, state 1).
FW89 alone is then booted at two inputs and its `fw89 telephony report` must show the
temperature read and the ramp's state: 9300 Ohm (state 1) and 3 kOhm (about 63 C, state 2)
(doc/hw/battery.md facts 28-36). M_0 is the emulator's thermistor with its shunt: a board file
sets the temperature that presents each resistance.

  test/emu/tx_power_test.py [--board el71|e71|s75|c81|s68 ...] [--arfcn N ...] [--name PREFIX] [--no-build]

--arfcn picks the built-in cell's channel (512, DCS 1800, by default; 1-124 GSM 900); several
run one after another. Needs FW89_FULLFLASH_<BOARD>; exits 77 ("skip") without any. The traces
are build/run/<name>-<board>-<arfcn>-{stock,fw89}/trace.log, the temperature runs'
build/run/<name>-<board>-temp-<ohm>/serial.log; the instances are stopped.
"""
import argparse
from collections import deque
import math
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/emu"))
sys.path.insert(0, str(ROOT / "tools/boardgen"))
import emu as emu_driver  # noqa: E402
from bsp import parse_toml  # noqa: E402

SKIP = 77
# M_0 inputs for FW89 alone, the state block 15 gives on the EL71 and S75 flashes, and the
# temperature range in 0.1 K.
FW89_TEMPERATURES = [(9300, 1, (2880, 3030)), (3000, 2, (3280, 3430))]
TEMP_LINE = re.compile(r"telephony: l1 tx temperature=(\d+)\.(\d)K \(\S+\) state=(\d) (.*)")
RAMP_FIRST, RAMP_LAST = 0x380, 0x40C
STROBE_US = 2.0
INIT_GAP = 0.001  # s: the Bright's first init ends at the first pause this long (its first is R4)
LINE = re.compile(r"\[\s*([0-9.]+)\] \[(TPU|RF)\]\s+WRITE\[\d\] (\S+): ([0-9A-F]+)")


def emu(*args):
	return subprocess.run([sys.executable, str(ROOT / "tools/emu/emu.py"), *map(str, args)], cwd=ROOT,
	                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")


class TxEvents:
	"""Recover the enabled S68 transmit events from the two TPU RAM banks.

	TGER selects the next frame. Compare telegram triggers by their function
	(R1, R3, R4), since work-table slot numbers depend on the bank and driver.
	"""

	def __init__(self):
		self.words = {}
		self.first = self.end = 0
		self.pending = deque()
		self.guards = 0
		self.published = False

	def write(self, addr, value):
		if 0xF6401800 <= addr < 0xF6402000:
			self.words[(addr - 0xF6401800) // 4] = value
		elif addr == 0xF640003C:
			self.end = value
		elif addr == 0xF6400040:
			self.first = value
			self.published = True
		elif addr == 0xF6400044:
			if not self.published and value == 0x80000001:
				self.guards += 1
			self.published = False
			if not value & 2:
				return
			# Each enabled TX program has one R3. Stock may publish the next
			# frame before this R3, while FW89 publishes it after the burst.
			events = tuple(self.events(value))
			if any(group == 1 and (trigger >> 6 & 31) == 8 for _, group, _, trigger in events):
				self.pending.append(events)

	def events(self, mask):
		for i in range(self.first, self.end, 3):
			control, tick, lo = (self.words.get(j, 0) for j in range(i, i + 3))
			group = control >> 9 & 31
			# Stock packet windows put the second ADC trigger in group 10.
			if group == 10 and lo == 1 << 11 and mask & (1 << 10):
				group = 1
			if group not in (1, 2, 3, 15, 20, 21) or not mask & (1 << group):
				continue
			op = control >> 14
			if op == 3 and not tick:
				continue
			trigger = lo | (control & 511) << 16 | (tick >> 15) << 25
			if 8 <= (lo & 63) < 48:
				# The actual register, payload and width are checked on the RF bus.
				trigger &= ~63
				trigger |= 4 if op == 2 else 3 if group == 20 else 1
			yield (op, group, tick & 0x7FFF, trigger)


class Burst:
	"""Reads a trace as it grows, up to the first burst's R4."""

	def __init__(self, events=None):
		self.events = events or TxEvents()
		self.tx_events = ()
		self.widths = []
		self.init = []      # RF telegrams up to the first R7
		self.init_done = False
		self.last_t = 0.0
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
			addr = int(where, 16)
			self.events.write(addr, value)
			off = addr - 0xF6401000
			if RAMP_FIRST <= off <= RAMP_LAST:
				self.ram[off] = value
			return
		width = int(text.split("WRITE[", 1)[1][0])
		reg = int(where.rstrip(":"), 16)
		if not self.init_done:
			if self.init and self.init[0][0] == 4 and t - self.last_t > INIT_GAP:
				self.init_done = True
			else:
				self.init.append((reg, value))
				self.last_t = t
				self.init_done = reg == 7 and self.init[0][0] != 4
				return
		if self.burst:
			if len(self.burst) < 3:
				self.burst.append((t, reg, value))
				self.widths.append(width)
			return
		if reg == 1:
			self.last_r1 = (t, reg, value)
			self.widths = [width]
		elif reg == 3 and self.last_r1:
			self.widths.append(width)
			self.tx_events = self.events.pending.popleft() if self.events.pending else ()
			self.burst = [self.last_r1, (t, reg, value)]
			self.ramp = dict(self.ram)


def thermistor_c(ohm):
	"""The temperature in whole C (what the board file takes) at which the emulator's M_0 circuit
	(VCXO_TEMP: an NTC with a shunt, include/mixins/siemens-analog.toml) presents ohm; its
	coldest, -40 C, at or above the shunt."""
	mixin = emu_driver.emulator_boards() / "include/mixins/siemens-analog.toml"
	ntc = parse_toml(mixin)["peripheral"]["VCXO_TEMP"]["props"]
	if ohm >= ntc["shunt"]:
		return -40
	r = ohm * ntc["shunt"] / (ntc["shunt"] - ohm)
	return round(1 / (1 / 298.15 + math.log(r / ntc["r25"]) / ntc["beta"]) - 273.15)


def board_file(board, ohm, name):
	"""A board file extending the emulator's with the temperature sensor's input M_0 at ohm."""
	base = emu_driver.emulator_boards() / f"siemens-{board}.toml"
	path = ROOT / "tmp" / f"{name}-{board}-m0-{ohm}.toml"
	path.parent.mkdir(parents=True, exist_ok=True)
	path.write_text(f'[board]\nextends = "{os.path.relpath(base, path.parent)}"\n\n'
	                f'[peripheral.VCXO_TEMP]\nprops = {{ temperature = {thermistor_c(ohm)} }}\n')
	return path


def trace(inst, flash, device, arfcn, timeout):
	"""Boots flash with the traces until the first burst; the trace's Burst, or a failure."""
	run_dir = ROOT / "build/run" / inst
	log = run_dir / "trace.log"
	log.unlink(missing_ok=True)
	cell = ["--gsm-arfcn", arfcn] if arfcn != 512 else []
	r = emu("start", inst, "--device", device, "--flash", flash, "--accessory", "data-cable",
	        "--serial", "--trace-io", "TPU,RF", "--trace-time", *cell)
	if r.returncode != 0:
		return None, f"{inst}: the emulator didn't start: {r.stdout.strip()[-200:]}"
	b = Burst()
	end = emu_driver.PhoneDeadline(inst, timeout)
	try:
		while not log.exists() and not end.expired():
			time.sleep(0.5)
		with open(log, errors="replace") as f:
			rest = ""
			while not b.done() and not end.expired():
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


def fw89_temperature(inst, flash, device, state, dk_range, timeout):
	"""FW89 alone at another input: the report's temperature line; failures."""
	(ROOT / "build/run" / inst / "serial.log").unlink(missing_ok=True)
	r = emu("start", inst, "--device", device, "--flash", flash, "--accessory", "data-cable", "--serial")
	if r.returncode != 0:
		return [f"{inst}: the emulator didn't start: {r.stdout.strip()[-200:]}"], None
	try:
		r = emu("wait", inst, "--serial", r"telephony: l1 start 0", "--timeout", timeout)
		if r.returncode != 0:
			return [f"{inst}: no 'telephony: l1 start 0'"], None
		r = emu("serial", inst, "--send", r"fw89 telephony report\r", "--expect",
		        r"telephony: l1 tx temperature=[^\n]*\n", "--timeout", 60)
	finally:
		emu("stop", inst)
	log = (ROOT / "build/run" / inst / "serial.log").read_text(errors="replace")
	m = None
	for m in TEMP_LINE.finditer(log):
		pass
	if not m:
		return [f"{inst}: no temperature line in the report"], None
	dk, got, why = int(m.group(1)) * 10 + int(m.group(2)), int(m.group(3)), m.group(4).strip()
	failures = []
	if why != "ok":
		failures.append(f"{inst}: the temperature is not used: {why}")
	if not dk_range[0] <= dk <= dk_range[1]:
		failures.append(f"{inst}: {dk / 10:.1f} K, outside {dk_range[0] / 10}-{dk_range[1] / 10} K")
	if got != state:
		failures.append(f"{inst}: temperature state {got}, expected {state}")
	return failures, m.group(0)


def compare(stock, fw, *, check_init=True):
	failures = []
	if stock.widths != fw.widths:
		failures.append(f"RF byte counts {fw.widths}, stock {stock.widths}")
	if stock.widths == [3, 1, 1] and stock.burst[1][1] == 3:
		if not stock.tx_events or not any(e[3] == 1 << 16 for e in stock.tx_events):
			failures.append("no PA event in stock transmit window")
		elif stock.tx_events != fw.tx_events:
			failures.append(f"TPU events differ, expected {len(stock.tx_events)}, got {len(fw.tx_events)}")
			for i, (want, got) in enumerate(zip(stock.tx_events, fw.tx_events)):
				if want != got:
					failures.append(f"event {i} stock {want}, FW89 {got}")
					break
	if check_init and stock.init != fw.init:
		failures.append("RF init telegrams differ: stock " +
		                " ".join(f"R{r}={v:06X}" for r, v in stock.init) + "; FW89 " +
		                " ".join(f"R{r}={v:06X}" for r, v in fw.init))
	for i, what in enumerate(["transmit R1", "R3", "the telegram after the burst"]):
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
	parser.add_argument("--board", action="append", choices=["el71", "e71", "s75", "c81", "s68"])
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
		device = f"siemens-{board}"
		for arfcn in args.arfcn or [512]:
			name = f"{args.name}-{board}-{arfcn}"
			stock, err = trace(f"{name}-stock", base, device, arfcn, args.timeout)
			fw, err2 = (None, None) if err else trace(f"{name}-fw89", flash, device, arfcn, args.timeout)
			failures = [e for e in (err, err2) if e] or compare(stock, fw)
			for f in failures:
				print(f"FAIL {board} ARFCN {arfcn}: {f}")
			if failures:
				ok = False
				continue
			r1, r3, r4 = fw.burst
			print(f"PASS {board} ARFCN {arfcn}: init telegrams ({len(fw.init)}), R1 {r1[2]:06X}, "
			      f"R3 {r3[2]:06X} at +{(r3[0] - r1[0]) * 1e6:.1f} us, then R{r4[1]} at +{(r4[0] - r1[0]) * 1e6:.1f} us, "
			      f"ramp RAM ({(RAMP_LAST - RAMP_FIRST) // 4 + 1} words) as the stock's")
		for ohm, state, dk_range in FW89_TEMPERATURES:
			inst = f"{args.name}-{board}-temp-{ohm}"
			failures, line = fw89_temperature(inst, flash, str(board_file(board, ohm, args.name)), state,
			                                  dk_range, args.timeout)
			for f in failures:
				print(f"FAIL {board} M_0 {ohm} Ohm: {f}")
			if failures:
				ok = False
			else:
				print(f"PASS {board} M_0 {ohm} Ohm: {line.removeprefix('telephony: l1 tx ')}")
	if not ran:
		return SKIP
	return 0 if ok else 1


if __name__ == "__main__":
	sys.exit(main())
