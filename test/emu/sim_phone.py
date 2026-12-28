# SPDX-License-Identifier: MIT
"""The phones of the sim_*_test.py: the SGOLD2 boards, and with --board s66 an SGOLD phone (--phone c75)."""
import argparse
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / 'third_party/siegsm/test/emu'), str(ROOT / 'tools/re')]
import gsmnet_pair  # noqa: E402
from gsmnet_pair import Phone, Failure, check, emu  # noqa: E402, F401
from stock_accessory import device_of  # noqa: E402

SGOLD2 = ('el71', 'e71', 's75', 's68', 'c81')


def options(doc, name):
    parser = argparse.ArgumentParser(description=doc)
    parser.add_argument('--board', required=True, choices=[*SGOLD2, 's66'])
    parser.add_argument('--phone', help='with --board s66: another SGOLD phone')
    parser.add_argument('--name', default=name)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--flash', type=Path)
    source.add_argument('--no-build', action='store_true')
    return parser


def parse(parser):
    """The arguments. An SGOLD phone without a fullflash is skipped."""
    args = parser.parse_args()
    if args.board == 's66':
        args.board = args.phone or 's66'
        if not args.flash and not os.environ.get('FW89_FULLFLASH_' + args.board.upper()):
            print(f'skipped: FW89_FULLFLASH_{args.board.upper()} not set')
            sys.exit(77)
    elif args.phone:
        parser.error('--phone is for --board s66')
    return args


def device(args):
    """emu.py's --device."""
    folder = ROOT / 'build/run' / f'{args.name}-{args.board}-device'
    folder.mkdir(parents=True, exist_ok=True)
    return device_of(args.board, folder)


def flash_for(board, name):
    """A disposable flash with the debug image, the S66's without the messages its dump may hold."""
    if board in SGOLD2:
        return gsmnet_pair.flash_for(board, name)
    from tools.sgold.full import package
    out = ROOT / 'build/run' / f'{name}-{board}-flash' / 'flash.bin'
    out.parent.mkdir(parents=True, exist_ok=True)
    out.unlink(missing_ok=True)
    package(board, Path(os.environ['FW89_FULLFLASH_' + board.upper()]).read_bytes(),
            (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes(), out)
    if board == 's66':
        from sgold_gsmnet_sms import empty_store
        empty_store(out)
    return out
