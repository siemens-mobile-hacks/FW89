#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Telephony acceptance run: the Osmocom upper stack on platform/gsm-l1, in every image (D66),
registers on the emulator's built-in cell, on each board whose fullflash is named.

Boots the debug image (tools/fw89.py run --debug; the stack is the mobile app with the modem
app's GPRS stack, D64) with the configuration it writes itself on its first start ("sim reader":
the emulator's virtual SIM card, read through hal/sim and platform/sim, IMSI 001010000001000) and
lets it run --seconds. Checks the serial log:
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
Then GSM service and GPRS in one boot, each step after the one before: the location update with
the SIM's number ("Updating LOCI", "telephony: registered ... number"), the GPRS attach and the
PDP context ("Attach success", "Rx SM Activate PDP Context Accept", the TUN with an address), a
page by address over GPRS from a server of the test on the host ("browser: loaded
http://10.0.2.2:<port>/", port 18099 on the EL71, 18098 on the S75), a call ("telephony: call
outgoing dialing 1000": the network assigns it a dedicated channel, RR_EST_CNF and CM SERVICE
REQUEST, and the built-in cell rejects it), the page again over GPRS after the call, and About
with the SIM's number (test/emu/<board>/goldens/telephony-about.png). The cell's GSMTAP copy of
the uplink SDCCH gives the classmarks, decoded with pycrate: Classmark 1 of the LOCATION UPDATING
REQUEST and Classmark 2 of the CM SERVICE REQUEST must offer A5/1 and neither A5/2 nor A5/3
(third_party/osmocom/patches/mobile-no-a5-2.patch). The built-in cell takes no
calls to a traffic channel, so the assignment of one needs the Osmocom network
(test/emu/gsmnet_call.py). The instances are stopped; the serial logs are
build/run/<name>/serial.log, build/run/<name>-pin/serial.log and build/run/<name>-both/serial.log.

  test/emu/telephony.py [--board el71|s75|s68 ...] [--name PREFIX] [--seconds S] [--no-build]
                        [--both] [--update-goldens]

--both runs only the last pass (GSM service and GPRS in one boot).

Needs the Osmocom sources (tools/telephony/fetch_osmocom.py, build/osmocom-src) and
FW89_FULLFLASH_<BOARD>; exits 77 ("skip") when either is missing.
"""
import argparse
import os
import re
import socket
import subprocess
import sys
import threading
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SKIP = 77
ANSI = re.compile(r"\x1b\[[0-9;]*m")


def strip(text):
	return ANSI.sub("", text.replace("\0", ""))


class Uplink(threading.Thread):
	"""The layer 3 messages the built-in cell decodes on the uplink SDCCH (its --gsm-gsmtap copy),
	on a loopback address of the instance's own."""

	def __init__(self, name):
		super().__init__(daemon=True)
		h = zlib.crc32(name.encode())
		self.host = f"127.89.{1 + h % 250}.{1 + (h >> 8) % 250}"
		self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
		self.sock.bind((self.host, 4729))
		self.sock.settimeout(0.5)
		self.l3 = []
		self.running = True
		self.start()

	def run(self):
		while self.running:
			try:
				d = self.sock.recv(512)
			except socket.timeout:
				continue
			# GSMTAP v2: the ARFCN's uplink flag, sub-type SDCCH/4 without the ACCH flag; then the
			# LAPDm frame: address, control, length indicator, the information field.
			if len(d) < 16 or d[0] != 2 or not d[4] & 0x40 or d[12] != 0x07:
				continue
			frame = d[d[1] * 4:]
			if len(frame) >= 3 and frame[2] >> 2:
				self.l3.append(bytes(frame[3:3 + (frame[2] >> 2)]))

	def stop(self):
		self.running = False
		self.join(2)
		self.sock.close()


def check_classmarks(board, l3s):
	"""The A5 algorithms the classmarks offer (TS 24.008 10.5.1.5, 10.5.1.6): Classmark 1 of the
	LOCATION UPDATING REQUEST and Classmark 2 of the CM SERVICE REQUEST, decoded with pycrate. A5/1
	only: 3GPP TS 43.020 says an MS shall not support A5/2, and layer 1's A5/3 is not verified."""
	from pycrate_mobile.TS24008_IE import MSCm1, MSCm2

	failures = []
	cm1 = next((m[8:9] for m in l3s if len(m) > 8 and m[0] & 0x0F == 5 and m[1] & 0x3F == 0x08), None)
	cm2 = next((m[4:4 + m[3]] for m in l3s if len(m) > 6 and m[0] & 0x0F == 5 and m[1] & 0x3F == 0x24),
	           None)
	if cm1 is None:
		failures.append("air: no LOCATION UPDATING REQUEST on the uplink SDCCH")
	else:
		ie = MSCm1()
		ie.from_bytes(cm1)
		a5_1 = not ie["NoA51"].get_val()
		print(f"{board}: classmark 1 {cm1.hex()}: A5/1 {'yes' if a5_1 else 'no'}")
		if not a5_1:
			failures.append(f"classmark 1 {cm1.hex()}: no A5/1")
	if cm2 is None:
		failures.append("air: no CM SERVICE REQUEST on the uplink SDCCH")
	else:
		ie = MSCm2()
		ie.from_bytes(cm2)
		a5 = (not ie["NoA51"].get_val(), bool(ie["A52"].get_val()), bool(ie["A53"].get_val()))
		print(f"{board}: classmark 2 {cm2.hex()}: " +
		      ", ".join(f"A5/{i + 1} {'yes' if v else 'no'}" for i, v in enumerate(a5)))
		if a5 != (True, False, False):
			failures.append(f"classmark 2 {cm2.hex()}: A5/1, A5/2, A5/3 = {a5}, expected A5/1 only")
	return failures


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


HTTP_PORTS = {"el71": 18099, "s75": 18098, "s68": 18097}  # check.sh runs the boards at once
LOADED = re.compile(rb"browser: (loaded|failed) [^\r\n]*\r?\n")


def both_pass(board, name, args):
	"""One boot: GSM service and GPRS data together (D64)."""
	sys.path.insert(0, str(Path(__file__).resolve().parent))
	from uidemo import Phone, emu_ok

	inst = name
	failures = []
	port = HTTP_PORTS[board]
	out = ROOT / "build" / f"{board}-debug"
	if not args.no_build:
		run = subprocess.run([sys.executable, str(ROOT / "tools/fw89.py"), "build", "--board", board,
		                      "--debug"], cwd=ROOT, stdout=subprocess.PIPE,
		                     stderr=subprocess.STDOUT, text=True, errors="replace")
		if run.returncode != 0:
			return [f"the build failed: {run.stdout.strip().splitlines()[-1:] }"]
	flash = ROOT / "tmp" / f"{inst}-flash" / "flash.bin"
	flash.parent.mkdir(parents=True, exist_ok=True)
	if subprocess.run([sys.executable, str(ROOT / "tools/fw89.py"), "flash", "--board", board,
	                   "--debug", "--no-samples", "--out", str(flash)],
	                  cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT).returncode != 0:
		return ["flash failed"]
	www = ROOT / "build/run" / inst / "www"
	server = None
	uplink = Uplink(inst)
	emu("start", inst, "--device", f"siemens-{board}", "--flash", str(flash), "--serial",
	    "--gsm-gsmtap", uplink.host)
	try:
		# The page by address: a server of the test on the host (the emulator's network reaches it
		# as 10.0.2.2). It starts after emu.py start, which clears the instance's directory.
		www.mkdir(parents=True, exist_ok=True)
		(www / "index.html").write_text("<html><body><p>FW89, GSM and GPRS in one image</p></body></html>\n")
		server = subprocess.Popen([sys.executable, "-m", "http.server", str(port), "--bind", "0.0.0.0",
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
			emu_ok("serial", inst, "--send", r"fw89 browser fetch http://10.0.2.2:%d/\r" % port,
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
		emu_ok("serial", inst, "--send", r"fw89 telephony report\r",
		       "--expect", r"telephony: l1ctl tx=", "--timeout", 20)
	finally:
		if server:
			server.terminate()
		emu("stop", inst)
		uplink.stop()
	failures += check_classmarks(board, uplink.l3)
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
	if not reports:
		failures.append("no answer to fw89 telephony report")
	else:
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
	parser.add_argument("--board", action="append", choices=["el71", "s75", "s68"])
	parser.add_argument("--name", default="telephony", help="instance name prefix")
	parser.add_argument("--seconds", type=float, default=120, help="emulator seconds per board")
	parser.add_argument("--no-build", action="store_true")
	parser.add_argument("--both", action="store_true",
	                    help="only the last pass (GSM service and GPRS in one boot)")
	parser.add_argument("--update-goldens", action="store_true",
	                    help="write the About goldens (telephony-about.png) instead of comparing")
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
		if not args.both:
			ok = registration_pass(board, name, args) and ok
		both = both_pass(board, f"{name}-both", args)
		for failure in both:
			print(f"FAIL {board}: both: {failure}")
		if both:
			ok = False
		else:
			print(f"PASS {board}: GSM service and GPRS in one boot: location update, number, "
			      "page over GPRS, call dialled, page again, About")
	if not ran:
		return SKIP
	return 0 if ok else 1


def registration_pass(board, name, args):
	"""The registration, then the PIN on the same flash; True when both passed."""
	cmd = [sys.executable, str(ROOT / "tools/fw89.py"), "run", "--board", board, "--debug",
	       "--seconds", str(args.seconds), "--name", name, "--no-samples", "--keep",
	       *(["--no-build"] if args.no_build else [])]
	serial = ROOT / "build/run" / name / "serial.log"
	serial.unlink(missing_ok=True)  # judged on this run's log only, never on an older run's
	r = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
	                   text=True, errors="replace")
	emu("serial", name, "--send", r"fw89 telephony report\r", "--expect", r"telephony: l1ctl tx=",
	    "--timeout", 20)
	emu("stop", name)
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
	flash = ROOT / "build/run" / name / "flash.bin"
	pin = pin_pass(board, name, flash) if flash.exists() else ["no flash.bin to boot again"]
	for failure in pin:
		print(f"FAIL {board}: PIN: {failure}")
	if not pin:
		print(f"PASS {board}: telephony: PIN dialog unlocked the SIM")
	return not failures and not pin


if __name__ == "__main__":
	sys.exit(main())
