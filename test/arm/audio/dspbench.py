#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""ARM instruction counts of audiod's resampler and EQ (T5.2), as bench.py does for the
decoders: dspbench.elf under qemu-arm user mode, guest instructions counted by icount.py, the
"none" run (signal generation and copying) subtracted from the resampler's, the resampler's
from the whole path's for the EQ (which runs at the output rate), per second of audio.

  dspbench.py [--build DIR] [--seconds S]

MHz = instructions x CPI 1.5 / seconds: an estimate, not a measurement on the phone.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
CPI = 1.5
CASES = [(8000, 1), (16000, 1), (22050, 1), (22050, 2), (32000, 2), (44100, 2), (48000, 2),
         (11025, 2), (37800, 2), (96000, 2)]


def count(elf, *args):
    tmp = Path(tempfile.mkdtemp(dir=ROOT / 'tmp'))
    fifo = tmp / 'q.fifo'
    os.mkfifo(fifo)
    result = {}

    def reader():
        r = subprocess.run([sys.executable, str(HERE / 'icount.py'), str(fifo)],
                           capture_output=True, text=True, check=True)
        result.update(json.loads(r.stdout))
    t = threading.Thread(target=reader)
    t.start()
    r = subprocess.run(['qemu-arm', '-d', 'in_asm,exec,nochain', '-D', str(fifo), str(elf)] +
                       [str(a) for a in args], capture_output=True, text=True, check=True)
    t.join()
    shutil.rmtree(tmp)
    info = json.loads(r.stdout)
    info['instructions'] = result['instructions']
    return info


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--build', default=str(ROOT / 'build/arm-dsp'))
    ap.add_argument('--seconds', type=float, default=1.0)
    a = ap.parse_args()
    build = Path(a.build)
    (ROOT / 'tmp').mkdir(exist_ok=True)
    subprocess.run(['cmake', '-S', str(HERE), '-B', str(build),
                    f'-DCMAKE_TOOLCHAIN_FILE={HERE / "arm926.cmake"}', '-DFW89_ARM_OPT=-O2'],
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run(['cmake', '--build', str(build), '--target', 'dspbench'], check=True,
                   stdout=subprocess.DEVNULL)
    elf = build / 'dspbench.elf'
    print('| Source | Output | Resampler Minstr/s | ~MHz | EQ (5 bands) + gain Minstr/s | ~MHz |')
    print('|---|---|---:|---:|---:|---:|')
    for rate, ch in CASES:
        base = count(elf, 'none', rate, ch, a.seconds)
        rs = count(elf, 'resample', rate, ch, a.seconds)
        both = count(elf, 'all', rate, ch, a.seconds)
        r_i = (rs['instructions'] - base['instructions']) / a.seconds / 1e6
        e_i = (both['instructions'] - rs['instructions']) / a.seconds / 1e6
        print(f'| {rate / 1000:g} kHz {"mono" if ch == 1 else "stereo"} | '
              f'{base["out_rate"] / 1000:g} kHz | {r_i:.1f} | {r_i * CPI:.0f} | {e_i:.1f} | '
              f'{e_i * CPI:.0f} |', flush=True)


if __name__ == '__main__':
    main()
