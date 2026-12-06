#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S0.3 DSP harness: assemble FW89's hello routines, build the bare-metal harness into an EL71
emulator flash, run it, and check the TAP result and the stock PCM tone in the captured audio.

Needs FW89_FULLFLASH_EL71 (exits 77, "skip", without it) and the Teakra tools
(dsp/tools/build-teakra.sh, run here when they are missing). Everything is built in --build-dir.

The harness links the bsp's runtime and its DSP and audio drivers, so it is not built on os/bare;
its TAP output (the bsp's test.c) is judged by the HAL test runner's checks (tools/emu/haltest.py).
"""
import argparse
import os
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(ROOT / "tools/emu"))

import haltest  # noqa: E402
SOURCES = ("hello", "overlay-xor", "overlay-negsum")
SKIP = 77
FLASH_BASE = 0xA0000000
FW89_SLOT = 0xA0080000


def run(*args, **kwargs):
	print("+", " ".join(str(a) for a in args), flush=True)
	return subprocess.run([str(a) for a in args], check=True, cwd=ROOT, **kwargs)


def assemble(gen):
	gen.mkdir(parents=True, exist_ok=True)
	for name in SOURCES:
		ident = "fw89_dsp_" + name.replace("-", "_")
		run(sys.executable, "dsp/tools/dspasm.py", f"dsp/hello/{name}.asm", "--out",
			gen / f"{name}.bin", "--symbols", gen / f"{name}.json", "--listing", gen / f"{name}.lst")
		run(sys.executable, "dsp/tools/dspstream.py", "header", "--name", ident, "--symbols",
			gen / f"{name}.json", "--out", gen / f"fw89-dsp-{name}.h", gen / f"{name}.bin")


def stock_stream(flash, out):
	"""The DSP stream build-flash copied into the stock region (tools/fw89img/README.md)."""
	data = flash.read_bytes()
	region = struct.unpack_from("<I", data, FW89_SLOT - FLASH_BASE + 0x60)[0] - FLASH_BASE
	if data[region:region + 4] != b"F89S":
		raise SystemExit(f"no stock region index at {region + FLASH_BASE:08X}")
	for i in range(struct.unpack_from("<H", data, region + 6)[0]):
		entry = region + 0x10 + i * 0x40
		kind, _, offset, length = struct.unpack_from("<HHII", data, entry + 0x10)
		if kind == 1:
			out.write_bytes(data[region + offset:region + offset + length])
			return out
	raise SystemExit("no DSP stream in the stock region")


def build(build_dir, gen, base):
	printf = ROOT / "third_party/bsp/third_party/printf/CMakeLists.txt"
	if not printf.exists():
		run("git", "-C", "third_party/bsp", "submodule", "update", "--init", "third_party/printf")
	cmake = build_dir / "cmake"
	run("cmake", "-S", HERE, "-B", cmake, "-G", "Ninja", f"-DFW89_DSP_GENERATED={gen}")
	run("cmake", "--build", cmake)
	image = build_dir / "dsp-hello.img"
	flash = build_dir / "flash.bin"
	run("tools/fw89img/fw89img", "mkimage", "--board", "el71", "--elf", cmake / "dsp-hello.elf",
		"--out", image)
	run("tools/fw89img/fw89img", "build-flash", "--board", "el71", "--base", base, "--image", image,
		"--out", flash)
	stock = stock_stream(flash, build_dir / "stock-dsp.bin")
	for name in SOURCES:
		run(sys.executable, "dsp/tools/dspstream.py", "check", "--stock", stock, gen / f"{name}.bin")
	return flash


def emulate(name, flash, timeout):
	emu = [sys.executable, "tools/emu/emu.py"]
	run(*emu, "start", name, "--device", "siemens-el71", "--flash", flash, "--serial", "--wav")
	try:
		subprocess.run(emu + ["wait", name, "--serial", haltest.END, "--timeout", str(timeout)],
			cwd=ROOT)
	finally:
		run(*emu, "stop", name)
	state = ROOT / "build/run" / name
	return (state / "serial.log").read_bytes().replace(b"\0", b"").decode(errors="replace"), \
		state / "audio.wav"


def main():
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--build-dir", type=Path, default=ROOT / "build/emu/el71/dsp-hello")
	parser.add_argument("--name", default="dsp-hello", help="emulator instance name")
	parser.add_argument("--timeout", type=int, default=120, help="seconds to wait for the result")
	args = parser.parse_args()

	base = os.environ.get("FW89_FULLFLASH_EL71")
	if not base:
		print("skip: FW89_FULLFLASH_EL71 is not set")
		return SKIP
	if not (ROOT / "build/teakra/bin/teak-assembler").exists() and \
		"TEAK_ASSEMBLER" not in os.environ:
		run("dsp/tools/build-teakra.sh")

	build_dir = args.build_dir.resolve()
	gen = build_dir / "gen"
	assemble(gen)
	flash = build(build_dir, gen, base)
	log, wav = emulate(args.name, flash, args.timeout)
	(build_dir / "serial.log").write_text(log)
	print(log)

	tap = haltest.parse_tap(log)
	failures = haltest.problems(tap) + haltest.failed_tests(tap)
	for failure in failures:
		print("FAIL", failure)
	ok = not failures
	python = ROOT / ".venv/bin/python"
	tone = subprocess.run([python, "tools/emu/audio.py", "tone", wav, "--freq", "440",
		"--min-duration", "2.5"], cwd=ROOT)
	ok = ok and tone.returncode == 0
	print("dsp-hello:", "PASS" if ok else "FAIL")
	return 0 if ok else 1


if __name__ == "__main__":
	sys.exit(main())
