#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89 board generator: merges boards/<board>.toml with its bsp board and writes the C tables,
the NuttX defconfig fragment and flashmap.json (tools/boardgen/README.md).

  boardgen.py --board el71 --out build/el71/gen
  boardgen.py --board s75 --check
"""

import argparse
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import emit  # noqa: E402
import overlay  # noqa: E402
from bsp import BoardError  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BOARDS = ROOT / 'boards'
DEFAULT_BSP_DATA = ROOT / 'third_party' / 'bsp' / 'lib' / 'data'


def generate(board_name, out=None, boards=DEFAULT_BOARDS, bsp_data=DEFAULT_BSP_DATA):
    """Checks the board and, with OUT, writes its files there (unchanged files are left alone).
    Returns the Board."""
    board = overlay.load(board_name, boards, bsp_data)
    if out is not None:
        out = Path(out)
        out.mkdir(parents=True, exist_ok=True)
        for name, text in emit.outputs(board, ROOT).items():
            path = out / name
            if not path.exists() or path.read_text(encoding='utf-8') != text:
                # The four image builds of a board run boardgen at the same time (check.sh).
                tmp = path.with_name(f'{path.name}.{os.getpid()}.tmp')
                tmp.write_text(text, encoding='utf-8')
                tmp.replace(path)
    return board


def main(argv=None):
    parser = argparse.ArgumentParser(prog='boardgen', description=__doc__.split('\n\n')[0])
    parser.add_argument('--board', required=True, help='board name: boards/BOARD.toml')
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument('--out', type=Path, help='output directory, normally build/BOARD/gen')
    target.add_argument('--check', action='store_true', help='check the board, write nothing')
    parser.add_argument('--boards', type=Path, default=DEFAULT_BOARDS,
                        help='directory of the overlays (default: boards/)')
    parser.add_argument('--bsp-data', type=Path, default=DEFAULT_BSP_DATA,
                        help='the bsp\'s lib/data directory (default: the submodule\'s)')
    args = parser.parse_args(argv)
    try:
        board = generate(args.board, None if args.check else args.out, args.boards, args.bsp_data)
    except BoardError as error:
        print(f'boardgen: error: {error}', file=sys.stderr)
        return 1
    where = 'checked' if args.check else f'wrote {args.out}'
    print(f'boardgen: {board.name} (bsp {board.bsp_name}): {where}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
