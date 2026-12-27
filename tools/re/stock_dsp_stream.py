#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The DSP patch streams an SGOLD stock carries (doc/hw/sgold-s66-dsp.md, "The streams of the stocks").

    tools/re/stock_dsp_stream.py [--check] FULLFLASH...

Prints model, address, bytes and SHA-256 of each stream, found by its form. --check fails for a dump
without the stream FW89 loads on its model (tools/boardgen/r65_stock.py R65_DSP_STREAM); an older
version of a stock may well have another. Read only; prints nothing of the stream itself."""
import argparse
import hashlib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools' / d) for d in ('re', 'boardgen', '')]
import dsp_bundle  # noqa: E402
import stock_volumes  # noqa: E402
from r65_stock import R65_DSP_STREAM  # noqa: E402

SMALLEST = 0x1000  # a chain of a few records is a chance find


def streams(data):
    """[(flash offset, stream)] of every chain of boot records in DATA."""
    found, at = [], data.find(dsp_bundle.SIGNATURE)
    while at >= 0:
        stream = dsp_bundle.chain(data, at) if at % 2 == 0 else None
        if stream and len(stream) >= SMALLEST:
            found.append((at, stream))
        at = data.find(dsp_bundle.SIGNATURE, at + 1)
    return found


def report(data):
    """(lines, problem or None) for one fullflash."""
    at = stock_volumes.MODEL_AT
    model = data[at:at + 8].split(b'\0')[0].decode('latin-1')
    found = [(a, len(s), hashlib.sha256(s).hexdigest()) for a, s in streams(data)]
    lines = [f'{model} {dsp_bundle.BASE + a:08X} {n} bytes {sha}' for a, n, sha in found]
    want = R65_DSP_STREAM.get(model.lower())
    if want is None:
        return lines, f'{model or "unknown model"}: no SGOLD board'
    if want not in [sha for _, _, sha in found]:
        return lines, f"{model}: FW89's stream for it, {want[:12]}, is not in this version"
    return lines, None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('fullflash', nargs='+', type=Path)
    a = ap.parse_args()
    failed = False
    for path in a.fullflash:
        lines, problem = report(path.read_bytes())
        print(*lines, sep='\n')
        if a.check:
            print(problem or 'OK')
            failed |= problem is not None
    return failed


if __name__ == '__main__':
    sys.exit(main())
