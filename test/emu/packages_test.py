#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Installed packages (D111 step 4): the store, the installer and their UI in the emulator.

Builds build/<board>/ and boots it twice.

First, with the SDK's examples in /data/pkg (--rw, so what the phone writes stays):
  - the store mounts an empty apps area, cut into writable and flasher-only pieces;
  - the terminal installs shout.pkg89 (the textutil library, shout, and its share/ file) and
    runs shout from the PATH (also as shout.elf), which reads /app/share/shout/motd.txt; installs hot.elf and runs
    its hot function from the hot window; installs the archives app, built from apps/archives
    with the SDK as a package of its own, opens it, closes it and uninstalls it;
  - the terminal installs all.pkg89, a collection of shout, hot and spin (fw89pkg.py collect), twice
    as those three packages. The first install removes hot's old share/ file and it still runs.
    The second writes nothing;
  - an app shows a large icon that only the icons package has, at the menu's size without it;
  - a new version of a 1.2 MB library is written over the installed one, two erase blocks of it, and
    the program that uses it isn't written (test/arm/appstore/modules/big.c);
  - /app/bin lists the programs (shout.elf, hot.elf), /app/lib textutil.so, /app/packages a
    .pkg89 per package (shout.pkg89 with textutil in it, hot.pkg89);
  - Files installs counter.elf (Install, then the dialog's left key), Files shows it in /app/bin
    and opens it as an app; the terminal's install of hot while it runs closes it first and says
    "Closed Counter" (every write closes every running installed app, D111); Files offers no
    Install on /app/bin/counter.elf, and the terminal opens it by its bare name;
  - an install of counter over the running counter closes it and replaces it; Files uninstalls
    spin while it runs in the terminal, which stops it first (files-uninstall.png);
  - with counter running, Files' install screen for docs.elf says it closes Counter
    (goldens/packages-install-warning.png, below the status bar); the install closes it, and
    Files stays in front with the result's toast;
  - with codecs.pkg89 installed and mediad playing /data/music/tone.ogg (Vorbis, through the
    package) with no app open, Files' install screen says it stops the music
    (goldens/packages-install-stops.png); the install stops it where it was and succeeds, the
    queue resumes from there, and the terminal's uninstall says "Stopped music";
  - the terminal names what uses textutil (shout) and leaves it and uninstalls hot; Files
    uninstalls the package shout from /app/packages, textutil with it;
  - Files's install and the power cut run with the emulator's NOR times (the chip's):
    the UI answers during the install (its progress dialog: files-installing.png), no heartbeat
    lapses (D111: an install in the UI thread starved powerd on the phone);
  - a power cut: the emulator is stopped while hot is being written again (hot-big.pkg89: hot.elf
    and 1.5 MiB of data, made by the test); the next boot finds hot either installed and running
    or not there at all, and installs hot.elf again.
Second, a new core: the flash is made again with counter.elf, shout.pkg89 and hot.elf put in by
the kit's tool linked against another core (every export moved, another core id), as a core
update leaves them. The phone relinks them on its first start (each runs) and Settings → Apps
lists them by their friendly names, else their names (goldens/packages-apps-list.png), and
uninstalls counter while it runs (closing it first; its confirmation, which names it "Counter":
goldens/packages-apps-uninstall.png). Last the kit's packages for this core, in flash the phone writes only with
the flasher on the EL71: the terminal uninstalls them (tombstones). No assertion and no unclaimed fault in any boot; each boot's serial log is
kept as build/check/packages-<board>/serial-{first,cut,new-core}.log.

  test/emu/packages_test.py --board el71|s75 [--name NAME] [--no-build] [--update-goldens]
"""

import argparse
import math
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import tomllib
import wave
import zipfile
from pathlib import Path

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable

sys.path.insert(0, str(Path(__file__).resolve().parent))
from key_log import QEMU_KEYS  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402
ANSI = re.compile(r'\x1b\[[0-9;]*m')
GEN = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176', 's68': 'sgold2-132x176', 'c81': 'sgold2-132x176'}
BAD = re.compile(r'assert|unclaimed|PANIC|up_assert|did not reach its own code|'
                 r'wdt: .*(missed|late|ran out)')
# The kit's packages for "another core" (tools/appstore/storetool.c --shift).
SHIFT = 0x40


STATUS_BAR = {320: 22, 176: 14}  # by screen height (EL71, S75/S68)


def same_below_status(shot, golden):
    """The status bar shows the clock: the rest of the screen must be the golden's exactly."""
    if not golden.exists():
        return False
    with Image.open(shot) as a, Image.open(golden) as b:
        if a.size != b.size:
            return False
        box = (0, STATUS_BAR[a.size[1]], a.size[0], a.size[1])
        return a.convert('RGB').crop(box).tobytes() == b.convert('RGB').crop(box).tobytes()


def golden_ok(emu, name, shot, golden, update):
    """Screenshot SHOT, written to GOLDEN with UPDATE, the same below the status bar."""
    shot_ok = emu('shot', name, shot)
    if shot_ok and update:
        shutil.copyfile(shot, golden)
    return shot_ok and same_below_status(shot, golden)


def icon_height(shot):
    """The rows with ink in the middle of the screen, first to last."""
    with Image.open(shot) as im:
        w, h = im.size
        box = im.convert('RGB').crop((w // 8, h // 5, w * 7 // 8, h * 4 // 5))
        back = Image.new('RGB', box.size, box.getpixel((0, 0)))
        ink = ImageChops.difference(box, back).getbbox()
        return ink[3] - ink[1] if ink else 0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name', help='emulator instance (default: packages-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the screenshots compared below as their goldens')
    a = p.parse_args()
    board, name = a.board, a.name or f'packages-{a.board}'
    out = ROOT / 'build/check' / f'packages-{board}'
    out.mkdir(parents=True, exist_ok=True)
    run_dir = ROOT / 'build/run' / name
    log_path = run_dir / 'serial.log'
    failures = []

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)

    def emu(*args):
        return run([PY, 'tools/emu/emu.py', *args]).returncode == 0

    def mark():
        return log_path.stat().st_size if log_path.exists() else 0

    def since(start):
        return [line for line in ANSI.sub('', log_path.read_bytes()[start:].decode(
            'utf-8', 'replace')).splitlines() if line.strip()]

    def wait(regex, start, timeout=10):
        end = PhoneDeadline(name, timeout)
        while not end.expired():
            if any(re.search(regex, line) for line in since(start)):
                return True
            time.sleep(0.2)
        print(f'packages: no {regex!r} within {timeout} s', flush=True)
        return False

    def send(line, expect, timeout=10):
        return emu('serial', name, '--send', line + r'\n', '--expect', expect,
                   '--timeout', str(timeout))

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} packages: {what}', flush=True)
        if not ok:
            failures.append(what)

    def term(line, expect, timeout=15):
        start = mark()
        send(f'fw89 terminal type {line}', r'terminal: (OK|FAIL)')
        return wait(expect, start, timeout)

    def ls(path):
        """The names the terminal's "ls PATH" prints."""
        start = mark()
        term(f'ls {path}', r'terminal\| ', 5)
        phone_sleep(name, 1)
        return {x.split('terminal| ', 1)[1].strip() for x in since(start) if 'terminal| ' in x}

    def key(role, settle=0.5):
        emu('key', name, keys[role])
        phone_sleep(name, settle)

    def no_toast():
        """Lets the toast that test-cfg hold=1 keeps go, for a screenshot."""
        send('fw89 test-cfg hold=0', r'test-cfg: OK', 3)
        for _ in range(20):
            start = mark()
            send('fw89 ui-state', r'ui-state: ', 2)
            if not any('ui-state: ' in x and '+toast' in x for x in since(start)):
                break
            time.sleep(0.5)
        send('fw89 test-cfg hold=1', r'test-cfg: OK', 3)

    def boot(flash, what):
        emu('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial', '--rw')
        ok = emu('serial', name, '--expect', 'input: END released', '--timeout', '150')
        phone_sleep(name, 3)
        emu('serial', name, '--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
        check(ok and send('fw89 terminal mirror', r'terminal: OK', 15), f'{what}: boots')

    def stop(phase):
        emu('stop', name)
        if log_path.exists():
            shutil.copyfile(log_path, out / f'serial-{phase}.log')

    def clean(start, what):
        bad = [line for line in since(start) if BAD.search(line)]
        check(not bad, f'{what}: no assertion or unclaimed fault' + (f' ({bad[0]})' if bad else ''))

    if not a.no_build:
        if run([PY, 'tools/fw89.py', 'build', '--board', board]).returncode != 0:
            sys.exit(f'FAIL {board}: packages: the build failed')
    examples = ROOT / f'build/{GEN[board]}/sdk/examples'
    roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
    keys = {role: QEMU_KEYS[roles[role]] for role in ('center', 'soft_left', 'soft_right')}
    pkgs = {n: examples / n for n in ('shout.pkg89', 'hot.elf', 'counter.elf', 'spin.elf')}
    for f in pkgs.values():
        if not f.exists():
            sys.exit(f'FAIL {board}: packages: no {f}')
    data = Path(tempfile.mkdtemp(prefix='packages-data-'))
    try:
        # The archives app, built outside the firmware with the SDK as one of its own packages, with
        # an id of its own (test/emu/packages/docs.c): the built-in one holds "archives".
        sdk = ROOT / f'build/{GEN[board]}/sdk'
        objs = []
        for src in ['test/emu/packages/docs.c',
                    *sorted(str(f.relative_to(ROOT)) for f in (ROOT / 'apps/archives').glob('*.c'))]:
            objs.append(data / f'{Path(src).stem}.o')
            if run([PY, 'tools/sdk/fw89pkg.py', 'cc', '--sdk', sdk, '-Wall', '-Wextra', '-Werror',
                    '-c', src, '-o', objs[-1]]).returncode:
                sys.exit(f'FAIL {board}: packages: the archives app does not build with the SDK')
        pkgs['docs.elf'] = data / 'docs.elf'
        lib = ROOT / f'build/{GEN[board]}/cmake'  # its PACKAGE_LIBS
        if run([PY, 'tools/sdk/fw89pkg.py', 'elf', '--firmware', '--sdk', sdk, '-o', pkgs['docs.elf'],
                *objs, *(lib / f for f in (
                    'sdk/libfw89_sdk_archive.a', 'services/archive/libfw89_archive.a',
                    'services/archive/libfw89_readers.a', 'lib/text/libfw89_utf8_package.a'))]).returncode:
            sys.exit(f'FAIL {board}: packages: the archives module does not link')
        # The image's archives package has no installed notice record.
        pkgs['archives.pkg89'] = ROOT / f'build/{GEN[board]}/packages/archives.pkg89'
        with zipfile.ZipFile(pkgs['archives.pkg89']) as z:
            if 'share/LICENSES.txt' in z.namelist():
                sys.exit(f'FAIL {board}: archives contains installed licence text')
        # The codecs package (Vorbis) and a minute of Ogg for mediad: playback that holds it.
        pkgs['codecs.pkg89'] = ROOT / f'build/{GEN[board]}/packages/codecs.pkg89'
        (data / 'music').mkdir()
        tone = data / 'tone.wav'
        with wave.open(str(tone), 'wb') as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(8000)
            w.writeframes(b''.join(struct.pack('<h', int(8000 * math.sin(i * 0.3)))
                                   for i in range(8000 * 60)))
        if run(['oggenc', '-Q', '-q', '0', tone, '-o', data / 'music/tone.ogg']).returncode:
            sys.exit(f'FAIL {board}: packages: oggenc failed')
        # What the image decodes itself (AAC-LC) and what it leaves to the codecs package.
        for f in ('lc.m4a', 'lc.aac', 'v25.mp3', 'tone.flac', 'tone.ogg'):
            if run(['ffmpeg', '-v', 'error', '-t', '2', '-i', tone,
                    *(['-ar', '44100', '-b:a', '64k'] if f.startswith('lc') else []), data / f]).returncode:
                sys.exit(f'FAIL {board}: packages: ffmpeg does not make {f}')
        tone.unlink()
        # hot with 1.5 MiB of incompressible data: its write takes seconds on the chip's times,
        # so the power cut can fall inside it.
        filler = data / 'filler.bin'
        filler.write_bytes(random.Random(89).randbytes(3 << 19))
        pkgs['hot-big.pkg89'] = data / 'hot-big.pkg89'
        if run([PY, 'tools/sdk/fw89pkg.py', 'pkg', '-o', pkgs['hot-big.pkg89'], '--name', 'hot',
                '--version', '1.0', '--res', f'filler.bin={filler}', pkgs['hot.elf']]).returncode:
            sys.exit(f'FAIL {board}: packages: hot-big.pkg89 does not build')
        pkgs['all.pkg89'] = data / 'all.pkg89'
        if run([PY, 'tools/sdk/fw89pkg.py', 'collect', '-o', pkgs['all.pkg89'], '--name', 'all',
                '--version', '1.0', pkgs['shout.pkg89'], pkgs['hot.elf'], pkgs['spin.elf']]).returncode:
            sys.exit(f'FAIL {board}: packages: all.pkg89 does not build')
        # Not in /data/pkg, whose files the screenshots count.
        (data / 'big').mkdir()
        shutil.copyfile(pkgs['shout.pkg89'], data / 'big/sample.ZIP')
        # A desktop ZIP with a compressed manifest at the end, a comment and no block table.
        with zipfile.ZipFile(pkgs['shout.pkg89']) as src, zipfile.ZipFile(
                data / 'big/plain.ZIP', 'w', zipfile.ZIP_DEFLATED) as dst:
            for member in src.namelist()[2:] + ['manifest']:
                dst.writestr(member, src.read(member))
            dst.comment = b'FW89 disk install'
        legacy = data / 'legacy.txt'
        legacy.write_text('old resource')
        if run([PY, 'tools/sdk/fw89pkg.py', 'pkg', '-o', data / 'big/hot-with-files.pkg89',
                '--name', 'hot', '--version', '1.0', '--res', f'legacy.txt={legacy}',
                pkgs['hot.elf']]).returncode:
            sys.exit(f'FAIL {board}: packages: hot-with-files.pkg89 does not build')
        legacy.unlink()
        big = ROOT / 'test/arm/appstore/modules/big.c'
        for what, defs, opts in (
                ('big-1.0', ['-DVER="1.0"', '-DMARK=1', '-DPAD=1200000'], []),
                ('big-1.1', ['-DVER="1.1"', '-DMARK=2', '-DPAD=1200000'], []),
                ('caller', ['-DCALLER'], ['--lib', data / 'big-1.0.elf'])):
            if run([PY, 'tools/sdk/fw89pkg.py', 'cc', '--sdk', sdk, *defs, '-c', big, '-o',
                    data / f'{what}.o']).returncode or \
                    run([PY, 'tools/sdk/fw89pkg.py', 'elf', '--sdk', sdk, *opts, '-o',
                         data / f'{what}.elf', data / f'{what}.o']).returncode or \
                    run([PY, 'tools/sdk/fw89pkg.py', 'pkg', '--name', what.split('-')[0], '--version',
                         '1.0', '-o', data / f'big/{what}.pkg89', data / f'{what}.elf']).returncode:
                sys.exit(f'FAIL {board}: packages: {what} does not build')
        # An app with a large icon that only the icons package has.
        if run([PY, 'tools/sdk/fw89pkg.py', 'cc', '--sdk', sdk, '-Wall', '-Wextra', '-Werror', '-c',
                'test/emu/packages/large.c', '-o', data / 'large.o']).returncode or \
                run([PY, 'tools/sdk/fw89pkg.py', 'elf', '--sdk', sdk, '-o', data / 'big/large.elf',
                     data / 'large.o']).returncode:
            sys.exit(f'FAIL {board}: packages: large.elf does not build')
        shutil.copyfile(ROOT / f'build/{GEN[board]}/packages/icons.pkg89',
                        data / 'big/icons.pkg89')
        for f in data.glob('big-*.*'):
            f.unlink()
        (data / 'pkg').mkdir()
        for n, f in pkgs.items():
            shutil.copyfile(f, data / 'pkg' / n)
        flash = out / 'flash.bin'
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--data-dir', data,
                '--no-samples', '--no-default-packages', '--out', flash]).returncode != 0:
            sys.exit(f'FAIL {board}: packages: the flash failed (is FW89_FULLFLASH_'
                     f'{board.upper()} set?)')

        # --- First boot: install, run, uninstall -------------------------------------------
        begin = 0
        try:
            boot(flash, 'first boot')
            lines = since(begin)
            check(any(re.search(r'store: 0 modules, \d+ of \d+ KiB free', x) for x in lines),
                  'the store mounts an empty apps area')
            # Flasher-only pieces exist where the image shares a partition with the area.
            check(any('apps: piece' in x and 'writable' in x for x in lines),
                  'the apps area has writable pieces')

            check(term('install /data/pkg/shout.pkg89', r'terminal\| .* installed'),
                  'the terminal installs shout.pkg89')
            check(term('install /data/big/plain.ZIP', r'terminal\| .* installed'),
                  'ordinary ZIP with the same modules installs from disk')
            ok = term('shout hi there', r'terminal\| EREHT')
            check(ok and wait(r'terminal\| Shout is a sample package', 0, 5),
                  'shout runs from the PATH with textutil and reads /app/share/shout')
            check(term('shout.elf ok', r'terminal\| KO'),
                  'shout.elf, the bare name with .elf, runs from the PATH')
            check(term('install /data/pkg/hot.elf', r'terminal\| .* installed'),
                  'the terminal installs hot.elf')
            check(term('hot 100', r'terminal\| hot: sum 5050 calls 1 at 0x9f[89a-f]'),
                  'hot runs its hot function from the hot window')
            check(term('install /data/pkg/docs.elf', r'terminal\| .* installed'),
                  'the terminal installs the archives app built with the SDK')
            check(send('fw89 files open /data/big/sample.ZIP', r'files: OK', 5) and
                  send('fw89 ui-state', r'ui-state: docs/', 5),
                  'Files starts a cold installed handler by extension')
            # This SDK-only handler has no bundled archive readers. The core stub
            # returns ENOSYS, so dismiss its error before closing the app.
            deadline = PhoneDeadline(name, 10)
            error = False
            while not deadline.expired():
                start = mark()
                send('fw89 ui-state', r'ui-state: [^\r\n]+', 3)
                if any('ui-state: docs/archives+error' in x for x in since(start)):
                    error = True
                    break
            check(error, 'the SDK handler reports the missing archive readers')
            if error:
                key('soft_right', 1)
            start = mark()
            key('soft_right', 1)
            check(wait(r'program: docs unloaded', start, 10), 'the file handler closes')
            check(send('fw89 files open /app/bin/docs.elf', r'files: OK', 5) and
                  send('fw89 ui-state', r'ui-state: docs/', 5),
                  'the installed archives app opens')
            start = mark()
            key('soft_right', 1)
            check(wait(r'program: docs unloaded', start, 10), 'and is unloaded when closed')
            check(term('uninstall docs', r'terminal\| .* uninstalled'), 'and uninstalls')
            check(term('install /data/pkg/archives.pkg89', r'terminal\| .* installed', 60),
                  'the terminal installs the image\'s archives.pkg89')
            check(term('uninstall archives', r'terminal\| .* uninstalled'),
                  'and it uninstalls')

            def large_icon(what):
                shot = out / f'large-icon-{what}.png'
                shown = send('fw89 files open /app/bin/large.elf', r'files: OK', 5) and \
                    send('fw89 ui-state', r'ui-state: large/main', 5)
                no_toast()
                height = icon_height(shot) if shown and emu('shot', name, shot) else 0
                begin = mark()
                key('soft_right', 1)
                wait(r'program: large unloaded', begin, 10)
                return height

            menu, hero = (26, 56) if board == 'el71' else (18, 32)
            check(term('install /data/big/large.elf', r'terminal\| .* installed'),
                  'an app with a large icon of the icons package installs')
            height = large_icon('without')
            check(0 < height <= menu, f'without that package it has the menu\'s size: {height} pixels')
            check(term('install /data/big/icons.pkg89', r'terminal\| .* installed', 60),
                  'the icons package installs')
            height = large_icon('with')
            check(menu < height <= hero, f'and the icon is large: {height} pixels')
            check(term('uninstall icons', r'terminal\| .* uninstalled'), 'the package uninstalls')
            check(term('uninstall large', r'terminal\| .* uninstalled'), 'the app uninstalls')
            check(term('install /data/big/hot-with-files.pkg89', r'terminal\| .* installed') and
                  'legacy.txt' in ls('/app/share/hot'), 'hot installs its resource')
            start = mark()
            check(term('install /data/pkg/all.pkg89', r'terminal\| .* installed', 60) and
                  all(wait(rf'store: package {n} \(0\)', start, 1) for n in ('shout', 'hot', 'spin')),
                  'a .pkg89 of packages installs each of them')
            share = {entry.rstrip('/') for entry in ls('/app/share')}
            check('shout' in share and 'hot' not in share and term('hot 10', r'terminal\| hot: sum 55'),
                  'updating to a package without resources removes its share files and hot still runs')
            start = mark()
            check(term('install /data/pkg/all.pkg89', r'terminal\| .* installed', 60) and
                  not wait(r'store: step (room|write)', start, 1), 'and again, unchanged, writes nothing')
            start = mark()
            check(term('install /data/big/big-1.0.pkg89', r'terminal\| .* installed', 60) and
                  term('install /data/big/caller.pkg89', r'terminal\| .* installed', 60) and
                  term('caller', r'terminal\| mark 100 101'), 'a library of 1.2 MB and its user')
            shown = next((x for x in since(start) if re.search(r'terminal\| .*: \d+%', x)), '')
            check(shown.rstrip().endswith(': 0%'),
                  f'after a .pkg89 of packages the next progress starts at 0 ({shown.strip()})')
            start = mark()
            check(term('install /data/big/big-1.1.pkg89', r'terminal\| .* installed', 60) and
                  wait(r'store: step write \d+ ms, 2 erases', start, 1) and
                  not any(re.search(r'store: step \w+ \d+ ms, \d+ erases, (\d{4,}|[6-9]\d\d) KiB', x)
                          for x in since(start)),
                  'its new version is written over it, two erase blocks')
            check(term('caller', r'terminal\| mark 200 201'), 'its user calls the new one')
            check(term('uninstall caller', r'terminal\| .* uninstalled') and
                  term('uninstall big', r'terminal\| .* uninstalled'), 'and both uninstall')
            names = ls('/app/packages')
            check({'shout.pkg89', 'hot.pkg89', 'spin.pkg89'} <= names and 'all.pkg89' not in names,
                  f'and they are packages of their own ({names})')
            check(term('shout again', r'terminal\| NIAGA'), 'shout runs after it')
            names = ls('/app/bin')
            check({'shout.elf', 'hot.elf'} <= names and not any(n.endswith('.pkg89') for n in names),
                  f'/app/bin has the programs shout.elf and hot.elf, and no .pkg89 ({names})')
            names = ls('/app/lib')
            check('textutil.so' in names, f'/app/lib has textutil.so ({names})')
            names = ls('/app/packages')
            check({'shout.pkg89', 'hot.pkg89'} <= names and 'textutil.pkg89' not in names,
                  f'/app/packages has a .pkg89 per package, a bundle\'s and a lone module\'s '
                  f'({names})')

            # The UI answers and shows the install's progress while the flash is busy.
            start = mark()
            send('fw89 files option /data/pkg/counter.elf files.install_package', r'files: (OK|FAIL)')
            key('soft_left', 0.3)
            check(send('fw89 ui-state', r'ui-state: ', 3), 'the UI answers while Files installs')
            emu('shot', name, out / 'files-installing.png')
            check(wait(r'store: counter installed', start, 60), 'Files installs counter.elf')
            phone_sleep(name, 1)
            check(send('fw89 files open /app/bin/counter.elf', r'files: OK', 5) and
                  send('fw89 ui-state', r'ui-state: counter/main', 5),
                  'Files opens the installed counter as an app')
            # Every write closes every installed app that runs first, counter for hot here (D111,
            # owner 2026-12-19), and the terminal names it.
            start = mark()
            check(term('install /data/pkg/hot.elf', r'terminal\| .* installed', 60) and
                  wait(r'terminal\| Closed Counter$', start, 1) and
                  wait(r'ui: closing counter for the store', start, 1) and
                  wait(r'program: counter unloaded', start, 1),
                  'installing hot closes the running counter first, and the terminal says so')
            check(send('fw89 files option /app/bin/counter.elf files.install_package',
                       r'files: FAIL no option', 5), 'Files offers no Install in /app/bin')
            # An install over a running app closes it first, then replaces it.
            check(send('fw89 files open /app/bin/counter.elf', r'files: OK', 5) and
                  send('fw89 ui-state', r'ui-state: counter/main', 5), 'counter runs again')
            start = mark()
            check(term('install /data/pkg/counter.elf', r'terminal\| .* installed', 60) and
                  wait(r'ui: closing counter for the store', start, 1) and
                  wait(r'program: counter unloaded', start, 1),
                  'installing counter over the running counter closes it, then replaces it')
            # An uninstall of a running console program stops it first.
            check(term('install /data/pkg/spin.elf', r'terminal\| .* installed', 60),
                  'the terminal installs spin.elf')
            start = mark()
            send('fw89 terminal type spin', r'terminal: (OK|FAIL)')
            check(wait(r'terminal\| spin: spinning', start, 10), 'spin runs from the PATH')
            start = mark()
            send('fw89 files option /app/bin/spin.elf files.uninstall', r'files: (OK|FAIL)')
            phone_sleep(name, 1)
            emu('shot', name, out / 'files-uninstall.png')
            key('soft_left', 2)
            check(wait(r'store: spin uninstalled', start, 30) and
                  wait(r'program: spin ended', start, 1),
                  'Files uninstalls the running spin: it is stopped first')
            start = mark()
            send('fw89 terminal type counter', r'terminal: (OK|FAIL)')
            check(send('fw89 ui-state', r'ui-state: counter/main', 5),
                  'the terminal opens the installed counter by its bare name')
            # Files' install screen says which running apps it closes (counter), and the install
            # closes it; the result's toast stays on Files. Spin's toast goes first (hold=0).
            no_toast()
            start = mark()
            send('fw89 files option /data/pkg/docs.elf files.install_package', r'files: (OK|FAIL)')
            phone_sleep(name, 1)
            shot = out / 'install-warning.png'
            golden = ROOT / f'test/emu/{board}/goldens/packages-install-warning.png'
            shot_ok = emu('shot', name, shot)
            if shot_ok and a.update_goldens:
                shutil.copyfile(shot, golden)
            check(shot_ok and same_below_status(shot, golden),
                  'Files\' install screen warns that it closes the running Counter '
                  '(goldens/packages-install-warning.png, below the status bar)')
            key('soft_left', 0.3)
            check(wait(r'store: docs installed', start, 60) and
                  wait(r'ui: closing counter for the store', start, 1) and
                  wait(r'program: counter unloaded', start, 1),
                  'Files installs docs and closes the running counter first')
            check(send('fw89 ui-state', r'ui-state: files/.*\+toast', 5),
                  'Files stays in front with the result\'s toast')
            check(term('uninstall docs', r'terminal\| .* uninstalled'), 'docs uninstalls again')

            # Music playing in the background (no app open) holds the codecs package: a write
            # stops it where it is (owner 2026-12-19: "just stop the music"), the install goes
            # ahead, and the queue resumes from there.
            def decoded(f, *backend):
                start = mark()
                send(f'fw89 decode /data/{f} {" ".join(backend)}', r'decode: (backend=|error)', 30)
                pcm = by = None
                for x in since(start):
                    if m := re.search(r'PCM (\d+ [0-9a-f]{64})', x):
                        pcm = m[1]
                    if m := re.search(r'decode: backend=(\S+)', x):
                        by = m[1]
                return pcm, by

            lc = decoded('lc.m4a')
            check(lc[0] and lc[1] == 'm4a-dsp', f'AAC-LC plays without the codecs package ({lc[1]})')
            rare = (('v25.mp3',), ('tone.flac', '--backend', 'dr_flac'),
                    ('tone.ogg', '--backend', 'tremor'), ('lc.aac', '--backend', 'pvaac'))
            for f in rare:
                check(decoded(*f) == (None, None), f'{" ".join(f)}: refused without it')
            check(term('install /data/pkg/codecs.pkg89', r'terminal\| .* installed', 60),
                  'the terminal installs codecs.pkg89')
            check(decoded('lc.m4a') == lc, 'AAC-LC decodes to the same samples with it')
            for f in rare:
                pcm, by = decoded(*f)
                check(pcm is not None, f'{" ".join(f)}: decoded with it ({by})')

            def media_now():
                start = mark()
                send('fw89 media now', r'media: now -?\d+', 5)
                for x in since(start):
                    m = re.search(r'media: now track=\S+ .*state=(\w+) position=(\d+)', x)
                    if m:
                        return m.group(1), int(m.group(2))
                return None, 0

            send('fw89 media all 0', r'media: all', 5)
            state = None
            for _ in range(30):
                state, pos = media_now()
                if state == 'playing' and pos >= 2000:
                    break
                time.sleep(0.5)
            check(state == 'playing', f'mediad plays tone.ogg in the background ({state})')
            no_toast()
            start = mark()
            send('fw89 files option /data/pkg/docs.elf files.install_package', r'files: (OK|FAIL)')
            phone_sleep(name, 1)
            shot = out / 'install-stops.png'
            golden = ROOT / f'test/emu/{board}/goldens/packages-install-stops.png'
            shot_ok = emu('shot', name, shot)
            if shot_ok and a.update_goldens:
                shutil.copyfile(shot, golden)
            check(shot_ok and same_below_status(shot, golden),
                  'Files\' install screen says it stops the music '
                  '(goldens/packages-install-stops.png, below the status bar)')
            key('soft_left', 0.3)
            check(wait(r'store: docs installed', start, 60) and
                  wait(r'store: stopping 1 for the job', start, 1),
                  'Files installs docs: the music is stopped first')
            state, stopped_at = media_now()
            check(state == 'stopped' and stopped_at >= 2000,
                  f'the queue stopped where it was ({state} at {stopped_at} ms)')
            send('fw89 media resume', r'media: resume', 5)
            phone_sleep(name, 1)
            state, pos = media_now()
            check(state == 'playing' and pos >= stopped_at,
                  f'and resumes from there ({state} at {pos} ms)')
            start = mark()
            check(term('uninstall docs', r'terminal\| .* uninstalled', 60) and
                  wait(r'terminal\| Stopped music$', start, 1),
                  'the terminal\'s uninstall stops the music too, and says so')

            check(term('uninstall textutil', r'terminal\| uninstall -a textutil'),
                  'the terminal says what uses a library, and how to uninstall them together')
            check(term('uninstall hot', r'terminal\| .* uninstalled'),
                  'the terminal uninstalls hot')
            check(term('hot', r'terminal\| .*unknown command'), 'hot is gone')
            start = mark()
            send('fw89 files option /app/packages/shout.pkg89 files.uninstall', r'files: (OK|FAIL)')
            key('soft_left', 2)
            check(wait(r'store: shout uninstalled', start, 15),
                  'Files uninstalls the package shout from /app/packages')
            start = mark()
            check(term('ls /app/lib', r'terminal\| ', 5) and
                  not any('textutil' in x for x in since(start) if 'terminal|' in x),
                  'textutil went along with shout (its bundle)')

            # A power cut while hot (hot-big.pkg89) is being written: the instance is stopped
            # at the install's first progress past 0 % (its data goes in for seconds after).
            start = mark()
            send('fw89 terminal type install /data/pkg/hot-big.pkg89', r'terminal: (OK|FAIL)')
            check(wait(r'terminal\| installing hot-big: [1-9]\d*%', start, 30),
                  'the install of hot is writing')
            check(not any('hot installed' in x for x in since(start)),
                  'the power cut falls inside the install')
            clean(begin, 'first boot')
        finally:
            stop('first')

        written = run_dir / 'flash.bin'
        cut = out / 'flash-cut.bin'
        shutil.copyfile(written, cut)
        begin = 0
        try:
            boot(cut, 'after the power cut')
            lines = since(begin)
            check(any(re.search(r'store: \d+ modules', x) for x in lines),
                  'the store mounts after the power cut')
            had = term('packages', r'terminal\| hot ', 5)
            if had:
                check(term('hot 10', r'terminal\| hot: sum 55'), 'hot, installed before the cut, runs')
                check(term('uninstall hot', r'terminal\| .* uninstalled'), 'and uninstalls')
            check(term('install /data/pkg/hot.elf', r'terminal\| .* installed'),
                  'hot installs again after the cut')
            check(term('hot 10', r'terminal\| hot: sum 55'), 'and runs')
            check(term('packages', r'terminal\| counter '), 'counter survived the cut')
            clean(begin, 'after the power cut')
        finally:
            stop('cut')

        # --- A new core: the kit's packages linked against another core --------------------
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--data-dir', data,
                '--no-samples', '--no-default-packages', '--out', flash,
                '--package', pkgs['counter.elf'],
                '--package', pkgs['shout.pkg89'], '--package', pkgs['hot.elf'],
                '--package-shift', hex(SHIFT)]).returncode != 0:
            sys.exit(f'FAIL {board}: packages: the flash with packages failed')
        begin = 0
        try:
            boot(flash, 'new core')
            # The relink is a job with its progress over the home screen; its mount line follows.
            check(wait(r'store: 5 modules, .*mounted in \d+ ms \(flash \d+ ms, \d+ erases, '
                       r'[1-9]\d* KiB programmed\)', begin, 30),
                  'the store finds the 5 records the kit put in (4 modules and shout\'s files) '
                  'and the first start relinks them as a job')
            check(term('packages', r'terminal\| shout 1\.0 program$'),
                  'the modules were relinked on the first start (none stale)')
            check(term('shout ok', r'terminal\| KO'), 'the relinked shout runs')
            check(term('hot 100', r'terminal\| hot: sum 5050'), 'the relinked hot runs')
            check(send('fw89 files open /app/bin/counter.elf', r'files: OK', 5) and
                  send('fw89 ui-state', r'ui-state: counter/main', 5),
                  'the relinked counter opens')

            # counter still runs: Settings → Apps closes it, then uninstalls its package.
            start = mark()
            check(send('fw89 apps manage', r'apps: OK', 5) and
                  send('fw89 ui-state', r'ui-state: .*apps/packages', 5),
                  'Settings → Apps lists the packages')
            check(golden_ok(emu, name, out / 'apps-list.png',
                            ROOT / f'test/emu/{board}/goldens/packages-apps-list.png',
                            a.update_goldens),
                  'Settings → Apps shows the friendly names (Counter, Shout), else the name '
                  '(goldens/packages-apps-list.png, below the status bar)')
            send('fw89 apps show counter', r'apps: OK', 5)
            key('soft_left', 1)
            check(golden_ok(emu, name, out / 'apps-uninstall.png',
                            ROOT / f'test/emu/{board}/goldens/packages-apps-uninstall.png',
                            a.update_goldens),
                  'the confirmation names the package by its friendly name '
                  '(goldens/packages-apps-uninstall.png, below the status bar)')
            key('soft_left', 2)
            check(wait(r'store: counter uninstalled', start, 15) and
                  wait(r'ui: closing counter for the store', start, 1),
                  'Settings → Apps closes the running counter and uninstalls it')
            check(not term('packages', r'terminal\| counter ', 5), 'counter is gone')
            clean(begin, 'new core')
        finally:
            stop('new-core')

        # --- The kit's packages for this core: uninstalled from flash the phone doesn't write ---
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--data-dir', data,
                '--no-samples', '--no-default-packages', '--out', flash,
                '--package', pkgs['counter.elf'],
                '--package', pkgs['shout.pkg89']]).returncode != 0:
            sys.exit(f'FAIL {board}: packages: the flash with packages failed')
        begin = 0
        try:
            boot(flash, 'kit packages')
            check(wait(r'store: \d+ modules, .*mounted in \d+ ms \(flash \d+ ms, 0 erases, 0 KiB '
                       r'programmed\)', begin, 30),
                  'packages linked to this core\'s fixed slots start without a relink')
            check(wait(r'store: [1-9]\d* records summed', begin, 1),
                  'the first start sums every record')
            check(wait(r'store: [1-9]\d* records listed', begin, 60), 'and lists them')
            clean(begin, 'kit packages')
        finally:
            stop('kit')
        listed = out / 'flash-listed.bin'
        shutil.copyfile(run_dir / 'flash.bin', listed)
        begin = 0
        try:
            boot(listed, 'kit packages again')
            check(wait(r'store: 0 records summed', begin, 30), 'the next start sums none')
            check(term('shout ok', r'terminal\| KO'), 'the listed shout runs')
            check(term('uninstall counter', r'terminal\| .* uninstalled'),
                  'the terminal uninstalls a package the kit put in (a tombstone)')
            check(term('uninstall shout', r'terminal\| .* uninstalled'),
                  'and shout, with its bundle')
            check(not term('packages', r'terminal\| (counter|shout|textutil) ', 5),
                  'none of them is left')
            clean(begin, 'kit packages again')
        finally:
            stop('kit-again')
    finally:
        shutil.rmtree(data, ignore_errors=True)

    if failures:
        print(f'FAIL {board}: packages: {len(failures)} failed: ' + '; '.join(failures))
        sys.exit(1)
    print(f'PASS {board}: packages')


if __name__ == '__main__':
    main()
