#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Where an SGOLD stock keeps the 0602 synth's MIDI bank (facts only: doc/hw/sgold-s66-dsp.md
"Stock MIDI").

    tools/re/stock_midi_sgold.py FULLFLASH|DIR...           one JSON object per dump
    tools/re/stock_midi_sgold.py --check [FULLFLASH|DIR...]  also compare with FW89's bundle

The bank has two parts. The instrument table (only the ARM reads it) starts with program 0's
index words 0600 0607 060E 0615; its 0x600 index words point at 7-word zones, and it ends with
the zone after the largest index word. The waves (downloaded to the DSP at each start) start
with 0044 0000 020C 003F and are 0x1575 words long (S66 A0ABA394 sets that count). The SGOLD2
stocks' waves start the same way but are another bank (doc/hw/dsp-midi.md): they are reported as
such and not checked.

Without paths, the dumps are those in $FW89_SGOLD_DUMPS (os.pathsep-separated directories),
else /workspace/fullflashes/clean-fullflashes and /workspace/fullflashes-untracked, searched
recursively for .bin files; identical files are read once. --check fails when an SGOLD bank found
doesn't hash to tools/sgold/audio.py's midi_table and midi_waves, when the S66 v34 control holds
it elsewhere than those parts' offsets, or when no dump has it.
"""
import argparse
import hashlib
import json
import mmap
import os
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from sgold import audio  # noqa: E402

FLASH_BASE = 0xA0000000
INDEX_WORDS = 0x600
ZONE_WORDS = 7
WAVE_WORDS = 0x1575
TABLE_SIG = struct.pack('<4H', 0x600, 0x607, 0x60E, 0x615)
WAVE_SIG = struct.pack('<4H', 0x0044, 0x0000, 0x020C, 0x003F)
SIZES = {32 << 20, 64 << 20, 96 << 20, 128 << 20}
DEFAULT_DIRS = ['/workspace/fullflashes/clean-fullflashes', '/workspace/fullflashes-untracked']


def parts():
    return {name: (start, end, sha) for name, start, end, sha in audio.PARTS
            if name.startswith('midi_')}


def find_all(data, sig):
    at = data.find(sig)
    while at >= 0:
        yield at
        at = data.find(sig, at + 1)


def tables(data):
    for at in find_all(data, TABLE_SIG):
        if at % 2:
            continue
        index = struct.unpack_from(f'<{INDEX_WORDS}H', data, at)
        top = max(index)
        if top < INDEX_WORDS or at + (top + ZONE_WORDS) * 2 > len(data):
            continue
        words = top + ZONE_WORDS
        yield at, words, hashlib.sha256(data[at:at + words * 2]).hexdigest()


def waves(data):
    for at in find_all(data, WAVE_SIG):
        if at % 2 == 0 and at + WAVE_WORDS * 2 <= len(data):
            yield at, hashlib.sha256(data[at:at + WAVE_WORDS * 2]).hexdigest()


def scan(path):
    with open(path, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
        want = parts()
        table_sha, wave_sha = want['midi_table'][2], want['midi_waves'][2]
        t = [{'at': f'{FLASH_BASE + at:08X}', 'words': w, 'sgold': sha == table_sha, 'sha256': sha}
             for at, w, sha in tables(data)]
        w = [{'at': f'{FLASH_BASE + at:08X}', 'sgold': sha == wave_sha, 'sha256': sha}
             for at, sha in waves(data)]
        control = data[want['midi_table'][0]:want['midi_table'][1]]
        is_control = hashlib.sha256(data[0x11A8886:0x11AAC6E]).hexdigest() == dict(
            (n, s) for n, _, _, s in audio.PARTS)['stream']
    return {'file': str(path), 'tables': t, 'waves': w, 'control': is_control,
            'control_table': hashlib.sha256(control).hexdigest() == table_sha}


def dumps(paths):
    if not paths:
        env = os.environ.get('FW89_SGOLD_DUMPS', '')
        paths = [p for p in env.split(os.pathsep) if p] or DEFAULT_DIRS
    seen = set()
    for p in map(Path, paths):
        files = sorted(p.rglob('*.bin')) if p.is_dir() else [p]
        for f in files:
            try:
                st = f.stat()
            except OSError:
                continue
            if st.st_size not in SIZES:
                continue
            with open(f, 'rb') as h:
                key = (st.st_size, hashlib.sha1(h.read(1 << 20)).hexdigest(),
                       hashlib.sha1(h.read()).hexdigest())
            if key in seen:
                continue
            seen.add(key)
            yield f


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--check', action='store_true')
    ap.add_argument('paths', nargs='*')
    args = ap.parse_args()
    if not args.check and not args.paths:
        ap.error('give dumps or --check')
    failures, with_bank, total = [], 0, 0
    for f in dumps(args.paths):
        r = scan(f)
        total += 1
        print(json.dumps(r))
        sgold_t = [t for t in r['tables'] if t['words'] * 2 == parts()['midi_table'][1] -
                   parts()['midi_table'][0] or t['sgold']]
        sgold_w = [w for w in r['waves'] if w['sgold']]
        if sgold_t or sgold_w:
            with_bank += 1
        for t in r['tables']:
            if not t['sgold']:
                failures.append(f'{f}: an SGOLD-style table at {t["at"]} hashes {t["sha256"]}')
        if sgold_t and not sgold_w:
            failures.append(f'{f}: the SGOLD table without its waves')
        if r['control'] and not r['control_table']:
            failures.append(f'{f}: the S66 v34 control without the table at the bundled offset')
    if args.check:
        if not with_bank:
            failures.append('no dump holds the SGOLD bank')
        for line in failures:
            print('FAIL', line, file=sys.stderr)
        print(f'{"FAIL" if failures else "PASS"}: {with_bank} of {total} distinct dumps hold the '
              f'SGOLD MIDI bank; every one is the bundled bank' if not failures else
              f'FAIL: {len(failures)} problems in {total} dumps')
        return 1 if failures else 0
    return 0


if __name__ == '__main__':
    sys.exit(main())
