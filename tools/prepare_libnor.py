# SPDX-License-Identifier: MIT
"""Prepare the pinned NOR command drivers in the image's generated include directory."""

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def prepare(gen):
    out = gen / 'libnor'
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as temp:
        src = Path(temp)
        for name in ('nor.h', 'nor-driver.h', 'nor.c', 'nor-intel.c', 'nor-amd.c',
                     'nor-sync.h', 'nor-sync.c'):
            shutil.copyfile(ROOT / 'third_party/libnor/src' / name, src / name)
        subprocess.run(['patch', '-s', '--batch', '--fuzz=0', '-p1', '-i',
                        ROOT / 'hal/src/cfi/libnor.patch'], cwd=src, check=True)
        for source in src.iterdir():
            dest = out / source.name
            if not dest.exists() or source.read_bytes() != dest.read_bytes():
                source.replace(dest)


if __name__ == '__main__':
    prepare(Path(sys.argv[1]))
