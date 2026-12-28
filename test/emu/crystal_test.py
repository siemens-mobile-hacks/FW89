#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The tuning of the 26 MHz crystal with GSM switched off (doc/hw/bluetooth.md, "Radio clock").

The phone boots with GSM off in its settings. The AFC output must be on (AFCVAL bit 15) at the value
powerd worked out from the phone's calibration, before layer 1 ever ran. Then layer 1 starts
("fw89 radio on") and has to come to nearly the same value on its own.

  test/emu/crystal_test.py --board el71|s75|s68|c81 [--name N]
"""
import argparse
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import EMU, ROOT, emu_ok, run  # noqa: E402

AFC = 0xF6300000
NEAR = 64  # steps of the value: a tenth of a degree or so between the two readings


def gsm_off():
    """The settings file of services/telephony with "radio" off (lib/settings' format)."""
    body = b'FWST' + struct.pack('<BBHHH', 1, 0, 1, 1, 0) + struct.pack('<HBBHB', 1, 2, 0, 1, 0)
    return body + struct.pack('<I', zlib.crc32(body))


def afcval(name):
    out = subprocess.run([*EMU, 'mon', name, 'xp', '/1wx', f'0x{AFC + 0x10:x}'], cwd=ROOT,
                         capture_output=True, text=True, check=True).stdout
    return int(re.search(r': (0x[0-9a-f]+)', out)[1], 16)


def check(name, board, folder):
    data = folder / 'data/fw89var/settings'
    data.mkdir(parents=True)
    (data / 'telephony').write_bytes(gsm_off())
    flash = folder / 'flash.bin'
    run([sys.executable, 'tools/fw89.py', 'flash', '--board', board, '--debug', '--data-dir',
         folder / 'data', '--out', flash])
    run([*EMU, 'start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial'])
    log = ROOT / 'build/run' / name / 'serial.log'
    if not emu_ok('wait', name, '--serial', 'telephony: l1 start 0, radio off', '--timeout', 90):
        return 'the phone did not start with GSM off'
    if not emu_ok('wait', name, '--serial', r'powerd: crystal afc=[0-9a-f]+', '--timeout', 60):
        return 'powerd did not tune the crystal'
    said = re.search(r'powerd: crystal afc=([0-9a-f]+) temperature=\S+ calibration=(\d+)',
                     log.read_text(errors='replace'))
    off = afcval(name)
    print(f'gsm off: AFCVAL {off:04x}, powerd {said[1]}, calibration {said[2]}', flush=True)
    if said[2] != '0':
        return 'the calibration was not read'
    if not off & 0x8000 or abs((off & 0x7FFF) - int(said[1], 16)) > NEAR:
        return 'the output is not driven at the value'
    if not emu_ok('serial', name, '--send', 'fw89 radio on\\n', '--expect', 'radio: on 0',
                  '--timeout', 30):
        return 'the radio did not start'
    on = afcval(name)
    print(f'gsm on:  AFCVAL {on:04x}', flush=True)
    if not on & 0x8000 or abs(on - off) > NEAR * 8:
        return "layer 1's value is another one"
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    ap.add_argument('--name')
    a = ap.parse_args()
    name = a.name or f'crystal-{a.board}'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as folder:
        try:
            failed = check(name, a.board, Path(folder))
        finally:
            emu_ok('stop', name)
    print(f'FAIL {failed}' if failed else 'PASS crystal tuned with GSM off')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
