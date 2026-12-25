#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Copies NuttX's fs/fat to OUT and applies FW89's patches to it, as tools/fw89.py does.

  patched_fat.py NUTTX PATCHES OUT
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

HEADER = 'include/nuttx/fs/fat.h'


def main():
    nuttx, patches, out = (Path(a).resolve() for a in sys.argv[1:])
    shutil.rmtree(out, ignore_errors=True)
    shutil.copytree(nuttx / 'fs/fat', out / 'fs/fat')
    (out / HEADER).parent.mkdir(parents=True)
    shutil.copyfile(nuttx / HEADER, out / HEADER)
    env = {k: v for k, v in os.environ.items()
           if k not in ('GIT_DIR', 'GIT_WORK_TREE', 'GIT_INDEX_FILE')}
    env['GIT_CEILING_DIRECTORIES'] = str(out.parent)
    for patch in sorted(patches.glob('*.patch')):
        subprocess.run(['git', 'apply', '--include=fs/fat/*', f'--include={HEADER}', str(patch)],
                       cwd=out, env=env, check=True)


if __name__ == '__main__':
    main()
