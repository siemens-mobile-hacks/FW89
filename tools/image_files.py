# SPDX-License-Identifier: MIT
"""What the commands that write images share: the check of their output files, and the list of the
packages a build made."""
import os
from pathlib import Path

DUMPS = ('FW89_FULLFLASH_', 'FW89_EMU_FULLFLASH_', 'FW89_AUDIO_')
PACKAGE_LIST = 'packages.txt'


def check_outputs(outputs, inputs):
    """ValueError when one of OUTPUTS is one of INPUTS, under any name, or lies in an input
    directory. The dumps the environment names (DUMPS) are always inputs. To be called before
    anything is written."""
    inputs = [Path(p) for p in inputs if p]
    inputs += [Path(v) for k, v in os.environ.items() if v and k.startswith(DUMPS)]
    for out in (Path(p) for p in outputs if p):
        for path in inputs:
            same = out.resolve() == path.resolve() or \
                (out.exists() and path.exists() and out.samefile(path))
            if same or (path.is_dir() and out.resolve().is_relative_to(path.resolve())):
                raise ValueError(f'refusing to overwrite input {path} (output {out})')


def default_packages(directory):
    """The packages of an image's build (OUT/packages): those its build lists in PACKAGE_LIST,
    not what an earlier one left beside them."""
    directory = Path(directory)
    try:
        names = (directory / PACKAGE_LIST).read_text().split()
    except FileNotFoundError:
        raise ValueError(f'{directory}: no {PACKAGE_LIST}, the image was never built or by an '
                         'older FW89: build it again (tools/fw89.py build)') from None
    # A library before the packages that are named after it: ffmpeg-extra links to ffmpeg.
    files = [directory / n for n in sorted(names, key=lambda n: Path(n).stem)]
    if missing := [p.name for p in files if not p.is_file()]:
        raise ValueError(f'{directory}: {", ".join(missing)} missing, build the image again '
                         '(tools/fw89.py build)')
    return files
