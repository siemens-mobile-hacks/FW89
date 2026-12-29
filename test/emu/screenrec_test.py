#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise screen recording, both switcher gestures and native playback."""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import files_test
import uidemo
from files_test import ROOT


class Run(files_test.Run):
    WALK = Path(__file__).with_name('screenrec.walk')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=['el71', 's75', 'c81'], required=True)
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    p.set_defaults(update_goldens=False)
    a = p.parse_args()
    name = a.name or f'{ROOT.name}-screenrec-{a.board}'
    base = os.environ[f'FW89_FULLFLASH_{a.board.upper()}']
    work = ROOT / f'build/{a.board}/screenrec-test'
    work.mkdir(parents=True, exist_ok=True)
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board])
    flash, card = work / 'flash.bin', work / 'card.img'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board,
                '--base', Path(base).resolve(), '--out', flash])
    files_test.TREE = [('note.txt', 'dat', 100)]
    files_test.make_card(card)
    run = Run(a, name, {})
    try:
        if not files_test.start(name, a.board, flash, card):
            sys.exit('FAIL screenrec: boot')
        run.walk()
        log = run.phone.log.read_text(errors='replace')
        if not re.search(r'screenrec: paused.*screenrec: resumed.*screenrec: stop .*? '
                         r'[1-9]\d* ms [1-9]\d* pictures error 0', log, re.S):
            run.fail('screenrec', 'missing pause, resume or successful save')
    finally:
        uidemo.emu_ok('stop', name)
    if not run.failures:
        clip = work / 'clip.mp4'
        files_test.mtools(['mcopy', '-o', '-i', files_test.gen.part_spec(run.rundir / 'sdcard.img'),
                           '::/Videos/Screen recordings/SCR_0001.mp4', str(clip)])
        subprocess.run(['ffmpeg', '-v', 'error', '-xerror', '-i', clip, '-f', 'null', '-'], check=True)
    for failure in run.failures:
        print(f'FAIL {a.board}: {failure}')
    if not run.failures:
        print(f'PASS {a.board}: screenrec')
    shutil.rmtree(work, ignore_errors=True)
    return bool(run.failures)


if __name__ == '__main__':
    sys.exit(main())
