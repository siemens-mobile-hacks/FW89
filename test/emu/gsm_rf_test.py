#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare registration on the built-in cell using disposable copies of the same flash."""
import argparse
import collections
import os
import socket
import struct
import subprocess
import sys
import time
import zlib
from dataclasses import dataclass

from tx_power_test import (Burst, RAMP_FIRST, RAMP_LAST, ROOT, TEMP_LINE, board_file, compare,
                           emu, emu_driver, thermistor_c)

sys.path.insert(0, str(ROOT / "third_party/siegsm/tools/gsmnet"))
import gsmtap  # noqa: E402


@dataclass
class Capture:
	messages: list
	tx: list
	gains: collections.Counter
	before: dict
	acquisition: set


def event_of(packet):
	if len(packet) < 16 or packet[2] != 1:
		return None
	chan = packet[12]
	payload = packet[packet[1] * 4:]
	up = bool(packet[4] & 0x40)
	if up and chan == 3 and len(payload) == 1:
		return ("access", payload[0] >> 4)
	if chan == 2 and not up and payload[1:3] == b"\x06\x3f":
		return ("assignment", (payload[:7] + payload[10:]).hex())
	if chan != 7:
		return ("unexpected uplink", chan) if up else None
	if payload == b"\x01\x03\x01" + b"\x2b" * 20:
		return None  # empty UI when there is nothing queued
	if (len(payload) == 23 and payload[3:5] == b"\x05\x08" and
	        (payload[11] & 0x60) in (0x20, 0x40)):
		# Only the phase revision differs. Keep the LAI, power class and identity.
		payload = payload[:11] + bytes([payload[11] & 0x9f]) + payload[12:]
	return ("UL" if up else "DL", payload.hex())


def capture(name, flash, device, arfcn, path, timeout):
	log = ROOT / "build/run" / name / "trace.log"
	log.unlink(missing_ok=True)
	h = zlib.crc32(name.encode())
	host = f"127.89.{1 + h % 250}.{1 + (h >> 8) % 250}"
	with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock, path.open("wb") as out:
		sock.bind((host, gsmtap.GSMTAP_PORT))
		sock.settimeout(1)
		out.write(gsmtap.pcap_header())
		r = emu("start", name, "--device", device, "--flash", flash, "--accessory", "data-cable",
		        "--serial", "--gsm-arfcn", arfcn, "--gsm-gsmtap", host,
		        "--trace-io", "TPU,RF", "--trace-time")
		if r.returncode:
			raise RuntimeError(r.stdout[-500:])
		try:
			end = time.monotonic() + timeout
			while time.monotonic() < end:
				try:
					packet, src = sock.recvfrom(65535)
				except socket.timeout:
					continue
				frame = gsmtap.wrap(packet, src)
				sec, us = divmod(time.time_ns() // 1000, 1000000)
				out.write(struct.pack("<IIII", sec, us, len(frame), len(frame)) + frame)
				event = event_of(packet)
				if event and event[0] == "UL" and event[1].startswith("015301"):
					break
			else:
				raise RuntimeError(f"{name}: missing disconnect")
		finally:
			emu("stop", name)
	return read_capture(path, log)


def read_capture(path, log):
	messages = []
	blocks = []
	access = None
	for packet in gsmtap.read_pcap(path):
		event = event_of(packet)
		if event:
			messages.append(event)
		if packet[2] == 1 and packet[4] & 0x40:
			fn = int.from_bytes(packet[8:12], "big")
			if packet[12] == 3:
				access = fn
			elif packet[12] == 7 and access is not None:
				blocks.append((fn - access) % 2715648)
	if not blocks or not messages or messages[-1][0] != "UL" or not messages[-1][1].startswith("015301"):
		raise RuntimeError(f"{path}: missing access or disconnect")
	return bursts(log, messages, blocks, access)


def frame_offset(tx, burst):
	# One GSM frame is 60/13 ms.
	return round((burst.burst[0][0] - tx[0].burst[0][0]) * 650 / 3)


def bursts(log, messages, blocks, access):
	b = Burst()
	tx = []
	gains = collections.Counter()
	before = {}
	acquisition = set()
	with log.open(errors="replace") as lines:
		for line in lines:
			if "WRITE" not in line:
				continue
			b.line(line)
			if "[RF]" in line and " 02: " in line and b.last_r1:
				r1 = b.last_r1[2]
				r2 = int(line.split(" 02: ")[1].split()[0], 16)
				if tx:
					gains[r1, r2] += 1
				else:
					before[r1] = r2
					acquisition.add((r1, r2))
			if b.done():
				tx.append(b)
				# GSMTAP reports the first frame of DISC. Shutdown can lag into GPRS.
				if frame_offset(tx, b) >= blocks[-1] + 3:
					break
				b = Burst()
				b.init_done = True
				b.ram = tx[-1].ram.copy()
	offsets = [frame_offset(tx, burst) for burst in tx]
	expected = {start + i for start in blocks for i in range(4)}
	missing = expected.difference(offsets)
	extra = set(offsets) - expected - {0}
	# Combined SDCCH/4 subchannel 0: UL SDCCH at T3 37, UL SACCH at FN mod 102 = 57.
	# The built-in cell does not deliver those uplink SACCH blocks to GSMTAP.
	first = blocks[0] + (57 - access - blocks[0]) % 102
	for start in range(first, blocks[-1], 102):
		group = set(range(start, start + 4))
		if group <= extra:
			extra -= group
	if (not gains or len(offsets) != len(set(offsets)) or missing or extra or
	        any((access + start) % 51 != 37 for start in blocks)):
		raise RuntimeError(f"{log}: inconsistent RF frames {offsets}, SDCCH starts {blocks}")
	print(log.parent.name, len(tx), "bursts, RX (R1,R2,count)",
	      " ".join(f"{r1:x}/{r2:x}/{n}" for (r1, r2), n in gains.most_common(8)), flush=True)
	if not all(off in tx[0].ramp for off in range(RAMP_FIRST, RAMP_LAST + 4, 4)):
		raise RuntimeError(f"{log}: incomplete ramp")
	return Capture(messages, tx, gains, before, acquisition)


def check(stock, fw):
	expected, reference, stock_gain = stock.messages, stock.tx, stock.gains
	actual, observed, fw_gain = fw.messages, fw.tx, fw.gains
	errors = []
	for r1 in sorted({r for r, _ in stock_gain} | {r for r, _ in fw_gain}):
		ref = sorted(v for r, v in stock_gain if r == r1)
		got = sorted(v for r, v in fw_gain if r == r1)
		if not ref or not got:
			errors.append(f"missing RX window R1={r1:x}")
		elif ref != got:
			print(f"DIFF R1={r1:x} R2 stock={ref} FW89={got} (camp gain, gsm-l1-rf.md fact 22)")
			# HD15515x mode 3 is the monitor. Demodulation keeps the search gain.
			held = got == [fw.before.get(r1)]
			monitor = r1 >> 19 == 3 and got == [0x2d]
			search = r1 >> 19 == 0 and (r1, got[0]) in stock.acquisition
			if not held or not (monitor or search or all(v in ref for v in got)):
				errors.append(f"unexplained gain R1={r1:x} R2={got}")
	if actual != expected or [e[0] for e in expected] != [
	        "access", "assignment", "UL", "DL", "DL", "UL", "DL", "UL", "UL"]:
		errors.append(f"registration differs: {expected} vs {actual}")
	for i, burst in enumerate(observed):
		# Dedicated SDCCH blocks can include different numbers of idle UI frames.
		pattern = reference[0 if not i else 1]
		errors.extend(f"burst {i}: {e}" for e in compare(pattern, burst))
	for i, burst in enumerate(reference[2:], 2):
		errors.extend(f"stock burst {i}: {e}" for e in compare(reference[1], burst))
	return errors


def live_cycle(name, flash, board, timeout):
	"""Check the worker resamples M_0 without restarting the radio."""
	sensor = "/machine/peripheral/VCXO_TEMP temperature"
	log = ROOT / "build/run" / name / "serial.log"
	device = board_file(board, 9300, name)
	emu_driver.start(name, str(device), str(flash), serial=True, accessory="data-cable")
	try:
		emu_driver.serial_expect(name, r"telephony: l1 start 0", timeout)
		for ohm, state in [(9300, 1), (3000, 2), (16000, 0), (9300, 1)]:
			value = thermistor_c(ohm)
			emu_driver.monitor(name, f"qom-set {sensor} {value}")
			if int(emu("mon", name, f"qom-get {sensor}").stdout.strip()) != value:
				raise RuntimeError(f"{name}: failed to set sensor to {value}")
			end = time.monotonic() + timeout
			while True:
				pos = log.stat().st_size
				emu_driver.serial_send(name, b"fw89 telephony report\r")
				stop = emu_driver.serial_expect(name, r"telephony: l1 tx temperature=[^\n]*\n", 60, pos)
				line = TEMP_LINE.search(log.read_bytes()[pos:stop].decode(errors="replace"))
				if line and line[4].strip() == "ok" and int(line[3]) == state:
					print("PASS", name, value, "C input", line[0].strip(), flush=True)
					break
				if time.monotonic() >= end:
					raise RuntimeError(f"{name}: never reached temperature state {state}")
				time.sleep(5)
	finally:
		emu_driver.stop(name)


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--board", default="el71", choices=["el71", "s75"])
	parser.add_argument("--name", default="gsm-rf")
	parser.add_argument("--no-build", action="store_true")
	parser.add_argument("--replay", action="store_true", help="check retained PCAPs and traces without booting")
	parser.add_argument("--live", action="store_true", help="also cycle the running FW89 sensor via QOM")
	parser.add_argument("--arfcn", type=int, default=512)
	parser.add_argument("--ohm", action="append", type=int)
	parser.add_argument("--timeout", type=float, default=180)
	a = parser.parse_args()
	if a.live and a.replay:
		parser.error("--live and --replay are mutually exclusive")
	base = os.getenv(f"FW89_FULLFLASH_{a.board.upper()}")
	if not base and not a.replay:
		print(f"{a.board}: skipped (no stock flash)")
		return 77
	out = ROOT / "tmp" / a.name
	out.mkdir(parents=True, exist_ok=True)
	flash = out / "flash.bin"
	tool = [sys.executable, str(ROOT / "tools/fw89.py")]
	opts = ["--board", a.board, "--debug"]
	if not a.no_build and not a.replay:
		subprocess.run(tool + ["build", *opts], cwd=ROOT, check=True)
	if not a.replay:
		subprocess.run(tool + ["flash", *opts, "--no-samples", "--out", flash], cwd=ROOT, check=True)
	if a.live and not a.replay:
		live_cycle(a.name + "-live", flash, a.board, a.timeout)
	failed = False
	ramps = set()
	for ohm in a.ohm or [16000, 9300, 3000]:
		if not a.replay:
			device = board_file(a.board, ohm, a.name)
		tag = f"{a.board}-{a.arfcn}-{ohm}"
		print(tag, thermistor_c(ohm), "C", flush=True)
		pair = []
		for label, image in [("stock", base), ("fw89", flash)]:
			name = f"{a.name}-{tag}-{label}"
			path = out / f"{tag}-{label}.pcap"
			if a.replay:
				pair.append(read_capture(path, ROOT / "build/run" / name / "trace.log"))
			else:
				pair.append(capture(name, image, device, a.arfcn, path, a.timeout))
		errors = check(*pair)
		ramps.add(tuple(sorted(pair[0].tx[0].ramp.items())))
		for error in errors[:8]:
			print("FAIL", tag, error, flush=True)
		if not errors:
			print("PASS", tag, "registration, TX commands, timing and ramps", flush=True)
		failed |= bool(errors)
	if not a.ohm and a.board == "el71" and len(ramps) != 3:
		print("FAIL stock sweep did not exercise three distinct first-burst ramps")
		failed = True
	return int(failed)


if __name__ == "__main__":
	sys.exit(main())
