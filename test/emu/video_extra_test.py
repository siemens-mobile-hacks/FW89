#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FFmpeg's second package, ffmpeg-extra (doc/video.md "Two packages"), in the emulator's image.

  missing:   H.264 with AAC plays, H.264 with AC-3 plays without sound, HEVC doesn't open (-ELIBACC).
  old:       an ffmpeg-extra for another build of ffmpeg isn't installed, and HEVC still doesn't open.
  there:     installed while the phone runs, HEVC and the AC-3 sound play.
  removed:   uninstalled while its video plays, which closes that; HEVC doesn't open, H.264 plays.
  other:     (SGOLD2) after an update of ffmpeg alone HEVC says so (-ELIBBAD) and H.264 plays; with the
             ffmpeg-extra of that build HEVC plays again. The other build is this one with another name.

The SGOLD phones come without the package; a running one lacks the memory to install ffmpeg itself. The
S66's apps area has no room for it beside every default package, so Agave is left out here.
Screens and the serial log: build/check/video-extra-<board>/.

  test/emu/video_extra_test.py --board el71|s75|s66 [--name NAME] [--no-build]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
GEN = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176', 's66': 'sgold'}
ANSI = re.compile(r'\x1b\[[0-9;]*m')
BAD = re.compile(r'assert|unclaimed|PANIC|up_assert|wdt: .*(missed|late|ran out)')
STATE = r'video: (\S+) (\w+) pos \d+ .* err (-?\d+) decoded (\d+) sound (\d)'
MISSING, OLD = -79, -80
BUILD = re.compile(rb'fw89_ffmpeg_build_[0-9a-f]{12}')


def other_build(package, out):
    """PACKAGE as if made with other FFmpeg sources."""
    count = 0
    with zipfile.ZipFile(package) as old, zipfile.ZipFile(out, 'w') as new:
        for info in old.infolist():
            data, n = BUILD.subn(b'fw89_ffmpeg_build_000000000000', old.read(info))
            count += n
            new.writestr(info, data)
    assert count, f'{package}: no build name'


def clip(out, size, codec, sound):
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i', f'testsrc2=size={size}:rate=8:duration=20',
                    '-f', 'lavfi', '-i', 'sine=frequency=440:duration=20:sample_rate=32000', '-c:v', *codec,
                    '-pix_fmt', 'yuv420p', '-g', '16', '-c:a', *sound, '-ac', '1', out], check=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=tuple(GEN))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    board, name = a.board, a.name or f'video-extra-{a.board}'
    sgold = board == 's66'
    if sgold and not os.environ.get('FW89_FULLFLASH_S66'):
        print('skipped: FW89_FULLFLASH_S66 not set')
        sys.exit(77)
    out = ROOT / 'build/check' / f'video-extra-{board}'
    out.mkdir(parents=True, exist_ok=True)
    log_path = ROOT / 'build/run' / name / 'serial.log'
    failures = []

    def run(cmd):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT).returncode == 0

    def emu(*args):
        return run([PY, 'tools/emu/emu.py', *args])

    def text(start=0):
        return ANSI.sub('', log_path.read_bytes()[start:].decode('utf-8', 'replace'))

    def wait(regex, start, timeout=10):
        end = PhoneDeadline(name, timeout)
        while not end.expired():
            if m := re.search(regex, text(start)):
                return m
            time.sleep(0.2)
        return None

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} extra: {what}', flush=True)
        if not ok:
            failures.append(what)

    def send(line, expect=None, timeout=20):
        start = log_path.stat().st_size
        emu('serial', name, '--send', f'fw89 {line}' + r'\n', '--timeout', '3')
        return wait(expect, start, timeout) if expect else None

    def term(line, expect, timeout=240):
        found = send(f'terminal type {line}', rf'terminal\| {re.escape(expect)}[^\n]*', timeout)
        print(f'  {found[0] if found else "no answer"}', flush=True)
        return bool(found)

    def play(file, err, sound, what, shot=None):
        """Opens FILE: it must fail with ERR or, ERR 0, decode pictures with SOUND."""
        send(f'video open /data/v/{file}')
        phone_sleep(name, 1)
        if shot:
            emu('shot', name, out / f'{shot}.png')
        got = None
        end = PhoneDeadline(name, 30)
        while not end.expired():
            m = send('video state', STATE, 5)
            got = m and (m[2], int(m[3]), int(m[4]), int(m[5]))
            if got and m[1] == file and (got[1] or got[2] > 8):
                break
            phone_sleep(name, 1)
        ok = got and (got[1] == err if err else not got[1] and got[2] > 8 and got[3] == sound)
        check(ok, f'{what}: {file} ({got})')

    if not a.no_build and not run([PY, 'tools/fw89.py', 'build', '--board', GEN[board] if sgold else board]):
        sys.exit(f'FAIL {board}: video-extra: the build failed')
    build = ROOT / f'build/{GEN[board]}'
    tmp = Path(tempfile.mkdtemp(prefix='video-extra-', dir=ROOT / 'tmp'))
    data = tmp / 'data'
    (data / 'v').mkdir(parents=True)
    (data / 'pkg').mkdir()
    shutil.copy(build / 'packages/ffmpeg-extra.pkg89', data / 'pkg/extra.pkg89')
    other_build(build / 'packages/ffmpeg-extra.pkg89', data / 'pkg/old.pkg89')
    if not sgold:
        other_build(build / 'packages/ffmpeg.pkg89', data / 'pkg/other.pkg89')
    h264 = ('libx264', '-profile:v', 'baseline', '-b:v', '40k')
    clip(data / 'v/h264.mp4', '128x96', h264, ('aac', '-b:a', '32k'))
    clip(data / 'v/ac3.mkv', '128x96', h264, ('ac3', '-b:a', '64k'))
    clip(data / 'v/hevc.mp4', '128x96', ('libx265', '-x265-params', 'log-level=none', '-b:v', '40k'),
         ('aac', '-b:a', '32k'))
    flash = tmp / 'flash.bin'
    log_path.unlink(missing_ok=True)
    try:
        if sgold:
            sys.path[:0] = [str(ROOT / 'test/emu'), str(ROOT)]
            from sgold_audio import with_files
            from tools import fw89
            from tools.sgold.full import package
            image = build / 'fw89-sgold.img'
            package('s66', bytes(with_files(tmp, Path(os.environ['FW89_FULLFLASH_S66']).read_bytes(), data)),
                    image.read_bytes(), flash)
            fw89.write_sgold_apps(image, flash, None, [p for p in fw89.default_packages('sgold')
                                                       if Path(p).stem != 'agave'])
        elif not run([PY, 'tools/fw89.py', 'flash', '--board', board, '--data-dir', data,
                      '--no-samples', '--out', flash]):
            sys.exit(f'FAIL {board}: video-extra: the flash failed')
        emu('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial', '--rw', '--sim', 'none')
        try:
            check(bool(wait('input: END released', 0, 150)), 'boots')
            phone_sleep(name, 3)
            send('terminal mirror')
            if not sgold:
                play('hevc.mp4', 0, 1, 'preinstalled')
                play('nothing.mp4', -2, 0, 'closed')
                check(term('uninstall ffmpeg', 'These use it and will be uninstalled too: Video, Extra video codecs.'),
                      'asked: names both packages that go with FFmpeg')
                check(term('uninstall ffmpeg-extra', 'Extra video codecs uninstalled'), 'uninstalled')
            play('h264.mp4', 0, 1, 'missing')
            play('ac3.mkv', 0, 0, 'missing', 'no-sound')
            play('hevc.mp4', MISSING, 0, 'missing', 'missing')

            check(term('install /data/pkg/old.pkg89', 'Extra video codecs was made for another version of'),
                  'old: refused')
            play('hevc.mp4', MISSING, 0, 'old')

            check(term('install /data/pkg/extra.pkg89', 'Extra video codecs installed'), 'there: installed')
            play('ac3.mkv', 0, 1, 'there')
            play('hevc.mp4', 0, 1, 'there', 'playing')
            check(term('uninstall ffmpeg-extra', 'Extra video codecs uninstalled'), 'removed: while its video plays')
            play('hevc.mp4', MISSING, 0, 'removed')
            play('h264.mp4', 0, 1, 'removed')
            if not sgold:
                check(term('install /data/pkg/extra.pkg89', 'Extra video codecs installed'), 'other: installed')
                check(term('install /data/pkg/other.pkg89', 'FFmpeg video decoders installed'), 'other: ffmpeg alone')
                play('h264.mp4', 0, 1, 'other')
                play('ac3.mkv', 0, 0, 'other')
                play('hevc.mp4', OLD, 0, 'other', 'other')
                check(term('install /data/pkg/old.pkg89', 'Extra video codecs installed'), 'other: its ffmpeg-extra')
                play('hevc.mp4', 0, 1, 'other')
                play('h264.mp4', 0, 1, 'other')
            bad = [line for line in text().splitlines() if BAD.search(line)]
            check(not bad, 'no assertion or unclaimed fault' + (f' ({bad[0]})' if bad else ''))
        finally:
            emu('stop', name)
            if log_path.exists():
                shutil.copyfile(log_path, out / 'serial.log')
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    for f in failures:
        print(f'FAIL {board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {board}: video-extra')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
