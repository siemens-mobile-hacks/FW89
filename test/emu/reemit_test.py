#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""/app's files are packages again (D111, "Reading /app"), in the emulator.

Builds build/<board>/ (unless --no-build) and boots it with its default packages, a clip
and a sound in /data. For every default package (build/<gen>/packages), its file in /app is
/app/packages/<name>.pkg89 for a .pkg89 as built, /app/bin/<name>.elf or /app/lib/<name>.so
for a lone module:
  sum:      "fw89 card sum" of it, and /app/packages/<name>.pkg89 is there for every package;
  files:    Files copies it to the phone (Copy, the Phone drive, Copy here): the copy's sum is
            the same;
  obex:     sieobex pulls it from the Apps folder. Standalone ELF files match the build
            (test_appstore.py's check). ZIPs contain the linked modules from the factory
            flash and the build's resources, including the ZIP of each standalone module.
  again:    Files uninstalls it (its head's program or library in /app) and installs the copy
            (from /data);
  runs:     an app opens from /app ("ui: <id> loaded") and closes; codecs decodes the Vorbis
            sound (audiod's Tremor) to the PCM it gave before; ffmpeg and the video engine play the clip;
            the Java VM runs HelloCLDC to its end; the CJK font opens again.
No assertion or unclaimed fault. The log is kept as build/check/reemit-<name>/serial.log.

On the S66 (the clean phone’s /data has under 0.5 MB
free) the Apps folder is read over OBEX only: every package pulled is the build's.

  test/emu/reemit_test.py --board el71|s75|s66 [--name NAME] [--no-build]
"""
import argparse
import struct
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable
sys.path[:0] = [str(Path(__file__).resolve().parent), str(ROOT / 'tools'), str(ROOT / 'tools/sdk'),
                str(ROOT / 'test/host/tools')]
from key_log import QEMU_KEYS  # noqa: E402
import elf32  # noqa: E402
import image_files  # noqa: E402
import fw89pkg  # noqa: E402
from test_appstore import AppStore  # noqa: E402

ANSI = re.compile(r'\x1b\[[0-9;]*m')
GEN = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176', 's66': 'sgold'}
BAD = re.compile(r'assert|unclaimed|PANIC|up_assert|wdt: .*(missed|late|ran out)')
SIEOBEX = Path(os.environ.get('FW89_SIEOBEX', '/workspace/sieobex')) / 'dist/index.js'


def modules(path):
    """[(name, module bytes)] of a package or standalone ELF."""
    if path.suffix != '.pkg89':
        return [(path.stem, path.read_bytes())]
    with zipfile.ZipFile(path) as z:
        return [(Path(n).stem, z.read(n)) for n in fw89pkg.package_manifest(z.read('manifest'))['bin']]


def check_package(built, exported, factory):
    """A disk ZIP exports records linked at their actual addresses, without streaming metadata."""
    with zipfile.ZipFile(exported) as z:
        m = fw89pkg.package_manifest(z.read('manifest'))
        assert m['name'] == built.stem, m
        assert z.namelist() == ['manifest', *m['bin'], *('share/' + n for n in m['res'])], z.namelist()
        assert m['bin'] == [f'modules/{name}.bin' for name, _ in modules(built)], m['bin']
        for n in m['bin']:
            data = z.read(n)
            info, _, _ = fw89pkg.binary_info(data, built.stem)
            assert info['name'] == Path(n).stem, n
            offset = struct.unpack_from('<I', data)[0] - 0xa0000000
            assert 0 <= offset < len(factory) - 1280, n
            h = struct.unpack_from('<49I', factory, offset + 1032)
            code, veneers = offset + h[13], offset + h[13] + h[18]
            # The binary puts a copy of the import veneers before the code (fw89pkg.prelink).
            expected = (factory[offset+1024:code] + factory[veneers:veneers+8*h[19]]
                        + factory[code:offset+h[2]])
            assert data[4:] == expected, n
        if built.suffix == '.pkg89':
            with zipfile.ZipFile(built) as original:
                b = fw89pkg.package_manifest(original.read('manifest'))
                for key in ('version', 'title', 'res'):
                    assert m.get(key) == b.get(key), key
                assert abs(int(b['size']) - int(m['size'])) <= max(16384, int(b['size']) // 32), 'size'
                for name in m['res']:
                    assert z.read('share/' + name) == original.read('share/' + name), name


def kind(elf):
    if elf[4:12] == b'FW89APP3':
        return fw89pkg.binary_info(elf)[0]['kind']
    man = elf32.Elf(elf).section('.fw89.manifest')
    return dict(x.split('=', 1) for x in man.data.decode().split('\0') if '=' in x).get('kind')


def contents(path):
    """The stable files in /app. A ZIP's addresses and installation sequence can change."""
    for name, data in modules(path):
        yield f'/app/lib/{name}.so' if kind(data) == 'library' else f'/app/bin/{name}.elf'
    if path.suffix == '.pkg89':
        with zipfile.ZipFile(path) as z:
            for n in fw89pkg.package_manifest(z.read('manifest'))['res']:
                yield f'/app/share/{path.stem}/{n}'


def head_dir(path):
    """Where in /app the package's head (its module named as the package, else its first) is."""
    mods = dict(modules(path))
    elf = mods.get(path.stem, next(iter(mods.values())))
    return 'lib' if kind(elf) == 'library' else 'bin'


def home(path):
    """The folder of /app that gives the package file PATH back as built."""
    return 'packages' if path.suffix == '.pkg89' else head_dir(path)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=sorted(GEN))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    board, name = a.board, a.name or f'reemit-{a.board}'
    if not re.fullmatch(r'[A-Za-z0-9_-]+', name):
        p.error('invalid emulator name')
    out = ROOT / 'build/check' / f'reemit-{name}'
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    run_dir = ROOT / 'build/run' / name
    log_path = run_dir / 'serial.log'
    failures = []

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw).returncode == 0

    def emu(*args):
        return run([PY, 'tools/emu/emu.py', *args], stdout=subprocess.DEVNULL)

    def mark():
        return log_path.stat().st_size if log_path.exists() else 0

    def since(start):
        return [line for line in ANSI.sub('', log_path.read_bytes()[start:].decode(
            'utf-8', 'replace')).splitlines() if line.strip()]

    def wait(regex, start, timeout=10):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for line in since(start):
                m = re.search(regex, line)
                if m:
                    return m
            time.sleep(0.2)
        return None

    def send(line, expect=None, timeout=10):
        start = mark()
        emu('serial', name, '--send', line + r'\n', '--timeout', '3')
        return wait(expect, start, timeout) if expect else None

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)
        return ok

    def key(role, settle=0.6):
        emu('key', name, keys[role])
        time.sleep(settle)

    def term(line, expect, timeout=60):
        start = mark()
        emu('serial', name, '--send', f'fw89 terminal type {line}' + r'\n', '--timeout', '3')
        return wait(expect, start, timeout)

    def card_sum(path, timeout=60):
        m = send(f'fw89 card sum {path}', r'card: (sum (\d+) ([0-9A-F]{8})|FAIL.*|error.*)',
                 timeout)
        return (int(m[2]), int(m[3], 16)) if m and m[2] else None

    def sieobex(*args):
        r = subprocess.run(['node', str(SIEOBEX), *[str(x) for x in args]], capture_output=True,
                           text=True, env=dict(os.environ, SIEOBEX_HOME=str(out / 'sieobex')),
                           timeout=600)
        return r.returncode == 0, (r.stdout + r.stderr).strip()

    def close(module):
        """Back out of an app until its module is unloaded, else stop it in the switcher (#):
        the right soft key isn't Back in every app (Calculator's deletes)."""
        start = mark()
        for _ in range(4):
            key('soft_right', 1)
            if wait(rf'program: {module} unloaded', start, 2):
                return True
        # From the idle screen the switcher focuses the app last in front.
        key('end', 1)
        key('app_switcher', 1)
        key('hash', 1)
        found = wait(rf'program: {module} unloaded', start, 5)
        key('soft_right', 1)
        return bool(found)

    # On the S66 the Apps folder is read over
    # OBEX only (Files can't be driven, and the clean S66's /data has under 0.5 MB free).
    sgold2 = board != 's66'
    obex_span = []

    def obex(pkgs, where, sums):
        # sieobex pulls each from the Apps folder. The session's bytes are in the serial log:
        # they are left out of the fault check.
        obex_span.append(mark())
        pulled = out / 'pulled'
        pulled.mkdir()
        ok, said = sieobex('connect', run_dir / 'serial.pty')
        check(ok, f'obex: connect {said[-200:]}')
        try:
            ok, said = sieobex('ls', '/')
            check(ok and re.search(r'\bApps\b', said), f'obex: the root lists Apps ({said})')
            for f in pkgs:
                if f.name not in where:
                    continue
                ok, said = sieobex('pull', f'/Apps/{where[f.name]}/{f.name}', pulled / f.name)
                got = (pulled / f.name).read_bytes() if (pulled / f.name).exists() else b''
                check(ok and (sums[f.name] is None or (len(got), zlib.crc32(got)) == sums[f.name]),
                      f'obex: {f.name} pulled, {len(got)} bytes, as /app has it '
                      f'{said[-120:] if not ok else ""}')
                try:
                    if f.suffix == '.pkg89':
                        check_package(f, pulled / f.name, factory)
                    else:
                        tc.same_module(f.read_bytes(), got)
                    check(True, f'obex: {f.name} has the build\'s modules and files')
                except (AssertionError, ValueError, KeyError, fw89pkg.Error, zipfile.BadZipFile) as e:
                    check(False, f'obex: {f.name} is the build\'s: {str(e)[:300]}')
                if f.suffix == '.pkg89':
                    continue
                pkg = pulled / f'{f.stem}.pkg89'
                ok, said = sieobex('pull', f'/Apps/packages/{pkg.name}', pkg)
                try:
                    check(ok, f'obex: /Apps/packages/{pkg.name} pulled {said[-120:] if not ok else ""}')
                    check_package(f, pkg, factory)
                    check(True, f'obex: /Apps/packages/{pkg.name} holds {f.name}')
                except (AssertionError, ValueError, KeyError, fw89pkg.Error, zipfile.BadZipFile) as e:
                    check(False, f'obex: /Apps/packages/{pkg.name} holds {f.name}: {str(e)[:300]}')
        finally:
            sieobex('disconnect')
        time.sleep(1)
        obex_span.append(mark())

    if not a.no_build and not run([PY, 'tools/fw89.py', 'build', '--board', board]):
        sys.exit(f'FAIL {board}: reemit: the build failed')
    packages = ROOT / f'build/{GEN[board]}/packages'
    pkgs = image_files.default_packages(packages)
    roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys'] if sgold2 else {}
    keys = {role: QEMU_KEYS[roles[role]] for role in roles if role in ('center', 'soft_left',
                                                                      'soft_right', 'app_switcher', 'end')}
    keys['hash'] = QEMU_KEYS['HASH']
    data = Path(tempfile.mkdtemp(prefix='reemit-data-', dir=ROOT / 'tmp'))
    for cmd in (['-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=15:duration=2', '-c:v',
                 'libx264', '-profile:v', 'baseline', '-pix_fmt', 'yuv420p', data / 'clip.mp4'],
                ['-f', 'lavfi', '-i', 'sine=frequency=440:duration=1', '-c:a', 'libvorbis',
                 data / 'tone.ogg']):
        if not run(['ffmpeg', '-v', 'error', '-y', *cmd]):
            sys.exit(f'FAIL {board}: reemit: ffmpeg could not make the test media')
    (data / 'Java').mkdir()
    shutil.copyfile(ROOT / 'test/java/hello-cldc.jar', data / 'Java/hello-cldc.jar')
    flash = out / 'flash.bin'
    tc = AppStore('test_reemit')
    try:
        if not run([PY, 'tools/fw89.py', 'flash', '--board', board, '--out', flash] +
                   (['--data-dir', data, '--no-samples'] if sgold2 else [])):
            sys.exit(f'FAIL {board}: reemit: the flash failed')
        factory = flash.read_bytes()
        emu('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial', '--rw',
            '--sim', 'none')
        try:
            check(emu('serial', name, '--expect', 'input: END released' if sgold2
                      else r'store: \d+ modules', '--timeout', '200'), 'boots')
            time.sleep(3 if sgold2 else 20)
            where, sums = {}, {}
            if not sgold2:
                for f in pkgs:
                    where[f.name] = home(f)
                    sums[f.name] = None
                obex(pkgs, where, sums)
            else:
                send('fw89 test-cfg hold=1 noanim=1')
                check(bool(send('fw89 terminal mirror', r'terminal: OK', 15)), 'the terminal mirrors')
                # What the libraries do before they are installed again.
                pcm = {s: send(f'fw89 decode /data/{s}', r'PCM (\d+) ([0-9a-f]{64})|decode: error',
                               60) for s in ('tone.ogg',)}
                pcm = {s: m[0] if m else None for s, m in pcm.items()}
                check(all(v and v.startswith('PCM') for v in pcm.values()),
                      f'codecs decodes the sounds ({pcm})')

                for f in pkgs:
                    s = card_sum(f'/app/{home(f)}/{f.name}', 120)
                    if s:
                        where[f.name], sums[f.name] = home(f), s
                    check(f.name in where, f'sum: /app/{home(f)} has {f.name} {s}')
                    if f.suffix != '.pkg89':
                        check(card_sum(f'/app/packages/{f.stem}.pkg89', 120) is not None,
                              f'sum: /app/packages has {f.stem}.pkg89')

                stable = {}
                for f in pkgs:
                    if f.suffix == '.pkg89' and f.name in where:
                        for path in contents(f):
                            stable[path] = card_sum(path, 120)
                            check(stable[path] is not None, f'sum: {path} is readable')

                # Files copies each to the phone.
                for f in pkgs:
                    if f.name not in where:
                        continue
                    check(bool(send(f'fw89 files option /app/{where[f.name]}/{f.name} files.copy',
                                    r'files: OK', 10)), f'files: Copy on /app/{where[f.name]}/{f.name}')
                    key('center', 1)      # the Phone drive
                    key('soft_left', 1)   # Copy here
                    copied = None
                    end = time.monotonic() + 180
                    while time.monotonic() < end:
                        copied = card_sum(f'/data/{f.name}', 30)
                        if copied == sums[f.name]:
                            break
                        time.sleep(2)
                    check(copied == sums[f.name], f'files: /data/{f.name} {copied} is /app\'s')
                    emu('shot', name, out / f'copied-{f.stem}.png')

                obex(pkgs, where, sums)
                check(bool(send('fw89 ui-state', r'ui-state: ', 30)), 'console: back after OBEX')

                # Uninstalled from /app, installed again from the copy, run.
                for f in pkgs:
                    if f.name not in where:
                        continue
                    head = f.stem
                    gone = head == 'ffmpeg-extra' and 'ffmpeg.pkg89' in where  # it went with ffmpeg
                    start = mark()
                    ext = '.so' if head_dir(f) == 'lib' else '.elf'
                    if not gone:
                        send(f'fw89 files option /app/{head_dir(f)}/{head}{ext} files.uninstall',
                             r'files: (OK|FAIL)')
                        key('soft_left', 2)
                        check(bool(wait(rf'store: {head} uninstalled', start, 60)),
                              f'again: Files uninstalls {f.name}')
                    check(card_sum(f'/app/{where[f.name]}/{f.name}', 10) is None,
                          f'again: {f.name} is gone from /app')
                    if head == 'ffmpeg':
                        for user in ('/app/bin/video.elf', '/app/lib/ffmpeg-extra.so'):
                            check(card_sum(user, 10) is None, f'again: {user}, which uses it, went with it')
                    start = mark()
                    send(f'fw89 files option /data/{f.name} files.install_package', r'files: (OK|FAIL)')
                    key('soft_left', 2)
                    check(bool(wait(rf'store: {head} installed', start, 300)),
                          f'again: Files installs /data/{f.name}')
                    time.sleep(1)
                    path = f'/app/{where[f.name]}/{f.name}'
                    if f.suffix == '.pkg89':
                        exported = card_sum(path, 120)
                        check(exported and exported[0] == sums[f.name][0], f'again: {path} has the same size')
                        for member in contents(f):
                            check(card_sum(member, 120) == stable[member], f'again: {member} is unchanged')
                    else:
                        check(card_sum(path, 120) == sums[f.name], f'again: {path} is the same file again')
                    if head == 'ffmpeg':
                        start = mark()
                        send('fw89 files option /data/video.pkg89 files.install_package',
                             r'files: (OK|FAIL)')
                        key('soft_left', 2)
                        check(bool(wait(r'store: video installed', start, 300)),
                              'again: and the video app is installed again')
                        # A package's programs start once the store is done with it.
                        wait(r'store: \d+ records listed', start, 60)
                    kinds = {n: kind(e) for n, e in modules(f)}
                    if kinds.get(head) == 'ui':
                        start = mark()
                        send(f'fw89 files open /app/bin/{head}.elf', r'files: OK', 10)
                        check(bool(wait(r'ui: \S+ loaded in', start, 60)), f'runs: {head} opens')
                        emu('shot', name, out / f'runs-{head}.png')
                        check(close(head), f'runs: {head} closes')
                    if head == 'codecs':
                        for s, before in pcm.items():
                            m = send(f'fw89 decode /data/{s}', r'PCM (\d+) ([0-9a-f]{64})|decode: error',
                                     60)
                            check(m and m[0] == before, f'runs: codecs decodes {s} as before')
                    if head in ('ffmpeg', 'video'):
                        send('fw89 video open /data/clip.mp4')
                        shown = 0
                        end = time.monotonic() + 40
                        while time.monotonic() < end and not shown:
                            m = send('fw89 video state', r'video: \S+ (\S+) pos \d+ dur \d+ shown (\d+)',
                                     10)
                            shown = int(m[2]) if m else 0
                            time.sleep(1)
                        check(shown > 0, f'runs: the clip plays with {head} installed again ({shown})')
                        check(close('video'), 'runs: video closes')
                    if head == 'j2me':
                        start = mark()
                        send('fw89 java run hello-cldc.jar HelloCLDC')
                        check(bool(wait(r'HelloCLDC exited 0 in', start, 120)),
                              'runs: the Java VM runs HelloCLDC')
                    if head == 'cjkfont':
                        check(bool(wait(r'ui: CJK font open', start, 30)), 'runs: the CJK font opens')
            text = log_path.read_bytes()
            if len(obex_span) == 2:
                text = text[:obex_span[0]] + text[obex_span[1]:]
            bad = [line for line in ANSI.sub('', text.decode('utf-8', 'replace')).splitlines()
                   if BAD.search(line)]
            check(not bad, 'no assertion or unclaimed fault' + (f' ({bad[0]})' if bad else ''))
        finally:
            emu('stop', name)
            if log_path.exists():
                shutil.copyfile(log_path, out / 'serial.log')
    finally:
        shutil.rmtree(data, ignore_errors=True)
    print(f'{"FAIL" if failures else "PASS"} {board}: reemit', flush=True)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
