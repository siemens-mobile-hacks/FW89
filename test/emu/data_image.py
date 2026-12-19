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


def install_default_packages(board, flash, flashmap):
    """Preinstalls the image's default packages (D131) into the apps area of the emulator flash
    FLASH, as `fw89.py flash` does, for the tests that build their flash with fw89img; FLASHMAP
    is the image's flashmap.json, whose folder holds the image."""
    sys.path.insert(0, str(ROOT / 'tools'))
    import json
    import fw89
    flash, flashmap = Path(flash), Path(flashmap)
    fmap = json.loads(flashmap.read_text())
    image = flashmap.parent.parent / f'fw89-{board}.img'
    whole = bytearray(flash.read_bytes())
    files = fw89.write_apps_image(fmap, image, str(flash.with_name(f'{flash.stem}-apps{{n}}.bin')),
                                  bytes(whole), fw89.default_packages(board, True))
    for start, data, path in files:
        at = start - fmap['flash']['base']
        whole[at:at + len(data)] = data
        Path(path).unlink(missing_ok=True)
    flash.write_bytes(bytes(whole))
