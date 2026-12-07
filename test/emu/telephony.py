#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Telephony acceptance run: the Osmocom upper stack on platform/gsm-l1 registers on the
emulator's built-in cell, on each board whose fullflash is named.

Builds the telephony `mobile` image (tools/fw89.py run --telephony mobile: the Osmocom stack,
AGPL-3.0) with tools/telephony/hostnet/cfg/mobile.cfg on /data, boots it in the emulator and
lets it run --seconds. Checks the serial log:
  - "telephony: l1 start 0": the layer booted;
  - layer23 found and read the cell: "Changing CCCH_MODE" (SYSTEM INFORMATION 3 decoded,
    its combined CCCH followed);
  - a dedicated channel was established and data crossed it: the last telephony report's
    "dm_est=" and "data=" counters are at least 1;
  - the location update was accepted: "Updating LOCI" (layer23 stores the location after
    LOCATION UPDATING ACCEPT; with the built-in test SIM it says "not implemented");
  - no "Requesting channel failed" (the RR gave up on a RACH) and no assertion or panic.
The instance is stopped; the serial log is build/run/<name>/serial.log.

  test/emu/telephony.py [--board el71|s75 ...] [--name PREFIX] [--seconds S] [--no-build]

Needs the Osmocom sources (tools/telephony/fetch_osmocom.py, build/osmocom-src) and
FW89_FULLFLASH_<BOARD>; exits 77 ("skip") when either is missing.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SKIP = 77
CFG = ROOT / "tools/telephony/hostnet/cfg/mobile.cfg"
ANSI = re.compile(r"\x1b\[[0-9;]*m")


def strip(text):
	return ANSI.sub("", text.replace("\0", ""))


def check(log):
	"""The failures and the summary line of one board's serial log."""
	failures = []
	if "telephony: l1 start 0" not in log:
		failures.append("the layer did not start")
	if "Changing CCCH_MODE" not in log:
		failures.append("layer23 did not read SYSTEM INFORMATION 3")
	reports = re.findall(r"^telephony: l1 requests (.*) \| indications (.*)$", log, re.M)
	if not reports:
		failures.append("no telephony: l1 requests report")
	else:
		reqs = dict(p.split("=") for p in reports[-1][0].split())
		for key in ("dm_est", "data"):
			if int(reqs.get(key, 0)) < 1:
				failures.append(f"no {key} request reached the layer")
	if "Updating LOCI" not in log:
		failures.append("no location update accepted (Updating LOCI missing)")
	if "Requesting channel failed" in log:
		failures.append("the RR gave up on a RACH (Requesting channel failed)")
	if re.search(r"assert|panic|stack overflow|Data abort|Prefetch abort", log):
		failures.append("a crash line in the log")
	lu = re.search(r"^.*LOCATION UPDATING ACCEPT.*$", log, re.M)
	summary = "registered" if "Updating LOCI" in log else "not registered"
	if lu:
		summary += f" ({strip(lu.group(0)).split(' ', 1)[1].strip()[:60]})"
	return failures, summary


def main():
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--board", action="append", choices=["el71", "s75"])
	parser.add_argument("--name", default="telephony", help="instance name prefix")
	parser.add_argument("--seconds", type=float, default=120, help="emulator seconds per board")
	parser.add_argument("--no-build", action="store_true")
	args = parser.parse_args()

	if not (ROOT / "build/osmocom-src/osmocom-bb").is_dir():
		print("skipped (no Osmocom sources: run tools/telephony/fetch_osmocom.py first)")
		return SKIP
	ran, ok = 0, True
	for board in args.board or ["el71", "s75"]:
		if not os.environ.get(f"FW89_FULLFLASH_{board.upper()}"):
			print(f"{board}: skipped (FW89_FULLFLASH_{board.upper()} not set)")
			continue
		ran += 1
		name = f"{args.name}-{board}"
		data = ROOT / "build/run" / name / "data"
		shutil.rmtree(data, ignore_errors=True)
		(data / "telephony").mkdir(parents=True)
		shutil.copy(CFG, data / "telephony/mobile.cfg")
		cmd = [sys.executable, str(ROOT / "tools/fw89.py"), "run", "--board", board,
		       "--telephony", "mobile", "--data-dir", str(data), "--seconds", str(args.seconds),
		       "--name", name, "--no-samples", *(["--no-build"] if args.no_build else [])]
		r = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
		                   text=True, errors="replace")
		log = strip(r.stdout)
		serial = ROOT / "build/run" / name / "serial.log"
		if serial.exists():
			log = strip(serial.read_text(errors="replace")) + "\n" + log
		failures, summary = check(log)
		for line in log.splitlines():
			if "Changing CCCH_MODE" in line or "Updating LOCI" in line or \
					line.startswith("telephony: l1 start"):
				print(f"{board}: {re.sub(r'^.*?[0-9]+ ', '', line)[-110:]}")
		for failure in failures:
			print(f"FAIL {board}: {failure}")
		print(f"{'PASS' if not failures else 'FAIL'} {board}: telephony: {summary}")
		ok = ok and not failures
	if not ran:
		return SKIP
	return 0 if ok else 1


if __name__ == "__main__":
	sys.exit(main())
