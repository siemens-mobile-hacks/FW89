#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The text and hex viewer (apps/viewer, D79) in the emulator, opened from Files: the debug image
and a 128 MiB FAT32 card with Text/ holding test/ui/viewer's samples (make.py) and big.log, a
6 MiB UTF-8 log made here, which the viewer opens, pages and jumps to the end of without
reading it whole.

test/emu/viewer.walk runs against test/emu/<board>/goldens/viewer-*.png. Its "@state TEXT" lines
want TEXT in "fw89 viewer state" (which also has the last layout's time on the phone's clock).

  test/emu/viewer_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build]
                          [--update-goldens]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
sys.path.insert(0, str(ROOT / 'test/ui/viewer'))
sys.path.insert(0, str(ROOT / 'test/host/apps'))
import documents  # noqa: E402
import files_test  # noqa: E402
import gen  # noqa: E402
import make  # noqa: E402
import uidemo  # noqa: E402

WALK = Path(__file__).resolve().parent / 'viewer.walk'
CARD_MIB = 128  # FAT32 with 1 KiB clusters needs 65525 of them
BIG_LINES = 60000
EDIT_FILE = b'abc\r\n' * 20000
STATE = r'viewer: [^\n]*\n'


def big_log():
    """About 6 MiB of numbered UTF-8 lines, some long enough to wrap."""
    words = 'Журнал событий: the viewer reads only the part on the screen'
    return ''.join(f'{i:06d} {words}{" and more" * (i % 7)}\n'
                   for i in range(1, BIG_LINES + 1)).encode('utf-8')


def make_card(out):
    size = CARD_MIB << 20
    with open(out, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    subprocess.run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '2', '-i', gen.VOLUME_ID,
                    '-n', gen.LABEL, '--offset', str(gen.PART_START), str(out),
                    str((size - gen.PART_START * gen.SECTOR) // 1024)],
                   check=True, stdout=subprocess.DEVNULL)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        top = Path(tmp) / 'Text'
        top.mkdir()
        for name, data in make.FILES.items():
            (top / name).write_bytes(data())
        (top / 'big.log').write_bytes(big_log())
        (top / 'stream.txt').write_bytes(EDIT_FILE)
        (top / 'welcome.pdf').write_bytes(documents.pdf(graphics=True))
        with zipfile.ZipFile(top / 'work.zip', 'w', zipfile.ZIP_DEFLATED) as z:
            z.writestr('docs/notes.txt', b'Hello from FW89')
        for p in [top, *top.rglob('*')]:
            os.utime(p, (files_test.DATE, files_test.DATE))
        files_test.mtools(['mcopy', '-s', '-m', '-i', gen.part_spec(out), str(top), '::'])


class Run(files_test.Run):
    WALK = WALK

    def action(self, where, op, arg):
        if op in ('pdfviewer', 'archives'):
            for _ in range(30):
                out = self.cmd(f'{op} state', rf'{op}: [^\n]*\n', 30) or ''
                if f'{op}: busy' not in out:
                    return arg in out or self.fail(where, f'{out!r} lacks {arg!r}')
            return self.fail(where, 'document still loading')
        if op == 'edit':
            data = EDIT_FILE
            if arg == 'saved':
                # The first 192 lines occupy 768 bytes in the editor with LF line endings.
                data = data[:960] + b'a' + data[960:]
            got = self.cmd('card sum /card/Text/stream.txt', r'card: (sum|FAIL)[^\n]*\n') or ''
            want = f'card: sum {len(data)} {zlib.crc32(data):08X} us '
            return want in got or self.fail(where, f'stream.txt: {got}, want {want}')
        if op == 'phone-copy':
            data = b'Hello from FW89'
            got = self.tree('/data/documents/work.zip.out1')
            want = {'docs/notes.txt': (len(data), f'{zlib.crc32(data):08X}')}
            return got == want or self.fail(where, f'extracted on phone: {got}, want {want}')
        if op == 'wait':
            return super().action(where, op, arg)
        if op == 'state':
            out = self.cmd('viewer state', STATE, 30) or ''
            m = re.search(STATE, out)
            got = m.group(0).strip() if m else '(none)'
            print(f'viewer_test: {got}', flush=True)
            return arg in got or self.fail(where, f'"{got}" lacks "{arg}"')
        if op == 'heap':
            out = self.cmd('heap', r'fw89: heap [^\n]*\n', 20) or ''
            m = re.search(r'fw89: heap ([^\n]*)', out)
            print(f'viewer_test: heap {m.group(1) if m else "?"}', flush=True)
            return True
        return self.fail(where, f'unknown action @{op}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: viewer-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    a = p.parse_args()
    name = a.name or f'viewer-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'viewer_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    work = out / f'{name}-test'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board,
                    '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    flash = work / 'flash.bin'
    # The walk extracts into the phone's documents folder, the first of /data's listed folders
    # (FW89's own java, logs and telephony are listed too until D113).
    data = work / 'data'
    (data / 'documents').mkdir(parents=True)
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--data-dir', data, '--out', flash])
    card = work / 'card.img'
    make_card(card)
    run = Run(a, name, {})
    try:
        if not files_test.start(name, a.board, flash, card):
            run.failures.append('no "fw89_main: ui" at boot')
        else:
            run.walk()
    finally:
        uidemo.emu_ok('stop', name)
    if not run.failures:
        files_test.card_files(run.rundir / 'sdcard.img', work / 'after')
        packed = work / 'after/Text/welcome.pdf.zip'
        if not zipfile.is_zipfile(packed):
            run.failures.append('no valid ZIP on card')
        else:
            with zipfile.ZipFile(packed) as z:
                if z.read('welcome.pdf') != documents.pdf(graphics=True):
                    run.failures.append('wrong ZIP contents')
        extracted = work / 'after/Text/work.zip.out1/docs/notes.txt'
        if not extracted.is_file() or extracted.read_bytes() != b'Hello from FW89':
            run.failures.append('wrong extracted file on card')
    (run.rundir / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    for f in run.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: viewer-test')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
