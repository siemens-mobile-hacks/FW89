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


def settled_args(board, flashmap, out):
    """As args(), but not FW89's first start: with a settings file (all defaults), so that the time zone
    of the base fullflash isn't taken over (doc/hw/alarm-stock.md). OUT is the image to write."""
    sys.path.insert(0, str(ROOT / 'tools'))
    import json
    import struct
    import tempfile
    import zlib
    import fw89
    flash = json.loads(Path(flashmap).read_text())['flash']
    size = next(r for r in flash['region'] if r['kind'] == 'data')['size']
    with tempfile.TemporaryDirectory(dir=Path(out).parent) as d:
        system = Path(d) / 'fw89var/settings/system'
        system.parent.mkdir(parents=True)
        header = b'FWST' + struct.pack('<BBHHH', 1, 0, 1, 0, 0)  # lib/settings/src/settings.c
        system.write_bytes(header + struct.pack('<I', zlib.crc32(header)))
        fw89.write_data_image(Path(out), flash['block'], size // flash['block'],
                              fw89.DATA_LAYOUT[board], Path(d))
    return ['--data-image', str(out)]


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
