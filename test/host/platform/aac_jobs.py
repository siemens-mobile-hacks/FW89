#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes aac-jobs.dump for dsp.aac_teakra: AAC-LC synthesis jobs of four fixture streams of
test/fixtures/audio/gen.sh (stereo and mono, long and short windows, TNS, PNS's coefficient path),
cut to a few hundred KB. Each part starts with the reset flag; the jobs keep the stream's order.

  aac_jobs.py PCMDEC FIXTURES OUT     PCMDEC: build/host/audio/pcmdec, FIXTURES: its fixtures
"""

import struct
import subprocess
import sys
import tempfile
from pathlib import Path

# fixture, first job, end
PARTS = (("aac_lc_44k_st.m4a", 0, 34), ("aac_lc_48k_st.aac", 8, 25),
	("aac_pns_44k_st.m4a", 0, 10), ("aac_lc_22k_mo.m4a", 0, 16))
RESET = 0x0001


def jobs(data):
	at = 0
	while at < len(data):
		n = struct.unpack_from("<H", data, at)[0]
		yield list(struct.unpack_from(f"<{n}H", data, at + 2))
		at += 2 + 2 * n


def main():
	if len(sys.argv) != 4:
		sys.exit(__doc__.strip().splitlines()[-1].strip())
	pcmdec, fixtures, out = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
	dump = bytearray()
	with tempfile.TemporaryDirectory() as tmp:
		for name, first, end in PARTS:
			path = Path(tmp) / "jobs"
			subprocess.run([pcmdec, "-A", "0", "-J", str(path), str(fixtures / name)], check=True,
				stdout=subprocess.DEVNULL)
			part = list(jobs(path.read_bytes()))[first:end]
			part[0][0] |= RESET
			for job in part:
				dump += struct.pack(f"<H{len(job)}H", len(job), *job)
	out.write_bytes(dump)


if __name__ == "__main__":
	main()
