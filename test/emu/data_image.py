# SPDX-License-Identifier: MIT
"""The empty /data a test's flash carries, so that its first boot mounts instead of spending
minutes formatting the data region (tools/fw89.py empty_data_image, built once by check.sh's
emu_prepare). Tests about the format, a first boot or the erase keep the region erased."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def args(board, flashmap):
    """fw89img build-flash's --data-image for BOARD's image with FLASHMAP (its flashmap.json)."""
    sys.path.insert(0, str(ROOT / 'tools'))
    import fw89
    return fw89.empty_data_args(board, Path(flashmap))
