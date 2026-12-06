#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""ARM bench of audiod's decoders (T5.1): size, memory and an emulator speed estimate.

  bench.py [--opt -O2 -Os] [--fixtures DIR] [--no-speed]

Builds test/arm/audio for the ARM926EJ-S (ARM mode) at each optimisation level into
build/arm<OPT>, generates the fixtures if no directory is given, and prints Markdown tables:

  size    per decoder from the link map (--gc-sections): its codec library and its own
          backend source, text+rodata (flash) and data+bss (RAM)
  memory  heap peak (malloc'd decoder state and buffers, counted by pcmdec) and stack depth
          (painted stack) while opening, decoding and seeking, under qemu-arm
  speed   guest instructions per second of audio under qemu-arm user mode, counted from
          qemu's in_asm/exec log (icount.py): open-only run subtracted. An instruction count,
          not cycles: MHz figures assume CPI 1.5 on the ARM926 (caches, loads, multiplies)
          and are estimates, not measurements on the phone.
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
CPI = 1.5

# Backend sources and codec libraries per decoder, as the link map names them.
DECODERS = {
    "MP3 (pvmp3)": ("dec_mp3.c", "libfw89_codec_pvmp3.a"),
    "AAC/M4A (PV aacdec)": ("dec_aac.c mp4.c", "libfw89_codec_pvaac.a"),
    "AMR-NB (opencore)": ("dec_amr.c", "libfw89_codec_amrnb.a"),
    "AMR-WB (opencore)": ("", "libfw89_codec_amrwb.a"),
    "Vorbis (Tremor lowmem)": ("dec_vorbis.c", "libfw89_codec_tremor.a"),
    "FLAC (dr_flac)": ("dec_flac.c", "libfw89_codec_drflac.a"),
    "WAV (own)": ("dec_wav.c", ""),
    "registry, readers": ("registry.c common.c", "libfw89_tags.a"),
}

FIXTURES = [
    ("mp3_cbr128_44k_st.mp3", "MP3 128 kbit/s CBR, 44.1 kHz stereo"),
    ("mp3_vbr_48k_st.mp3", "MP3 VBR -V2, 48 kHz stereo"),
    ("mp3_mpeg2_22k_mo.mp3", "MP3 MPEG-2 VBR, 22.05 kHz mono"),
    ("aac_lc_44k_st.m4a", "AAC-LC 128 kbit/s M4A, 44.1 kHz stereo"),
    ("aac_lc_48k_st.aac", "AAC-LC 160 kbit/s ADTS, 48 kHz stereo"),
    ("aac_he_44k_st.aac", "HE-AAC 48 kbit/s ADTS, 44.1 kHz stereo"),
    ("aac_hev2_44k_st.m4a", "HE-AAC v2 32 kbit/s M4A, 44.1 kHz"),
    ("ogg_q4_44k_st.ogg", "Vorbis q4, 44.1 kHz stereo"),
    ("ogg_lavc_48k_st.ogg", "Vorbis q6, 48 kHz stereo"),
    ("flac_16_44k_st.flac", "FLAC -8, 44.1 kHz stereo"),
    ("flac_24_48k_st.flac", "FLAC 24-bit, 48 kHz stereo"),
    ("wav_pcm16_44k_st.wav", "WAV PCM 16-bit, 44.1 kHz stereo"),
    ("wav_ima_44k_st.wav", "WAV IMA ADPCM, 44.1 kHz stereo"),
    ("amr_122.amr", "AMR-NB 12.2 kbit/s"),
    ("awb_2385.awb", "AMR-WB 23.85 kbit/s"),
]

SECTION = re.compile(r"^ (\.\S+|COMMON)\s*$")
ENTRY = re.compile(r"^ (?:(\.\S+|COMMON))?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)$")


def build(opt):
    out = ROOT / f"build/arm{opt}"
    subprocess.run(["cmake", "-S", str(HERE), "-B", str(out),
                    f"-DCMAKE_TOOLCHAIN_FILE={HERE / 'arm926.cmake'}", f"-DFW89_ARM_OPT={opt}"],
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["cmake", "--build", str(out), "--parallel"], check=True,
                   stdout=subprocess.DEVNULL)
    return out


def map_sizes(path):
    """{(archive, member): {"flash": n, "ram": n}} from the memory map of a GNU ld map file."""
    sizes = {}
    pending = None
    in_map = False
    for line in path.read_text().splitlines():
        if line.startswith("Linker script and memory map"):
            in_map = True
            continue
        if not in_map:
            continue
        m = SECTION.match(line)
        if m:
            pending = m.group(1)
            continue
        m = ENTRY.match(line)
        if not m:
            pending = None
            continue
        sect = m.group(1) or pending
        pending = None
        if not sect or int(m.group(2), 16) == 0:
            continue  # discarded or not allocated
        size = int(m.group(3), 16)
        src = m.group(4)
        am = re.match(r".*/([^/(]+)\(([^)]+)\)$", src)
        key = (am.group(1), am.group(2)) if am else (Path(src).name, "")
        kind = "flash" if sect.startswith((".text", ".rodata")) else \
            "ram" if sect.startswith((".data", ".bss", "COMMON")) else None
        if kind:
            d = sizes.setdefault(key, {"flash": 0, "ram": 0})
            d[kind] += size
    return sizes


def decoder_sizes(sizes):
    rows = {}
    for name, (srcs, lib) in DECODERS.items():
        flash = ram = 0
        for (archive, member), d in sizes.items():
            own = archive == "libfw89_audiod_decoder.a" and any(
                member.startswith(s + ".") for s in srcs.split())
            if own or (lib and archive == lib):
                flash += d["flash"]
                ram += d["ram"]
        rows[name] = (flash, ram)
    return rows


def run(elf, fixture, *args, count=False):
    cmd = ["qemu-arm"]
    result = {}
    if count:
        tmp = Path(tempfile.mkdtemp(dir=ROOT / "tmp"))
        fifo = tmp / "q.fifo"
        os.mkfifo(fifo)
        cmd += ["-d", "in_asm,exec,nochain", "-D", str(fifo)]

        def reader():
            r = subprocess.run([sys.executable, str(HERE / "icount.py"), str(fifo)],
                               capture_output=True, text=True, check=True)
            result.update(json.loads(r.stdout))
        t = threading.Thread(target=reader)
        t.start()
    r = subprocess.run(cmd + [str(elf)] + [str(a) for a in args] + [str(fixture)],
                       capture_output=True, text=True, check=True)
    info = json.loads(r.stdout)
    if count:
        t.join()
        shutil.rmtree(tmp)
        info["instructions"] = result["instructions"]
    return info


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--opt", nargs="+", default=["-O2", "-Os"])
    ap.add_argument("--fixtures")
    ap.add_argument("--no-speed", action="store_true")
    a = ap.parse_args()

    (ROOT / "tmp").mkdir(exist_ok=True)
    fx = Path(a.fixtures) if a.fixtures else ROOT / "build/arm-bench-fixtures"
    if not a.fixtures:
        subprocess.run(["bash", str(ROOT / "test/fixtures/audio/gen.sh"), str(fx)], check=True,
                       stdout=subprocess.DEVNULL)

    elfs, tables = {}, {}
    for opt in a.opt:
        out = build(opt)
        elfs[opt] = out / "pcmdec.elf"
        tables[opt] = decoder_sizes(map_sizes(out / "pcmdec.map"))

    print("Code size (bytes; flash = text + rodata, RAM = data + bss)\n")
    print("| Decoder | " + " | ".join(f"flash {o} | RAM {o}" for o in a.opt) + " |")
    print("|---|" + "---:|---:|" * len(a.opt))
    totals = {o: [0, 0] for o in a.opt}
    for name in DECODERS:
        cells = []
        for o in a.opt:
            f, r = tables[o][name]
            totals[o][0] += f
            totals[o][1] += r
            cells += [str(f), str(r)]
        print(f"| {name} | " + " | ".join(cells) + " |")
    print("| **all** | " + " | ".join(f"{totals[o][0]} | {totals[o][1]}" for o in a.opt) + " |")

    print("\nMemory and speed (qemu-arm user mode; MHz = instructions x CPI "
          f"{CPI} / audio seconds: an estimate)\n")
    head = "| Fixture | Heap peak | Stack |"
    for o in a.opt:
        head += f" Minstr/s audio {o} | ~MHz {o} |"
    print(head)
    print("|---|---:|---:|" + "---:|---:|" * len(a.opt))
    for name, desc in FIXTURES:
        path = fx / name
        if not path.exists():
            continue
        main_elf = elfs[a.opt[0]]
        # Memory: decode all, then seek around, which is where buffers grow.
        info = run(main_elf, path, "-s", "1000", "-p", "2000", "-s", "100", "-p", "2000", "-s",
                   "0")
        row = f"| {desc} | {info['heap_peak']} | {info['stack']} |"
        for o in a.opt:
            if a.no_speed:
                row += " | |"
                continue
            base = run(elfs[o], path, "-p", "0", "-q", count=True)
            full = run(elfs[o], path, count=True)
            secs = full["decoded"] / full["rate"]
            mips = (full["instructions"] - base["instructions"]) / secs / 1e6
            row += f" {mips:.1f} | {mips * CPI:.0f} |"
        print(row)


if __name__ == "__main__":
    main()
