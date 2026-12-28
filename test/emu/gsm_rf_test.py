#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare registration on the built-in cell or a single external OsmoBTS using disposable copies of the same flash."""
import argparse
import collections
import os
import socket
import struct
import subprocess
import sys
import time
import zlib
from dataclasses import dataclass, field
from pathlib import Path

from tx_power_test import (Burst, RAMP_FIRST, RAMP_LAST, ROOT, STROBE_US, TEMP_LINE, board_file, compare,
                           emu, emu_driver, thermistor_c)

sys.path.insert(0, str(ROOT / "third_party/siegsm/tools/gsmnet"))
import gsmtap  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402


@dataclass
class Capture:
	messages: list
	tx: list
	gains: collections.Counter      # (R1, R2) on the common channels, from the access on
	dedicated: collections.Counter  # (R1, R2) from the SDCCH's first downlink block on
	before: dict
	acquisition: set
	accesses: int = 1
	frame_error: str = ""
	carried: collections.Counter = field(default_factory=collections.Counter)  # of dedicated: the first bursts' at the gain it started with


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


def capture(name, flash, device, arfcn, path, timeout, cell):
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
		        "--trace-io", "TPU,RF", "--trace-time", *cell)
		if r.returncode:
			raise RuntimeError(r.stdout[-500:])
		try:
			end = PhoneDeadline(name, timeout)
			while not end.expired():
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


def next_packet(stream):
	"""Read only complete records. tcpdump may still be writing the last one."""
	pos = stream.tell()
	header = stream.read(16)
	if len(header) == 16:
		size = struct.unpack_from("<I", header, 8)[0]
		if size > 262144:
			raise RuntimeError("invalid PCAP record")
		frame = stream.read(size)
		if len(frame) == size:
			return header[:8], frame
	stream.seek(pos)
	return None


def external_capture(name, flash, device, arfcn, path, timeout, source):
	"""Split a running tcpdump -i lo -U -s0 -w FILE 'udp dst port 4729' by boot."""
	log = ROOT / "build/run" / name / "trace.log"
	log.unlink(missing_ok=True)
	with source.open("rb") as stream, path.open("wb") as out:
		header = stream.read(24)
		if header[:4] != bytes.fromhex("d4c3b2a1") or header[20:] != b"\x01\0\0\0":
			raise RuntimeError("need a little-endian Ethernet PCAP from tcpdump")
		while next_packet(stream) is not None:
			pass
		out.write(gsmtap.pcap_header())
		r = emu("start", name, "--device", device, "--flash", flash, "--accessory", "data-cable",
		        "--serial", "--gsm", "trxmux", "--sim-imsi", "001010000001000",
		        "--trace-io", "TPU,RF", "--trace-time")
		if r.returncode:
			raise RuntimeError(r.stdout[-500:])
		try:
			end = PhoneDeadline(name, timeout)
			accepted = False
			while not end.expired():
				record = next_packet(stream)
				if record is None:
					time.sleep(0.05)
					continue
				stamp, frame = record
				ip, g = frame[14:], frame[42:]
				if (len(g) < 16 or ip[0] != 0x45 or ip[9] != 17 or
				        int.from_bytes(ip[22:24], "big") != gsmtap.GSMTAP_PORT):
					continue
				if int.from_bytes(g[4:6], "big") & 0x3fff != arfcn or g[2] != 1:
					continue
				out.write(stamp + struct.pack("<II", len(ip), len(ip)) + ip)
				if g[12] == 6 and g[3] == 0:
					d = g[g[1] * 4:]
					if not g[4] & 64 and d[3:5] == b"\x05\x02":
						accepted = True
					if accepted and g[4] & 64 and d[:3] == b"\x01\x53\x01":
						break
			else:
				raise RuntimeError(f"{name}: no accepted location update and DISC")
		finally:
			emu("stop", name)
	return external_read(path, log, arfcn)


def external_read(path, log, arfcn):
	accesses, blocks, messages = [], [], []
	power, ordered = set(), set()
	assigned = False
	requests = set()
	reports = []
	sabm = None
	for g in gsmtap.read_pcap(path):
		fn = int.from_bytes(g[8:12], "big")
		ch, up, d = g[12], bool(g[4] & 64), g[g[1] * 4:]
		if int.from_bytes(g[4:6], "big") & 0x3fff != arfcn:
			raise RuntimeError(f"{path}: wrong carrier")
		if ch in (4, 5) and d[1:3] == b"\x06\x3f":
			assigned = (d[7:10] in requests and d[4] == 0x20 and
			            (int.from_bytes(d[5:7], "big") & 0x3ff) == arfcn)
		if ch in (6, 134) and g[3] != 0:
			raise RuntimeError(f"{path}: expected SDCCH/4 on timeslot 0")
		if ch == 1 and d[1:3] == b"\x06\x1b":
			power.add(d[14] & 31)
		if ch == 3 and up:
			accesses.append(fn)
			# Request Reference carries RA and T1', T3, T2 of the original RACH.
			ref = ((fn // 1326) % 32) << 11 | (fn % 51) << 5 | fn % 26
			requests.add(d + ref.to_bytes(2, "big"))
		if ch in (6, 134) and up:
			blocks.append(fn)
		if ch == 134 and up:
			if d[5:7] != b"\x06\x15":
				raise RuntimeError(f"{path}: unexpected uplink SACCH {d.hex()}")
			reports.append((d[0] & 31, d[7] & 63, not bool(d[8] & 64)))
		if ch == 134 and not up:
			ordered.add(d[0] & 31)
		# Ignore idle UI and supervisory RR. An I frame may acknowledge
		# the same data instead when the next message is ready.
		if ch == 6 and d != b"\x01\x03\x01" + b"\x2b" * 20 and d[1] & 15 != 1:
			if up and d[:5] == b"\x01\x3f\x49\x05\x08":
				if len(messages) == 1 and d == sabm:
					print(path.name, "SABM retransmission at FN", fn, flush=True)
					continue
				sabm = d
			if d[3:5] == b"\x05\x08" and (d[11] & 0x60) in (0x20, 0x40):
				d = d[:11] + bytes([d[11] & 0x9f]) + d[12:]
			if not up and d[3:5] == b"\x05\x02" and d[10:13] == b"\x17\x05\xf4":
				d = d[:13] + bytes(4) + d[17:]  # MSC allocates a fresh TMSI
			messages.append(("UL" if up else "DL", d.hex()))
	sequence = [(direction, data[6:10]) for direction, data in messages]
	if sequence != [("UL", "0508"), ("DL", "0508"), ("DL", "0502"),
	                ("UL", "055b"), ("DL", "060d"), ("UL", "2b2b")]:
		raise RuntimeError(f"{path}: unexpected location update {sequence}")
	if (not assigned or len(power) != 1 or ordered != power or not accesses or not blocks or not messages or
	        messages[-1] != ("UL", "015301" + "2b" * 20)):
		raise RuntimeError(f"{path}: incomplete registration or varying power {power}/{ordered}")
	if any(pcl not in power for pcl, _, _ in reports):
		raise RuntimeError(f"{path}: SACCH reported power differs from SI3 {reports}")
	print(path.name, "PCL", power, "RACH", accesses, "blocks", blocks,
	      "reports (PCL, RXLEV, valid)", reports, flush=True)
	cap = bursts(log, messages, blocks, accesses[-1], external=True)
	cap.messages.insert(0, ("PCL", power.pop()))
	return cap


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


def bursts(log, messages, blocks, access, external=False):
	b = Burst()
	tx = []
	windows = []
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
					windows.append((b.last_r1[0], r1, r2))
				else:
					before[r1] = r2
					acquisition.add((r1, r2))
			if b.done():
				tx.append(b)
				# GSMTAP reports the first frame of DISC. Shutdown can lag into GPRS.
				if not external and frame_offset(tx, b) >= blocks[-1] + 3:
					break
				b = Burst(b.events)
				b.init_done = True
				b.ram = tx[-1].ram.copy()
	offsets = [frame_offset(tx, burst) for burst in tx]
	accesses = 1
	frame_error = ""
	if external:
		# A RACH is an isolated burst. SDCCH/4 and SACCH each occupy four frames.
		# A restarted TRX can change FN between attempts. Anchor the dedicated
		# channel at the last RACH so an undecoded first SABM remains visible.
		accesses = next((i for i in range(len(tx) - 1) if offsets[i + 1] == offsets[i] + 1), 0)
		if not accesses or not windows or blocks[0] % 51 != 37:
			raise RuntimeError(f"{log}: no access or dedicated traffic")
		expected = {(fn - access) % 2715648 + i for fn in blocks for i in range(4)}
		got = [f - offsets[accesses - 1] for f in offsets[accesses:]]
		# Count complete SACCH groups even without a decoded report.
		# Subchannel zero has uplink SACCH at FN mod 102 = 57.
		for start in range((57 - access) % 102, max(expected) + 20, 102):
			group = set(range(start, start + 4))
			if group <= set(got):
				expected |= group
		if set(got) != expected or len(got) != len(expected):
			missing = sorted((access + f) % 2715648 for f in expected - set(got))
			extra = sorted((access + f) % 2715648 for f in set(got) - expected)
			frame_error = (f"{log.parent.name}: missing RF frames {missing}, "
			               f"unmatched RF frames {extra}, duplicates {len(got) - len(set(got))}")
	else:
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
		if (not windows or len(offsets) != len(set(offsets)) or missing or extra or
		        any((access + start) % 51 != 37 for start in blocks)):
			raise RuntimeError(f"{log}: inconsistent RF frames {offsets}, SDCCH starts {blocks}")
	# The first uplink block is at T3 37, the downlink block before it at 22. Its first window's R1 is
	# 15.4 frames before the uplink's, and that frame's monitor 15.7.
	start = tx[accesses].burst[0][0] - 15.5 * 60 / 13000
	gains = collections.Counter((r1, r2) for t, r1, r2 in windows if t < start)
	dedicated = collections.Counter((r1, r2) for t, r1, r2 in windows if t >= start)
	first = next((r2 for t, _, r2 in windows if t >= start), None)
	carried = collections.Counter((r1, r2) for t, r1, r2 in windows
	                              if start <= t < start + FIRST_MOVE * 60 / 13000 and r2 == first)
	for channel, counts in ("common", gains), ("dedicated", dedicated):
		print(log.parent.name, len(tx), f"bursts, RX {channel} (R1,R2,count)",
		      " ".join(f"{r1:x}/{r2:x}/{n}" for (r1, r2), n in counts.most_common(8)), flush=True)
	if not all(off in tx[0].ramp for off in range(RAMP_FIRST, RAMP_LAST + 4, 4)):
		raise RuntimeError(f"{log}: incomplete ramp")
	return Capture(messages, tx, gains, dedicated, before, acquisition, accesses, frame_error, carried)


# A channel's first 14 bursts keep the gain it started with (8 in 51 frames at most; fact 53).
FIRST_MOVE = 120


def by_channel(gains):
	channels = collections.defaultdict(list)
	for r1, r2 in sorted(gains):
		channels[r1].append(r2)
	return channels


def near(r2, reference):
	"""The same front-end range (bits 7:6) and a PGA step (bits 5:0, 2 dB) at most one away: the
	rounding of a gain moved to the same level from another start."""
	return any(r2 >> 6 == v >> 6 and abs((r2 & 63) - (v & 63)) <= 1 for v in reference)


def between(r2, reference):
	"""The reference's front-end range and a step within its steps, one of rounding on either side."""
	steps = [v & 63 for v in reference if v >> 6 == r2 >> 6]
	return bool(steps) and min(steps) - 1 <= r2 & 63 <= max(steps) + 1


def check_gains(stock, fw):
	errors = []
	common, channel = by_channel(stock.gains), by_channel(stock.dedicated)
	fw_common, fw_channel = by_channel(fw.gains | fw.carried), by_channel(fw.dedicated)
	fw_moved = by_channel(fw.dedicated - fw.carried)
	missing = (common.keys() | channel.keys()) ^ (fw_common.keys() | fw_channel.keys())
	missing |= channel.keys() ^ fw_channel.keys()
	errors.extend(f"missing RX window R1={r1:x}" for r1 in sorted(missing))
	# The gain follows the level as the stock's does. Camped (gsm-l1-rf.md fact 54) the emulator's
	# bursts and monitors differ by 7.5 dB, and the order of the windows decides which moved it last.
	for r1, got in fw_common.items():
		carrier = r1 & 0x7ffff
		ref = [v for c in (common, channel) for k, vs in c.items() if k & 0x7ffff == carrier for v in vs]
		if common.get(r1) != got:
			print(f"DIFF R1={r1:x} R2 stock={common.get(r1)} FW89={got} (camped)")
		if not all(between(v, ref) for v in got):
			errors.append(f"camped gain R1={r1:x} R2={got}, stock {ref}")
	# On the dedicated channel both move it together, after the first bursts at the camp's gain (fact 53).
	for r1, got in fw_moved.items():
		ref = channel.get(r1, [])
		if ref != got:
			print(f"DIFF R1={r1:x} R2 stock={ref} FW89={got} (dedicated channel)")
		if not all(near(v, ref) for v in got):
			errors.append(f"dedicated channel gain R1={r1:x} R2={got}, stock {ref}")
	return errors


def check(stock, fw):
	expected, reference = stock.messages, stock.tx
	actual, observed = fw.messages, fw.tx
	errors = check_gains(stock, fw)
	valid = expected[0][0] == "PCL" or [e[0] for e in expected] == [
	        "access", "assignment", "UL", "DL", "DL", "UL", "DL", "UL", "UL"]
	if actual != expected or not valid:
		errors.append(f"registration differs: {expected} vs {actual}")
	if observed and observed[0].widths == [3, 1, 1] and observed[0].burst[1][1] == 3:
		guards = observed[-1].events.guards
		if guards != len(observed):
			errors.append(f"{len(observed)} uplink bursts but {guards} frame guards")
	for i, burst in enumerate(observed):
		# Dedicated SDCCH blocks can include different numbers of idle UI frames.
		pattern = reference[0 if i < fw.accesses else stock.accesses]
		errors.extend(f"burst {i}: {e}" for e in compare(pattern, burst, check_init=i == 0))
	for i, burst in enumerate(reference[1:], 1):
		pattern = reference[0 if i < stock.accesses else stock.accesses]
		errors.extend(f"stock burst {i}: {e}" for e in compare(pattern, burst, check_init=False))
	if not errors and (stock.frame_error or fw.frame_error):
		print("TX commands, timing, ramps and normalized registration match, frame accounting failed")
	errors.extend(c.frame_error for c in (stock, fw) if c.frame_error)
	return errors


def live_cycle(name, flash, board, timeout, external=False):
	"""Check the worker resamples M_0 without restarting the radio."""
	sensor = "/machine/peripheral/VCXO_TEMP temperature"
	log = ROOT / "build/run" / name / "serial.log"
	device = board_file(board, 9300, name)
	opts = dict(gsm=emu_driver.gsm_args("trxmux"), sim=emu_driver.sim_args(imsi="001010000001000")) if external else {}
	emu_driver.start(name, str(device), str(flash), serial=True, accessory="data-cable", **opts)
	try:
		emu_driver.serial_expect(name, r"telephony: l1 start 0", timeout)
		for ohm, state in [(9300, 1), (3000, 2), (16000, 0), (9300, 1)]:
			value = thermistor_c(ohm)
			emu_driver.monitor(name, f"qom-set {sensor} {value}")
			if int(emu("mon", name, f"qom-get {sensor}").stdout.strip()) != value:
				raise RuntimeError(f"{name}: failed to set sensor to {value}")
			end = PhoneDeadline(name, timeout)
			while True:
				pos = log.stat().st_size
				emu_driver.serial_send(name, b"fw89 telephony report\r")
				stop = emu_driver.serial_expect(name, r"telephony: l1 tx temperature=[^\n]*\n", 60, pos)
				line = TEMP_LINE.search(log.read_bytes()[pos:stop].decode(errors="replace"))
				if line and line[4].strip() == "ok" and int(line[3]) == state:
					print("PASS", name, value, "C input", line[0].strip(), flush=True)
					break
				if end.expired():
					raise RuntimeError(f"{name}: never reached temperature state {state}")
				phone_sleep(name, 5)
	finally:
		emu_driver.stop(name)


def service_programs(log, timings, guard):
	"""S68 service captures may have different slot assignments, TA, levels and payloads.
	Compare relative edges, including both PA edges, and the actual RF bus strobes.
	Registration tests separately check the frame schedule and ramp contents.
	"""
	b = Burst()
	programs = collections.Counter()
	with log.open(errors="replace") as lines:
		for line in lines:
			if "WRITE[" not in line:
				continue
			b.line(line)
			if not b.done():
				continue
			events = [(op, tick, tr) for op, _, tick, tr in b.tx_events if op != 3]
			if not events or [op for op, _, tr in events if tr == 1 << 16] != [1, 2]:
				raise RuntimeError(f"{log}: missing or invalid TXONPA sequence at {b.burst[0][0]}")
			base = events[0][1]
			# Stock can select a later pair of ramp runs in packet mode (board-s68.md).
			edges = tuple((op, t - base, tr - 6 if tr in (54, 55) else tr) for op, t, tr in events)
			bus = tuple((r, v) for _, r, v in b.burst)
			key = bus, tuple(b.widths), edges
			# Timestamps include serialisation. Compare the same telegram lengths.
			start = b.burst[0][0]
			strobes = tuple((t - start) * 1e6 for t, _, _ in b.burst[1:])
			if not guard:
				timings.setdefault(key, strobes)
			if key not in timings:
				raise RuntimeError(f"{log}: no stock program for burst at {start}")
			if any(abs(x - y) > STROBE_US for x, y in zip(strobes, timings[key])):
				raise RuntimeError(f"{log}: RF strobe differs at {start}, {strobes} vs {timings[key]}")
			programs[key] += 1
			b = Burst(b.events)
			b.init_done = True
	total = sum(programs.values())
	if not total or len(b.events.pending) > 1:
		raise RuntimeError(f"{log}: {total} bursts, {len(b.events.pending)} unmatched programs")
	if guard and not total <= b.events.guards <= total + 1:
		raise RuntimeError(f"{log}: {total} bursts but {b.events.guards} frame guards")
	print(log.parent.name, total, "bursts,", len(programs), "programs,", b.events.guards, "frame guards")
	return programs


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--board", default="el71", choices=["el71", "s75", "c81", "s68"])
	parser.add_argument("--name", default="gsm-rf")
	parser.add_argument("--no-build", action="store_true")
	parser.add_argument("--service-traces", type=Path, nargs=2, metavar=("STOCK", "FW89"),
	                    help="compare S68 service traces from --trace-rf on the same carrier")
	parser.add_argument("--replay", action="store_true", help="check retained PCAPs and traces without booting")
	parser.add_argument("--live", action="store_true", help="also cycle the running FW89 sensor via QOM")
	parser.add_argument("--osmocom", type=Path, help="live Ethernet GSMTAP PCAP of a single OsmoBTS via trxmux")
	parser.add_argument("--pcl", type=int, help="require this power control level in SI3 and on SACCH")
	parser.add_argument("--arfcn", type=int, default=512)
	parser.add_argument("--pcs1900", action="store_true", help="use PCS for the built-in cell")
	parser.add_argument("--battery", type=int, help="built-in cell battery input in mV")
	parser.add_argument("--ohm", action="append", type=int)
	parser.add_argument("--timeout", type=float, default=180)
	a = parser.parse_args()
	if a.service_traces:
		stock, fw = a.service_traces
		timings = {}
		service_programs(stock, timings, False)
		service_programs(fw, timings, True)
		print("PASS service RF telegrams and relative transmit edges")
		return 0
	if a.osmocom and (a.pcs1900 or a.battery is not None):
		parser.error("--pcs1900 and --battery require the built-in cell")
	cell = ["--gsm-pcs1900"] if a.pcs1900 else []
	if a.battery is not None:
		cell += ["--battery", a.battery]
	if a.pcl is not None and not a.osmocom:
		parser.error("--pcl requires --osmocom")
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
		live_cycle(a.name + "-live", flash, a.board, a.timeout, a.osmocom)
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
				log = ROOT / "build/run" / name / "trace.log"
				pair.append(external_read(path, log, a.arfcn) if a.osmocom else read_capture(path, log))
			elif a.osmocom:
				pair.append(external_capture(name, image, device, a.arfcn, path, a.timeout, a.osmocom))
			else:
				pair.append(capture(name, image, device, a.arfcn, path, a.timeout, cell))
		errors = check(*pair)
		if a.pcl is not None and pair[0].messages[0] != ("PCL", a.pcl):
			errors.append(f"expected PCL {a.pcl}, saw {pair[0].messages[0]}")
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
