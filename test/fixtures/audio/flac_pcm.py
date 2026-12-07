#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The reference line for `fw89 decode FILE` (services/init/src/decode_cmd.c), from dr_flac on the
host: the PCM's frame count and the SHA-256 of its interleaved 16-bit little-endian samples.

  flac_pcm.py [--pcmdec PATH] FILE...    prints "PCM <frames> <sha256>" per file

pcmdec is test/host's decoder tool (default build/host/audio/pcmdec).
"""

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


def reference(pcmdec, path):
    """(frames, sha256 hex, rate, channels) of PATH decoded by dr_flac."""
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "pcm.s16"
        result = subprocess.run([str(pcmdec), "-b", "dr_flac", "-o", str(out), str(path)],
                                capture_output=True, text=True)
        if result.returncode != 0:
            raise RuntimeError(f"{path}: pcmdec failed: {result.stderr.strip()}")
        info = json.loads(result.stdout.strip().splitlines()[-1])
        data = out.read_bytes()
    if sys.byteorder != "little":
        data = b"".join(data[i + 1:i + 2] + data[i:i + 1] for i in range(0, len(data), 2))
    frames = len(data) // (2 * info["channels"])
    return frames, hashlib.sha256(data).hexdigest(), info["rate"], info["channels"]


def pcm_line(pcmdec, path):
    frames, sha, _, _ = reference(pcmdec, path)
    return f"PCM {frames} {sha}"


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--pcmdec", default=ROOT / "build/host/audio/pcmdec")
    p.add_argument("files", nargs="+")
    a = p.parse_args()
    for f in a.files:
        print(pcm_line(a.pcmdec, f))


if __name__ == "__main__":
    main()
