#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The firmware update of the SGOLD phones (doc/updates.md "SGOLD"): one .upd89 for all of them.

  update.py --image fw89-sgold-132x176.img --version V [--name FW89] [--description TEXT] -o OUT.upd89

The image's two windows lie at the same offsets on every flash layout and hold the same bytes, so
the file names every layout FW89 can write and has no part of any layout's apps area; the packages
come in a .pkg89. The gap between the windows, which holds the stock's data, is not in the file.
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import image_files  # noqa: E402
import upd89  # noqa: E402
from sgold import full  # noqa: E402


def layouts():
    """Every flash layout but the SK65's, whose second die FW89 has no driver for."""
    return [name for name in full.stock_volumes._boardgen().SGOLD_MAPS if name != 'sk65']


def parts(image):
    """(offset, bytes) of the image's windows; the gap must be erased bytes (validate_image)."""
    full.validate_image(image)
    return [(full.START, image[:full.BOOT_END - full.START]), (full.BODY, image[full.BODY - full.START:])]


def pack(out, image, version, name='FW89', description=''):
    return upd89.pack(out, name, version, description, [], parts(image), layouts())


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--image', type=Path, required=True)
    p.add_argument('--version', required=True)
    p.add_argument('--name', default='FW89')
    p.add_argument('--description', default='')
    p.add_argument('-o', '--out', type=Path, required=True)
    a = p.parse_args()
    try:
        image_files.check_outputs([a.out], [a.image])
        print(pack(a.out, a.image.read_bytes(), a.version, a.name, a.description), end='')
    except (upd89.UpdateError, ValueError, OSError) as exc:
        p.error(str(exc))


if __name__ == '__main__':
    main()
