#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Assemble the eight-band analysis kernel and pack the bundled libsbc tables."""

import math
import re
import struct
import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def taps():
    # Use the same rounded Q13 prototype as the reference. Each row in
    # libsbc has five duplicated taps for its circular history.
    src = (ROOT / 'third_party/libsbc/src/sbc.c').read_text()
    src = src.split('window[2][8][5*2] = {', 1)[1].split('};', 1)[0]
    rows = []
    for row in re.findall(r'\{([^{}]+)\}', src):
        values = [int(s) for s in re.findall(r'-?\d+', row)]
        assert len(values) == 10 and values[:5] == values[5:]
        rows.append(values[:5])
    assert len(rows) == 16
    # Fold symmetric terms before the cosine transform. The odd half
    # starts eight samples earlier and uses differences for rows 4..6.
    offsets = [79, 71, 78, 72, 77, 73, 76, 74, 70, 64, 69, 65, 68, 66, 75, 75]
    weights = []
    for i, row in enumerate([0, 8, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15, 1]):
        weights.extend(-v if i in (9, 11, 13) else v for v in rows[row])
    matrix = [round(8192 * math.cos((i + .5) * (k - 4) * math.pi / 8))
              for i in range(8) for k in (0, 1, 2, 3, 9, 10, 11, 4)]
    return offsets + weights + [0] * 5 + matrix


def main():
    sys.path.insert(0, str(ROOT / 'dsp/tools'))
    import dspasm
    import dspstream

    parser = argparse.ArgumentParser()
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--container', type=Path)
    args = parser.parse_args()
    try:
        records, names, _ = dspasm.assemble(Path(__file__).with_name('analysis.asm'))
    except dspasm.AsmError as error:
        print(error, file=sys.stderr)
        return 77 if args.check and 'not found' in str(error) else 1
    records.append(dspstream.Record(1, names['OFFSET'], [v & 65535 for v in taps()]))
    symbols = {k: names[k] for k in ('CODE', 'analysis_end', 'SHARED', 'OFFSET', 'Y', 'HISTORY', 'INPUT')}
    text = dspstream.header('fw89_dsp_sbc', records, symbols)
    target = ROOT / 'platform/dsp/dsp_sbc_code.h'
    if args.check:
        if target.read_text() != text:
            sys.exit('SBC DSP code differs, run dsp/sbc/gen.py')
    else:
        target.write_text(text)
    if args.container:
        boot, _, _ = dspasm.assemble(Path(__file__).with_name('test.asm'))
        with args.container.open('wb') as f:
            for record in boot + records:
                f.write(struct.pack(f'<3H{len(record.words)}H', record.kind, record.address,
                                    len(record.words), *record.words))


if __name__ == '__main__':
    sys.exit(main())
