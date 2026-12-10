#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Telephony acceptance run: the Osmocom upper stack on platform/gsm-l1 registers on the
emulator's built-in cell, on each board whose fullflash is named.

Builds the telephony `mobile` image (tools/fw89.py run --telephony mobile: the Osmocom stack,
AGPL-3.0) with tools/telephony/hostnet/cfg/mobile.cfg on /data, but with "sim reader": the
emulator's virtual SIM card, read through hal/sim and platform/sim (IMSI 001010000001000), boots
it in the emulator and lets it run --seconds. Checks the serial log:
  - "telephony: l1 start 0": the layer booted;
  - layer23 found and read the cell: the last telephony report's "fbsb=" and "ccch_mode="
    counters are at least 1 (a cell found, SYSTEM INFORMATION 3 decoded and its CCCH mode set);
  - a dedicated channel was established and data crossed it: the report's "dm_est=", "data="
    and "dm_rel=" counters are at least 1;
  - the card was read: "received IMSI" and "Done reading SIM card";
  - the location update was accepted: "Updating LOCI on SIM" (layer23 stores the location
    on the card after LOCATION UPDATING ACCEPT) and "LOCATION UPDATING ACCEPT";
  - no "Requesting channel failed" (the RR gave up on a RACH) and no assertion or panic.
Then the PIN (doc/ui/README.md, "SIM PIN"): the same flash is booted with the emulator's virtual
SIM locked ("--sim-pin1 1234"); the Enter PIN dialog must come up ("telephony: pin required"),
a wrong PIN must be refused ("telephony: pin wrong"), the keys 1 2 3 4 and OK must unlock the
card ("telephony: pin ok") and the registration must follow ("telephony: registered").
Then a call (doc/ui/README.md, "Calls"): the keys 1 0 0 0 on the idle screen open the dialler and
Call dials ("telephony: call outgoing dialing 1000"); the built-in cell takes no calls, so it
ends at once ("telephony: call ended"); About's screen is compared with
test/emu/<board>/goldens/telephony-about.png under telephony-about.mask.png (the clock and the
Built value left out). Last, GPRS (doc/hw/gsm-l1.md, "The packet channel"):
the modem app's debug image (tools/fw89.py run --debug --telephony modem) attaches on the
emulator cell's packet channel ("Attach success") and activates its PDP context ("Rx SM
Activate PDP Context Accept"), without a TBF establishment timeout. The instances are stopped;
the serial logs are build/run/<name>/serial.log, build/run/<name>-pin/serial.log,
build/run/<name>-call/serial.log and build/run/<name>-gprs/serial.log.

With --both (check.sh's `gsm-gprs` row, el71) the image is the both build's debug one
(tools/fw89.py build --debug --telephony both: the mobile app with the modem app's GPRS stack,
D64) and one boot does everything, each step after the one before: the location update with the
SIM's number ("Updating LOCI", "telephony: registered ... number"), the GPRS attach and the PDP
context ("Attach success", "Rx SM Activate PDP Context Accept", the TUN with an address), a page
by address over GPRS from a server of the test on the host ("browser: loaded
http://10.0.2.2:18099/"), a call ("telephony: call outgoing dialing 1000": the network assigns
it a dedicated channel, RR_EST_CNF and CM SERVICE REQUEST, and the built-in cell rejects it),
the page again over GPRS after the call, and About with the SIM's number (the golden
telephony-about.png). The built-in cell takes no calls to a traffic channel, so the assignment
of one needs the Osmocom network. The instance is stopped; the serial log is
build/run/<name>/serial.log.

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
	reports = re.findall(r"^telephony: l1 requests (.*) \| indications (.*)$", log, re.M)
	if not reports:
		failures.append("no telephony: l1 requests report")
	else:
		reqs = dict(p.split("=") for p in reports[-1][0].split())
		for key, what in (("fbsb", "no cell search (FBSB) reached the layer"),
		                  ("ccch_mode", "no CCCH mode set: SYSTEM INFORMATION 3 not read"),
		                  ("dm_est", "no dedicated channel was established"),
		                  ("data", "no data crossed the dedicated channel"),
		                  ("dm_rel", "the dedicated channel was never released")):
			if int(reqs.get(key, 0)) < 1:
				failures.append(what)
	if "received IMSI" not in log or "Done reading SIM card" not in log:
		failures.append("the SIM card was not read")
	if "Updating LOCI on SIM" not in log:
		failures.append("no location update accepted (Updating LOCI missing)")
	if "Requesting channel failed" in log:
		failures.append("the RR gave up on a RACH (Requesting channel failed)")
	if re.search(r"assert|panic|stack overflow|Data abort|Prefetch abort", log):
		failures.append("a crash line in the log")
	lu = re.search(r"LOCATION UPDATING ACCEPT.*$", log, re.M)
	summary = "registered" if "Updating LOCI" in log else "not registered"
	if lu:
		summary += f" ({lu.group(0)[:60]})"
	return failures, summary


def emu(*args):
	return subprocess.run([sys.executable, str(ROOT / "tools/emu/emu.py"), *map(str, args)], cwd=ROOT,
	                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
	                      errors="replace")


def pin_pass(board, name, flash):
	"""The PIN dialog on the registration pass's flash: the keys unlock the card."""
	inst = f"{name}-pin"
	failures = []
	emu("start", inst, "--device", f"siemens-{board}", "--flash", str(flash), "--serial",
	    "--sim-pin1", "1234")
	try:
		if emu("wait", inst, "--serial", r"telephony: pin required", "--timeout", 300).returncode != 0:
			return ["no 'telephony: pin required' (the dialog's trigger)"]
		emu("wait", inst, "--seconds", 3)  # the dialog is up and drawn
		for keys, want in [(["0"] * 4 + ["f1"], "telephony: pin wrong"),
		                   (["1", "2", "3", "4", "f1"], "telephony: pin ok")]:
			emu("key", inst, *keys)
			r = emu("wait", inst, "--serial", want, "--timeout", 60)
			if r.returncode != 0:
				failures.append(f"no '{want}' after the keys {' '.join(keys)}")
				break
		if not failures and emu("wait", inst, "--serial", "telephony: registered",
		                        "--timeout", 120).returncode != 0:
			failures.append("no 'telephony: registered' after the PIN")
	finally:
		emu("stop", inst)
	serial = ROOT / "build/run" / inst / "serial.log"
	if serial.exists():
		log = strip(serial.read_text(errors="replace"))
		if re.search(r"assert|panic|stack overflow|Data abort|Prefetch abort", log):
			failures.append("a crash line in the PIN pass's log")
		for line in log.splitlines():
			if "telephony: pin" in line or "telephony: registered" in line:
				print(f"{board}: {line.strip()[-110:]}")
	return failures


# The digit of Settings' row in the main menu of the mobile app's image (not a debug build: no
# UI demo, no Hello), from FW89_APP_ORDER in the top-level CMakeLists.txt.
def settings_digit(build):
	"""Settings' digit in the menu of the image built in build: its place in the app table the
	build generated (debug images list uidemo and hello first)."""
	table = (build / "cmake" / "apps_table.c").read_text()
	return str(re.findall(r"&fw89_app_(\w+),", table).index("settings") + 1)


def call_pass(board, name, flash, update_goldens=False):
	"""A call from the idle screen (doc/ui/README.md, "Calls"): the dialler takes the keys, Call
	dials, and the built-in cell, which takes no calls, ends it at once (CM SERVICE REJECT). Then
	About (Settings' last row): the SIM's number on its row, under the registration's bars."""
	inst = f"{name}-call"
	failures = []
	shots = ROOT / "build/run" / inst
	emu("start", inst, "--device", f"siemens-{board}", "--flash", str(flash), "--serial")
	try:
		if emu("wait", inst, "--serial", r"telephony: registered", "--timeout", 300).returncode != 0:
			return ["no 'telephony: registered'"]
		emu("wait", inst, "--seconds", 3)
		log = strip((shots / "serial.log").read_text(errors="replace"))
		if "powerd: autolock" in log:  # the keypad locked while the phone registered
			emu("key", inst, "hash:1000")
			emu("wait", inst, "--seconds", 2)
		emu("key", inst, "1", "0", "0", "0")
		emu("wait", inst, "--seconds", 2)
		emu("shot", inst, shots / "call-dial.png")
		emu("key", inst, "f1")
		for want in (r"telephony: call outgoing dialing 1000", r"telephony: call ended"):
			if emu("wait", inst, "--serial", want, "--timeout", 90).returncode != 0:
				failures.append(f"no '{want}' after the keys 1 0 0 0 and Call")
				break
		emu("wait", inst, "--seconds", 2)
		emu("shot", inst, shots / "call-ended.png")
		emu("key", inst, "f2")
		emu("wait", inst, "--seconds", 2)
		# The menu, Settings, Back from its first screen, up to its last row, About (doc/ui/README.md).
		for k in ("kp_enter", settings_digit(ROOT / "build" / f"{board}-debug-tel-mobile"), "kp_enter", "f2",
		          "up", "kp_enter"):
			emu("key", inst, k)
			emu("wait", inst, "--seconds", 1)
		emu("wait", inst, "--seconds", 2)
		# The SIM's number is the fourth row past the first: selected, it is on every screen.
		for _ in range(4):
			emu("key", inst, "down")
			emu("wait", inst, "--seconds", 1)
		emu("wait", inst, "--seconds", 1)
		# The mask leaves out the status bar's clock and the Built value: the time of the run and
		# the image's commit, which this release image (no test settings) cannot fix.
		golden = ROOT / "test/emu" / board / "goldens" / "telephony-about.png"
		mask = golden.with_suffix(".mask.png")
		if update_goldens:
			emu("shot", inst, golden)
		elif emu("shot", inst, shots / "telephony-about.png", "--compare", golden,
		         "--mask", mask).returncode != 0:
			failures.append(f"About (the SIM's number) differs from {golden.relative_to(ROOT)}")
		emu("key", inst, "f2")
		emu("key", inst, "f4")
	finally:
		emu("stop", inst)
	serial = shots / "serial.log"
	if serial.exists():
		log = strip(serial.read_text(errors="replace"))
		if re.search(r"assert|panic|stack overflow|Data abort|Prefetch abort", log):
			failures.append("a crash line in the call pass's log")
		for line in log.splitlines():
			if "telephony: call" in line:
				print(f"{board}: {line.strip()[-110:]}")
	return failures


def gprs_pass(board, name, args):
	"""The modem app's debug image: a GPRS attach and a PDP context on the packet channel
	(platform/gsm-l1 l1_pdch.c), with the layer's counters from its report."""
	inst = f"{name}-gprs"
	failures = []
	cmd = [sys.executable, str(ROOT / "tools/fw89.py"), "run", "--board", board, "--debug",
	       "--telephony", "modem", "--seconds", "40", "--name", inst, "--no-samples",
	       *(["--no-build"] if args.no_build else [])]
	serial = ROOT / "build/run" / inst / "serial.log"
	serial.unlink(missing_ok=True)  # judged on this run's log only, never on an older run's
	r = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
	                   errors="replace")
	log = strip(serial.read_text(errors="replace")) if serial.exists() else ""
	if r.returncode != 0:
		failures.append(f"fw89.py run exited {r.returncode}: the build or the run failed")
	if "telephony: l1 start 0" not in log:
		failures.append("the layer did not start")
	for want in ("Attach success", "Rx SM Activate PDP Context Accept"):
		if want not in log:
			failures.append(f"no '{want}'")
	if re.search(r"Timeout of T31(68|80|82|90)|T3168 timeout", log):
		failures.append("a TBF timeout (an establishment or a final acknowledgement that never came)")
	if re.search(r"assert|panic|stack overflow|Data abort|Prefetch abort", log):
		failures.append("a crash line in the GPRS pass's log")
	stats = re.findall(r"^telephony: pdch (.*)$", log, re.M)
	pdch = stats[-1] if stats else ""
	if pdch:
		print(f"{board}: telephony: pdch {pdch[-100:]}")
		m = re.search(r"tx_late=(\d+) tx_full=(\d+).*?tx_busy=(\d+)@\d+ tx_fail=(\d+)", pdch)
		if m and any(int(v) for v in m.groups()):
			failures.append(f"uplink blocks dropped ({m.group(0)})")
	if not failures and not stats:
		failures.append("no telephony: pdch report")
	for line in log.splitlines():
		if "telephony: gprs ul block" in line or "Attach success" in line or "PDP Context Accept" in line:
			print(f"{board}: {line.strip()[-110:]}")
	if failures:
		for line in strip(r.stdout).splitlines()[-10:]:
			print(f"{board}: {line[:160]}")
	return failures


HTTP_PORT = 18099
LOADED = re.compile(rb"browser: (loaded|failed) [^\r\n]*\r?\n")


def both_pass(board, name, args):
	"""One boot of the both build: GSM service and GPRS data together (D64)."""
	sys.path.insert(0, str(Path(__file__).resolve().parent))
	from uidemo import Phone, emu_ok

	inst = name
	failures = []
	out = ROOT / "build" / f"{board}-debug-tel-both"
	if not args.no_build:
		run = subprocess.run([sys.executable, str(ROOT / "tools/fw89.py"), "build", "--board", board,
		                      "--debug", "--telephony", "both"], cwd=ROOT, stdout=subprocess.PIPE,
		                     stderr=subprocess.STDOUT, text=True, errors="replace")
		if run.returncode != 0:
			return [f"the build failed: {run.stdout.strip().splitlines()[-1:] }"]
	flash = ROOT / "tmp" / f"{inst}-flash" / "flash.bin"
	flash.parent.mkdir(parents=True, exist_ok=True)
	if subprocess.run([sys.executable, str(ROOT / "tools/fw89.py"), "flash", "--board", board,
	                   "--debug", "--telephony", "both", "--no-samples", "--out", str(flash)],
	                  cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT).returncode != 0:
		return ["flash failed"]
	www = ROOT / "build/run" / inst / "www"
	server = None
	emu("start", inst, "--device", f"siemens-{board}", "--flash", str(flash), "--serial")
	try:
		# The page by address: a server of the test on the host (the emulator's network reaches it
		# as 10.0.2.2). It starts after emu.py start, which clears the instance's directory.
		www.mkdir(parents=True, exist_ok=True)
		(www / "index.html").write_text("<html><body><p>FW89, GSM and GPRS in one image</p></body></html>\n")
		server = subprocess.Popen([sys.executable, "-m", "http.server", str(HTTP_PORT), "--bind", "0.0.0.0",
		                           "--directory", str(www)], stdout=subprocess.DEVNULL,
		                          stderr=subprocess.DEVNULL)
		phone = Phone(inst, board)
		if not emu_ok("wait", inst, "--serial", r"fw89_main: bus OK", "--timeout", 90):
			return ["no \"fw89_main: bus OK\""]
		if b"input: END held at start" in phone.log.read_bytes() and not phone.wait(
				re.compile(rb"input: END released\r?\n"), 0, timeout=60):
			return ["no \"input: END released\""]
		started = phone.wait(re.compile(rb"telephony: (start both -?[0-9]+|the app (?:returned|exited)[^\r\n]*)\r?\n"),
		                     0, timeout=180)
		if not started or not started.group(1).startswith(b"start both"):
			why = strip(started.group(0).decode()).strip() if started else "nothing after the banner"
			return [f"the app did not start ({why})"]

		# The screen stays on and the keypad unlocked (test-cfg hold=1): the pass takes minutes,
		# and About's keys at its end must not go to a dark screen (the first only lights it, and
		# the menu's digit then typed a letter into the browser's address).
		if not emu_ok("serial", inst, "--send", r"fw89 test-cfg hold=1\r", "--expect", r"test-cfg: OK",
		              "--timeout", 20):
			return ["no \"test-cfg: OK\""]

		def await_(pattern, what, timeout, start=0):
			m = phone.wait(re.compile(pattern.encode()), start, timeout=timeout)
			if not m:
				failures.append(what)
			return m

		# Each step needs the ones before it: a missing one ends the pass (or, for GPRS, skips the
		# pages) instead of waiting out every later step's timeout.
		# The line ends with layer23's colour code, not right after "SIM".
		if not await_(r"Updating LOCI on SIM", "no location update (Updating LOCI missing)", 600) or \
				not await_(r"telephony: registered [^\r\n]* number \+\d+\r?\n",
				           "no registration with the SIM's number on the console", 60):
			return failures
		gprs = bool(await_(r"Attach success[^\r\n]*\r?\n", "no GPRS attach (Attach success)", 300) and
		            await_(r"Rx SM Activate PDP Context Accept[^\r\n]*\r?\n",
		                   "no PDP context (Activate PDP Context Accept)", 240))
		start = phone.size()
		if gprs:
			if not emu_ok("serial", inst, "--send", r"fw89 net status\r", "--expect", r"net: OK",
			              "--timeout", 20):
				failures.append("no \"fw89 net status\" answer")
				return failures
			if not phone.wait(re.compile(rb"net: if fw89tun0 (?!0\.0\.0\.0)(\S+) RUNNING"), start,
			                  timeout=10):
				failures.append("the TUN has no address")
				gprs = False

		def fetch(tag, start):
			if not gprs:
				return None
			emu_ok("serial", inst, "--send", r"fw89 browser fetch http://10.0.2.2:%d/\r" % HTTP_PORT,
			       "--expect", r"browser: OK", "--timeout", 20)
			m = phone.wait(LOADED, start, timeout=240)
			if not m:
				failures.append(f"{tag}: no answer to the page by address over GPRS")
			elif m.group(1) == b"failed":
				failures.append(f"{tag}: {strip(m.group(0).decode()).strip()}")
			return m

		m = fetch("GPRS before the call", phone.size())
		if m:
			print(f"{board}: {strip(m.group(0).decode()).strip()[:110]}")
		# The call, as an app dials it (the same request as the dialler's Call key).
		start = phone.size()
		if not emu_ok("serial", inst, "--send", r"fw89 call dial 1000\r",
		              "--expect", r"telephony: call outgoing dialing 1000", "--timeout", 60):
			failures.append("no 'telephony: call outgoing dialing 1000' after fw89 call dial")
			return failures
		await_(r"Received 'RR_EST_CNF' from RR in state wait for RR connection \(MM connection\)[^\r\n]*\r?\n",
		       "the call got no dedicated channel (no RR_EST_CNF for the MM connection)", 180, start)
		await_(r"CM SERVICE REQUEST[^\r\n]*\r?\n", "no CM SERVICE REQUEST on the dedicated channel", 60, start)
		m = await_(r"telephony: call ended[^\r\n]*\r?\n", "no 'telephony: call ended'", 180, start)
		if m:
			print(f"{board}: {strip(m.group(0).decode()).strip()[:110]}")
		# Back on the cell first: right after the release the layer re-syncs, and a page asked for
		# meanwhile waits out its uplink's timers (T3180). The status line does not come again
		# when the registration never changed; MM's return to idle does.
		if not await_(r"-> MM IDLE, normal service", "not back in service after the call", 120,
		              m.end() if m else start):
			return failures
		# Done on the call's last screen, which hold=1 keeps (it is in front of every app).
		emu("key", inst, "f2")
		emu("wait", inst, "--seconds", 1)
		m = fetch("GPRS after the call", phone.size())
		if m:
			print(f"{board}: {strip(m.group(0).decode()).strip()[:110]}")
		# About (doc/ui/README.md): the SIM's number on its row.
		# Out of the browser: END held goes to the idle screen whatever its history holds (Back
		# steps through the pages loaded first).
		emu("key", inst, "f4:1500")
		emu("wait", inst, "--seconds", 2)
		for k in ("kp_enter", settings_digit(out), "kp_enter", "f2", "up", "kp_enter"):
			emu("key", inst, k)
			emu("wait", inst, "--seconds", 1)
		emu("wait", inst, "--seconds", 2)
		for _ in range(4):
			emu("key", inst, "down")
			emu("wait", inst, "--seconds", 1)
		emu("wait", inst, "--seconds", 1)
		golden = ROOT / "test/emu" / board / "goldens" / "telephony-about.png"
		shots = ROOT / "build/run" / inst
		if args.update_goldens:
			emu("shot", inst, golden)
		elif emu("shot", inst, shots / "both-about.png", "--compare", golden,
		         "--mask", golden.with_suffix(".mask.png")).returncode != 0:
			failures.append(f"About (the SIM's number) differs from {golden.relative_to(ROOT)}")
		emu("key", inst, "f2")
		emu("key", inst, "f4")
	finally:
		if server:
			server.terminate()
		emu("stop", inst)
	serial = ROOT / "build/run" / inst / "serial.log"
	log = strip(serial.read_text(errors="replace")) if serial.exists() else ""
	if "telephony: l1 start 0" not in log:
		failures.append("the layer did not start")
	if "Requesting channel failed" in log:
		failures.append("the RR gave up on a RACH (Requesting channel failed)")
	# Before the call: no TBF may have timed out. During one the dedicated channel takes the
	# receiver, and a transfer then running ends by its timers (doc/development.md, the both app).
	if re.search(r"Timeout of T31(68|80|82|90)|T3168 timeout", log.split("telephony: call outgoing dialing")[0]):
		failures.append("a TBF timeout before the call (an establishment or a final acknowledgement "
		                "that never came)")
	if re.search(r"assert|panic|stack overflow|Data abort|Prefetch abort", log):
		failures.append("a crash line in the log")
	reports = re.findall(r"^telephony: l1 requests (.*) \| indications (.*)$", log, re.M)
	if reports:
		inds = dict(p.split("=") for p in reports[-1][1].split())
		reqs = dict(p.split("=") for p in reports[-1][0].split())
		if int(reqs.get("dm_est", 0)) < 2 or int(inds.get("data_ind", 0)) < 200:
			# The location update's channel and the call's, and the cell's blocks after them.
			failures.append(f"layer 1 traffic after the calls too low (dm_est={reqs.get('dm_est')}, "
			                f"data_ind={inds.get('data_ind')})")
	for line in log.splitlines():
		if "Attach success" in line or "PDP Context Accept" in line:
			print(f"{board}: {line.strip()[-110:]}")
	return failures


def main():
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--board", action="append", choices=["el71", "s75"])
	parser.add_argument("--name", default="telephony", help="instance name prefix")
	parser.add_argument("--seconds", type=float, default=120, help="emulator seconds per board")
	parser.add_argument("--no-build", action="store_true")
	parser.add_argument("--gprs", action="store_true",
	                    help="only the GPRS pass (the modem app's debug image), on el71")
	parser.add_argument("--both", action="store_true",
	                    help="only the both pass (GSM service and GPRS in one boot), on el71")
	parser.add_argument("--update-goldens", action="store_true",
	                    help="write the About goldens (telephony-about.png) instead of comparing")
	args = parser.parse_args()

	if not (ROOT / "build/osmocom-src/osmocom-bb").is_dir():
		print("skipped (no Osmocom sources: run tools/telephony/fetch_osmocom.py first)")
		return SKIP
	ran, ok = 0, True
	if args.both:
		for board in args.board or ["el71"]:
			if not os.environ.get(f"FW89_FULLFLASH_{board.upper()}"):
				print(f"{board}: skipped (FW89_FULLFLASH_{board.upper()} not set)")
				continue
			ran += 1
			both = both_pass(board, args.name, args)
			for failure in both:
				print(f"FAIL {board}: both: {failure}")
			if both:
				ok = False
			else:
				print(f"PASS {board}: GSM service and GPRS in one boot: location update, number, "
				      "page over GPRS, call dialled, page again, About")
		return SKIP if not ran else 0 if ok else 1
	if args.gprs:
		for board in args.board or ["el71"]:
			if not os.environ.get(f"FW89_FULLFLASH_{board.upper()}"):
				print(f"{board}: skipped (FW89_FULLFLASH_{board.upper()} not set)")
				continue
			ran += 1
			gprs = gprs_pass(board, f"{args.name}-{board}", args)
			for failure in gprs:
				print(f"FAIL {board}: GPRS: {failure}")
			if gprs:
				ok = False
			else:
				print(f"PASS {board}: GPRS attach and PDP context on the packet channel")
		return SKIP if not ran else 0 if ok else 1
	for board in args.board or ["el71", "s75"]:
		if not os.environ.get(f"FW89_FULLFLASH_{board.upper()}"):
			print(f"{board}: skipped (FW89_FULLFLASH_{board.upper()} not set)")
			continue
		ran += 1
		name = f"{args.name}-{board}"
		data = ROOT / "build/run" / name / "data"
		shutil.rmtree(data, ignore_errors=True)
		(data / "telephony").mkdir(parents=True)
		cfg = CFG.read_text()
		if " sim test\n" not in cfg:
			print(f"{board}: {CFG} has no 'sim test' line to turn into 'sim reader'")
			return 1
		(data / "telephony/mobile.cfg").write_text(cfg.replace(" sim test\n", " sim reader\n"))
		cmd = [sys.executable, str(ROOT / "tools/fw89.py"), "run", "--board", board,
		       "--telephony", "mobile", "--data-dir", str(data), "--seconds", str(args.seconds),
		       "--name", name, "--no-samples", *(["--no-build"] if args.no_build else [])]
		serial = ROOT / "build/run" / name / "serial.log"
		serial.unlink(missing_ok=True)  # judged on this run's log only, never on an older run's
		r = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
		                   text=True, errors="replace")
		log = strip(r.stdout)
		if serial.exists():
			log = strip(serial.read_text(errors="replace")) + "\n" + log
		failures, summary = check(log)
		if r.returncode != 0:
			failures.append(f"fw89.py run exited {r.returncode}: the build or the run failed")
		if failures:
			# The build's and the run's last words, for the log.
			for line in strip(r.stdout).splitlines()[-15:]:
				print(f"{board}: {line[:160]}")
		for line in log.splitlines():
			if "Updating LOCI" in line or "received IMSI" in line or \
					"LOCATION UPDATING ACCEPT" in line or line.startswith("telephony: l1 start"):
				print(f"{board}: {re.sub(r'^\S+:\d+ ', '', re.sub(r'^.*<[0-9a-f]+> ', '', line))[-110:]}")
		for failure in failures:
			print(f"FAIL {board}: {failure}")
		print(f"{'PASS' if not failures else 'FAIL'} {board}: telephony: {summary}")
		ok = ok and not failures
		flash = ROOT / "build/run" / name / "flash.bin"
		pin = pin_pass(board, name, flash) if flash.exists() else ["no flash.bin to boot again"]
		for failure in pin:
			print(f"FAIL {board}: PIN: {failure}")
		if pin:
			ok = False
		else:
			print(f"PASS {board}: telephony: PIN dialog unlocked the SIM")
		call = call_pass(board, name, flash, args.update_goldens) if flash.exists() else \
			["no flash.bin to boot again"]
		for failure in call:
			print(f"FAIL {board}: call: {failure}")
		if call:
			ok = False
		else:
			print(f"PASS {board}: telephony: a call was dialled and ended, About shows the SIM's number")
	if not ran:
		return SKIP
	return 0 if ok else 1


if __name__ == "__main__":
	sys.exit(main())
