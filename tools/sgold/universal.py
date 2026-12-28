#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make the web flasher's install files for every SGOLD phone from an FW89 image alone, or check a
phone's own backup against them (doc/sgold-install.md)."""
import argparse
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 're'))
import stock_volumes  # noqa: E402

if __package__:
    from .contract import START_NUMBER
    from .flasher import bootcore_hook
    from .full import BODY, BOOT_END, START, stock_map, validate_image, write_new
    from .layout_plan import APPS, SECTOR
else:
    from contract import START_NUMBER
    from flasher import bootcore_hook
    from full import BODY, BOOT_END, START, stock_map, validate_image, write_new
    from layout_plan import APPS, SECTOR

# In the file's name: on the other phones the user's files are there.
APPS_PHONES = 'S66-S65-SP65-CX65-CX70-M65-C65-C6V-C72-SL65'
# The other phones' file: Agave and FFmpeg, in the part of their apps area that no stock uses.
APPS_B_PHONES = 'C75-ME75-CF75-CX75-M75-SK65'
APPS_B = (0xE00000, 0x1200000)


def files(image, stem, apps=None, apps_b=None):
    """{name: (flash offset, bytes)} in the order of a first install: the Start comes last, so that a
    cut before it leaves the stock's start. It is the same in every build, so its name has its own
    number and not STEM. APPS: layout A's apps area. APPS_B: layouts B's file."""
    validate_image(image)
    if apps is not None and len(apps) != APPS[1] - APPS[0]:
        raise ValueError(f'the apps file is not {APPS[1] - APPS[0]:#x} bytes')
    if apps_b is not None and (not apps_b or len(apps_b) % SECTOR or len(apps_b) > APPS_B[1] - APPS_B[0]):
        raise ValueError(f'the apps file of layouts B is {len(apps_b):#x} bytes')
    body = image[BODY - START:]
    parts = [(f'{stem}_Firmware', BODY, body + b'\xff' * (-len(body) % SECTOR))]
    if apps is not None:
        parts.append((f'{stem}_Apps-only_{APPS_PHONES}', APPS[0], apps))
    if apps_b is not None:
        parts.append((f'{stem}_Agave-FFmpeg-only_{APPS_B_PHONES}', APPS_B[0], apps_b))
    parts.append((f'FW89_SGOLD_Start-{START_NUMBER}', START, image[:BOOT_END - START]))
    return {f'{name}_From_{at >> 16:04X}.bin': (at, data) for name, at, data in parts}


def check(base):
    """The layout of a backup, or ValueError if FW89 would overwrite something the phone needs or
    its bootcore wouldn't start FW89."""
    smap = stock_map(base)
    bootcore_hook(base)
    model = base[stock_volumes.MODEL_AT:stock_volumes.MODEL_AT + 8].split(b'\0')[0].decode('latin-1')
    board = stock_volumes._boardgen().sgold_board_of_model(model)
    layout = board and stock_volumes.map_name(board, smap)
    if not layout:
        raise ValueError(f'{model or "unknown model"}: FW89 does not know this flash layout')
    if struct.unpack_from('<I', base, START + 0x38)[0] != 0xA0080000:
        raise ValueError('no stock startup block')
    return model, layout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--image', type=Path, help='FW89 sgold-132x176 .img')
    parser.add_argument('--apps', type=Path, help="layout A's apps file (fw89.py flash --apps-out)")
    parser.add_argument('--apps-b', type=Path, help="layouts B's apps file (fw89.py flash --apps-b-out)")
    parser.add_argument('--out', type=Path, help='folder for the files')
    parser.add_argument('--stem', default='FW89_SGOLD', help='what the names of the firmware and the apps start with')
    parser.add_argument('--check', type=Path, nargs='+', metavar='BACKUP', default=[],
                        help='say whether the files can go on the phone of each full backup')
    args = parser.parse_args()
    if bool(args.image) != bool(args.out) or not (args.image or args.check):
        parser.error('give --image and --out, or --check')
    failed = False
    for path in args.check:
        try:
            model, layout = check(path.read_bytes())
            print(f'{path.name}: {model}, layout {layout}: OK' +
                  f', with the apps file of {APPS_PHONES if layout == "a" else APPS_B_PHONES}')
        except (ValueError, OSError) as exc:
            failed = True
            print(f'{path.name}: NO: {exc}')
    if args.image:
        try:
            made = files(args.image.read_bytes(), args.stem, args.apps and args.apps.read_bytes(),
                         args.apps_b and args.apps_b.read_bytes())
            args.out.mkdir(parents=True, exist_ok=True)
            for name, (at, data) in made.items():
                write_new(args.out / name, data)
                print(f'{name}: {len(data):#x} bytes at {at:#x}')
        except (ValueError, OSError) as exc:
            parser.error(str(exc))
    sys.exit(failed)


if __name__ == '__main__':
    main()
