#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build FFmpeg as a library package (D111) from a firmware build's FFmpeg objects.

  ffmpeg_package.py BUILD OUT_DIR

BUILD is a firmware build directory (build/sgold2-240x320-debug, build/sgold-132x176 ...).
OUT_DIR gets ffmpeg.elf, the code in apps flash, and ffmpeg-hot.elf, the benchmark's copy with
the objects the image itself runs from SDRAM (D83, the SDRAM_TEXT list of ld.script) in hot
code. Both export the functions services/video calls (services/video/src/ff.h). Also
ffbench.elf, the benchmark as a UI app for phones without a console (the S66).
"""
import argparse
import fnmatch
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LD_SCRIPT = ROOT / 'os/nuttx/boards/pmb887x/scripts/ld.script'
PACKAGE_C = ROOT / 'third_party/ffmpeg/package/package.c'
FFBENCH_C = ROOT / 'third_party/ffmpeg/package/ffbench.c'
FW89PKG = ROOT / 'tools/sdk/fw89pkg.py'


def hot_patterns():
    body = re.search(r'#define SDRAM_TEXT\(X\)((?:.*\\\n)*.*)', LD_SCRIPT.read_text()).group(1)
    return re.findall(r'X\(\*libfw89_ffmpeg\.a:([^)]+)\)', body)


def objects(build):
    found = sorted((build / 'cmake/third_party/ffmpeg').glob('CMakeFiles/fw89_ffmpeg.dir/**/*.obj'))
    if not found:
        raise SystemExit(f'ffmpeg_package: no FFmpeg objects under {build}/cmake/third_party/ffmpeg')
    return found


def to_hot(obj, where):
    """A copy of obj with every code section moved into the module's hot code."""
    names = subprocess.run(['arm-none-eabi-objdump', '-h', obj], check=True, capture_output=True,
                           text=True).stdout
    renames = [f'--rename-section={s}=.fw89.hot.{obj.stem}{s}'
               for s in re.findall(r'^\s*\d+\s+(\.text\S*)', names, re.M)]
    copy = where / f'hot-{obj.parent.name}-{obj.name}'
    subprocess.run(['arm-none-eabi-objcopy', *renames, obj, copy], check=True)
    return copy


def build(build_dir, out, name, hot, tmp):
    sdk = build_dir / 'sdk'
    pkg = tmp / f'{name}-package.o'
    subprocess.run([sys.executable, FW89PKG, 'cc', '--sdk', sdk, '-Wall', '-Werror',
                    f'-DFW89_FFMPEG_PACKAGE="{name}"', '-c', PACKAGE_C, '-o', pkg], check=True)
    objs = objects(build_dir)
    if hot:
        pats = hot_patterns()
        objs = [to_hot(o, tmp) if any(fnmatch.fnmatch(o.name, p) for p in pats) else o
                for o in objs]
    subprocess.run([sys.executable, FW89PKG, 'elf', '--sdk', sdk, '-o', out / f'{name}.elf', pkg,
                    *objs], check=True)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('build', type=Path)
    p.add_argument('out', type=Path)
    args = p.parse_args(argv)
    args.out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        build(args.build, args.out, 'ffmpeg', False, Path(tmp))
        build(args.build, args.out, 'ffmpeg-hot', True, Path(tmp))
        obj = Path(tmp) / 'ffbench.o'
        sdk = args.build / 'sdk'
        subprocess.run([sys.executable, FW89PKG, 'cc', '--sdk', sdk, '-Wall', '-Wextra', '-Werror',
                        '-c', FFBENCH_C, '-o', obj], check=True)
        subprocess.run([sys.executable, FW89PKG, 'elf', '--sdk', sdk, '-o',
                        args.out / 'ffbench.elf', obj], check=True)


if __name__ == '__main__':
    main()
