# SPDX-License-Identifier: MIT
"""What the stock tools in tools/re share: the phone a fullflash comes from and the per-dump
verdict of their --check (doc/stock-analysis.md)."""
import sys
from typing import NamedTuple

# The model tag beside the bootcore: at 0x210 beside BC65 or BC75 (0x870), at 0x3E000 beside BC85
# (0xC70).
MODEL_AT = {b'BC65': 0x210, b'BC75': 0x210, b'BC85': 0x3E000}
# The SGOLD2 stock's own model record, named by its vendor record (fw89img's modelRecord).
MODEL_RECORD, VENDOR_RECORD = 0x8FC70, 0x8FC80


def _name(raw):
    raw = raw.split(b'\0')[0]
    return raw.decode() if raw and raw.isascii() and raw.isalnum() else None


def identity(data):
    """(bootcore, model). A BC85 dump without its tag (doc/hw/board-e71.md fact 4) is named by
    the stock's model record, as fw89img does."""
    for bootcore, at in MODEL_AT.items():
        if data[0x870:0x874] == bootcore or data[0xC70:0xC74] == bootcore:
            model = _name(data[at:at + 8])
            if model is None and bootcore == b'BC85' and \
                    data[VENDOR_RECORD:VENDOR_RECORD + 16].split(b'\0')[0] in (b'SIEMENS',
                                                                             b'BENQ-SIEMENS'):
                model = _name(data[MODEL_RECORD:MODEL_RECORD + 16])
            return bootcore.decode(), model
    return None, None


class Verdict(NamedTuple):
    """What --check compared for one dump, what it could not, and the disagreements found."""
    checked: list
    unchecked: list
    problems: list


def report(path, verdict, required):
    """Print the --check lines of one dump to stderr. True when it fails: a disagreement, or a dump
    of a phone FW89 supports (required) where nothing was compared."""
    for p in verdict.problems:
        print('MISMATCH', p, file=sys.stderr)
    if verdict.checked:
        print(f'CHECKED {path}: {", ".join(verdict.checked)}', file=sys.stderr)
    for u in verdict.unchecked:
        print(f'UNCHECKED {path}: {u}', file=sys.stderr)
    empty = required and not verdict.checked
    if empty:
        print(f'FAIL {path}: a supported phone with nothing compared', file=sys.stderr)
    return bool(verdict.problems) or empty
