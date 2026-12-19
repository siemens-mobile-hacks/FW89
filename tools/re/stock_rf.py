#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The RF transceiver a stock firmware is built for, read from a fullflash (raw, read only, facts
only: doc/hw/gsm-l1-rf-bright6pla.md facts 3-4).

    tools/re/stock_rf.py FULLFLASH...   one JSON object per file

Finds the AFC's transceiver-to-output map (bytes 01 01 02 02 before "afc_loca...") and the
output installers after it: a build whose output 2 is installed drives the Bright 6PLA, one whose
output 1 is the HD155153NP (the S68's HD155165BP too). Older stocks without the table give null.
The stock links one driver per build, so this names the build's chip, not the phone's: FW89
decides from the calibration (D128).
"""
import json
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stock_identity import identity  # noqa: E402

MAP = re.compile(rb'\x01\x01\x02\x02\x45\x86afc_loca')
EEFULL_AFC_MODEL = struct.pack('<I', 0x153F)  # the id the installers follow
CHIPS = {1: 'hd155153np', 2: 'bright6pla'}


def transceiver(data):
    outputs = set()
    for m in MAP.finditer(data):
        at = data.find(EEFULL_AFC_MODEL, m.start(), m.start() + 0x60)
        if at < 0:
            continue
        for k in range(2):
            _, fn = struct.unpack_from('<II', data, at + 4 + 8 * k)
            if fn:
                outputs.add(k + 1)
    if len(outputs) != 1:
        return None
    return CHIPS[outputs.pop()]


def main():
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    for name in sys.argv[1:]:
        data = Path(name).read_bytes()
        print(json.dumps({'file': name, 'model': identity(data)[1], 'transceiver': transceiver(data)}))
    return 0


if __name__ == '__main__':
    sys.exit(main())
