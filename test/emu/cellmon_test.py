#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The cell monitor (apps/cellmon) on the Osmocom network: what the screen shows is the network's.

The Osmocom network of third_party/siegsm/tools/gsmnet/gsmnet.py is started with two cells (DCS
1800, ARFCN 512 and 517, PLMN 001-01, LAC 1, BSIC 0) and the debug image boots against it with the
emulator's virtual SIM (IMSI 001010000001000), on cell 512. Once registered, the console's
`fw89 cellmon` opens the monitor and prints its lines (the same text the screen shows,
fw89_cell_line): they must name the network's ARFCN, band, BSIC, MCC-MNC, LAC and cell identity,
a plausible receive level, mobility management in normal service, and the other cell as a
neighbour. The monitor stays in front and keeps updating; a second call must answer again and the
log must show no crash. The network's ports are fixed, so the test runs alone. Exits 77 ("skip")
without the Osmocom sources, the network's programs or the fullflash.

  test/emu/cellmon_test.py --board el71 --name INSTANCE [--no-build]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SIEGSM = ROOT / "third_party/siegsm"
SKIP = 77
ANSI = re.compile(r"\x1b\[[0-9;]*m")
IMSI = "001010000001000"
CELL, NEIGH = "512", "517"


def strip(text):
	return ANSI.sub("", text.replace("\0", "").replace("\r", ""))


def emu(*args):
	return subprocess.run([sys.executable, str(ROOT / "tools/emu/emu.py"), *map(str, args)], cwd=ROOT,
	                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
	                      errors="replace")


def net(*args):
	return subprocess.run([sys.executable, str(SIEGSM / "tools/gsmnet/gsmnet.py"), *args], cwd=ROOT,
	                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
	                      errors="replace")


def read(path, offset=0):
	return strip(path.read_bytes()[offset:].decode(errors="replace")) if path.exists() else ""


def lines(text):
	"""The monitor's last answer as {label: value}."""
	out = {}
	for m in re.finditer(r"^cellmon: ([^:\n]+): (.*)$", text, re.M):
		out[m.group(1)] = m.group(2)
	return out


def ask(inst):
	"""`fw89 cellmon` on the console; the labels of the answer."""
	r = emu("serial", inst, "--send", "fw89 cellmon\r", "--expect", "cellmon: L1 meas", "--timeout", 30)
	return r


def run(board, inst, no_build):
	# inst: the instance's name; its flash is outside the instance's directory, which
	# emu.py start clears
	flash = ROOT / "build/run" / f"{inst}-flash" / "flash.bin"
	flash.parent.mkdir(parents=True, exist_ok=True)
	fw89 = [sys.executable, str(ROOT / "tools/fw89.py")]
	if not no_build and subprocess.run(fw89 + ["build", "--board", board, "--debug"], cwd=ROOT).returncode:
		return ["the build failed"]
	if subprocess.run(fw89 + ["flash", "--board", board, "--debug", "--no-samples", "--out", str(flash)],
	                  cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT).returncode:
		return ["flash failed"]
	failures = []
	# The network: ours to stop only if this run started it.
	started = net("status").returncode != 0
	if started:
		r = net("start", "--cells", "2", "--codecs", "fr")
		print(f"gsmnet: {r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.returncode}")
		if r.returncode != 0:
			return [f"the Osmocom network did not start: {r.stdout.strip()[-200:]}"]
	logs = ROOT / "build/gsmnet/logs"
	try:
		net("subscriber", IMSI)
		r = emu("start", inst, "--device", f"siemens-{board}", "--flash", str(flash), "--serial",
		        "--gsm", "trxmux", "--sim-imsi", IMSI)
		if r.returncode != 0:
			return [f"the emulator did not start: {r.stdout.strip()[-200:]}"]
		if emu("wait", inst, "--serial", r"telephony: registered", "--timeout", 600).returncode != 0:
			return ["no 'telephony: registered' on the Osmocom network"]
		serial = ROOT / "build/run" / inst / "serial.log"
		offset = serial.stat().st_size
		if ask(inst).returncode != 0:
			return ["no answer to 'fw89 cellmon'"]
		# The neighbour list and its measurements take a few SACCH periods to arrive.
		deadline = 240
		while True:
			mon = lines(read(serial, offset))
			if mon.get("NB 1", "").startswith(NEIGH) or deadline <= 0:
				break
			emu("wait", inst, "--serial", r"never-printed-marker", "--timeout", 10)
			deadline -= 10
			ask(inst)
		mon = lines(read(serial, offset))
		for k, v in mon.items():
			print(f"cellmon: {k}: {v}")
		want = {
			"Cell": f"ARFCN {CELL} DCS1800",
			"BSIC": "00  NCC 0  BCC 0",
			"PLMN": "001-01  GPRS",
			"LAC": "0001 (1)",
			"CI": "0000 (0)",
			"Chan": "idle",
			"Cipher": "--",
		}
		for k, v in want.items():
			if mon.get(k) != v:
				failures.append(f"{k}: {mon.get(k)!r}, expected {v!r}")
		if not re.search(r"^(camped|connected), MM normal service$", mon.get("State", "")):
			failures.append(f"State: {mon.get('State')!r}: not camped in normal service")
		m = re.fullmatch(r"(\d+) \((-?\d+) dBm\)", mon.get("RXLEV", ""))
		if not m or not 1 <= int(m.group(1)) <= 63 or int(m.group(2)) != int(m.group(1)) - 110:
			failures.append(f"RXLEV: {mon.get('RXLEV')!r}: not a level 1..63 with its dBm")
		if not mon.get("SI", ""):
			failures.append("no system information received")
		elif not all(t in mon["SI"].split() for t in ("1", "2", "3", "4")):
			failures.append(f"SI: {mon['SI']!r}: SI1 to SI4 missing")
		if not mon.get("NB 1", "").startswith(NEIGH):
			failures.append(f"NB 1: {mon.get('NB 1')!r}: the second cell (ARFCN {NEIGH}) is not a neighbour")
		# The monitor is in front: the UI's own path says so.
		off = serial.stat().st_size
		emu("serial", inst, "--send", "fw89 ui-state\r", "--expect", r"ui-state: \S+ keys \d+", "--timeout", 10)
		path = re.search(r"^ui-state: (\S+)", read(serial, off), re.M)
		if not path or path.group(1) != "cellmon/cellmon":
			failures.append(f"the screen in front is {path.group(1) if path else None!r}, not cellmon/cellmon")
		# Alive: a second answer and the screen.
		shot = ROOT / "build/run" / f"{inst}-cellmon.png"
		emu("shot", inst, shot)
		first = mon.get("L1 meas")
		emu("wait", inst, "--serial", r"never-printed-marker", "--timeout", 10)
		off2 = serial.stat().st_size
		if ask(inst).returncode != 0:
			failures.append("no second answer to 'fw89 cellmon'")
		elif lines(read(serial, off2)).get("Cell") != want["Cell"]:
			failures.append("the second answer does not name the cell")
		print(f"{board}: L1 meas {first!r} then {lines(read(serial, off2)).get('L1 meas')!r}")
		text = read(serial, offset)
		if re.search(r"assert|panic|stack overflow|Data abort|Prefetch abort", text):
			failures.append("a crash line in the log")
		(logs.parent / f"{inst}-cellmon.txt").write_text(text)
	finally:
		emu("stop", inst)
		if started:
			net("stop")
	return failures


def main():
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--board", action="append", choices=["el71", "s75", "s68", "c81"])
	parser.add_argument("--name", default="cellmon")
	parser.add_argument("--no-build", action="store_true")
	args, _ = parser.parse_known_args()
	if not (ROOT / "build/osmocom-src/osmocom-bb").is_dir():
		print("skipped (no Osmocom sources: run tools/telephony/fetch_osmocom.py first)")
		return SKIP
	if not shutil.which("osmo-bsc") or not shutil.which("osmo-bts-trx"):
		print("skipped (no Osmocom network programs: doc/gsm-test-network.md)")
		return SKIP
	ran, ok = 0, True
	for board in args.board or ["el71"]:
		if not os.environ.get(f"FW89_FULLFLASH_{board.upper()}"):
			print(f"{board}: skipped (FW89_FULLFLASH_{board.upper()} not set)")
			continue
		ran += 1
		failures = run(board, args.name, args.no_build)
		for f in failures:
			print(f"FAIL {board}: {f}")
		if not failures:
			print(f"PASS {board}: the cell monitor shows the network's ARFCN, BSIC, PLMN, LAC, CI, level "
			      f"and neighbour {NEIGH}")
		ok = ok and not failures
	return SKIP if not ran else 0 if ok else 1


if __name__ == "__main__":
	sys.exit(main())
