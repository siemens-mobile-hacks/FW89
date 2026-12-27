#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Agave, the web browser among the default packages (doc/browser.md), in the emulator.

Boots the debug image with its default packages (--rw: the phone's writes stay) and checks:
  - the network stack's loopback is up (fw89 net status);
  - the menu's key 3 opens Agave;
  - it loads and paints the page of the phone's test HTTP server (fw89 httpd), follows a redirect,
    shows a 404's page, and says when the server refuses the connection;
  - over TLS (fw89 httpd start --tls, the test certificate) it refuses the page while the clock
    can't be right, and loads and paints it with the time set;
  - it opens the page while music plays in the background, with the telephony on;
  - Settings → Apps uninstalls it, the menu then says that it isn't installed
    (goldens/agave-missing.png), Files installs it again from its .pkg89, and it opens;
  - no assertion, unclaimed fault or watchdog line in the log.
On the S66 the checks are: the loopback, the menu's key 3, the page, the redirect, the 404, and at
least 4 MiB of memory free with a page shown.
--gprs instead loads https://example.com/ over the telephony app's TUN (its built-in cell and the
emulator's slirp network, DNS 10.0.2.3); 77 (SKIP) when the TUN gets no address.

A page counts as painted when Agave says so and the screenshot's page area has dark text on a light
ground. The page's screenshots are kept in build/check/agave-<board>/.

  test/emu/agave_test.py --board el71|s75|s66 [--name N] [--no-build] [--update-goldens] [--gprs]
"""
import argparse
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]
GEN = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176', 's66': 'sgold-132x176'}
TLS_PORT = 4443
SKIP = 77
BAD = re.compile(r'assert|unclaimed|PANIC|wdt: .*(missed|late|ran out)', re.I)

sys.path.insert(0, str(Path(__file__).resolve().parent))
from packages_test import golden_ok  # noqa: E402
from uidemo import Phone, boot_screen_gone, emu_ok, run  # noqa: E402
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/emu'), str(ROOT / 'tools/appstore'),
                str(ROOT / 'tools/boardgen')]
import appstore  # noqa: E402
import boardgen  # noqa: E402
import emu  # noqa: E402
import image_files  # noqa: E402
from tools.sgold import full  # noqa: E402

# Agave's own start page answers with status 0.
RESPONSE = re.compile(rb'agave: (response ([1-9]\d*) bytes=(\d+)|failed [^\r\n]*)\r?\n')
PAINT = re.compile(rb'agave: paint (\d+)x(\d+) [^\r\n]*links=(\d+)[^\r\n]*\r?\n')


def open_page(phone, url, timeout=60):
    """Agave loads url: its answer line's match, or None."""
    start = phone.size()
    if not emu_ok('serial', phone.name, '--send', rf'fw89 app-open agave {url}\r',
                  '--expect', 'app-open: OK', '--timeout', 30):
        return None
    return phone.wait(RESPONSE, start, timeout)


def text_painted(shot):
    """Whether the page area, below the title and above the softkeys, is a light page with text."""
    with Image.open(shot) as im:
        w, h = im.size
        page = im.convert('L').crop((2, h // 5, w - 8, h * 4 // 5))
        shades = page.histogram()
    total = page.size[0] * page.size[1]
    return sum(shades[200:]) > total // 2 and sum(shades[:100]) > total // 200


class Test:
    def __init__(self, phone, out, update):
        self.phone, self.out, self.update, self.failures = phone, out, update, []

    def check(self, ok, what):
        print(f'{"ok" if ok else "FAIL"} {self.phone.board}: agave: {what}', flush=True)
        if not ok:
            self.failures.append(what)
        return ok

    def console(self, line, expect, timeout=30):
        return emu_ok('serial', self.phone.name, '--send', rf'fw89 {line}\r', '--expect', expect,
                      '--timeout', timeout)

    def page(self, url, shot, what, links):
        """Opens url, a page of the phone's test server, and checks that it is painted."""
        start = self.phone.size()
        m = open_page(self.phone, url)
        painted = m and m.group(2) and self.phone.wait(PAINT, m.end(), 60)
        file = self.out / f'{shot}.png'
        emu.phone_sleep(self.phone.name, 1)
        shown = painted and emu_ok('shot', self.phone.name, file) and text_painted(file)
        answer = (painted or m).group(0).decode().strip() if m else 'no answer'
        self.check(bool(shown) and int(painted.group(3)) == links, f'{what} ({answer})')
        return self.phone.log.read_bytes()[start:]


def background_music(t):
    t.console('media all 0', 'media: all')
    end = emu.PhoneDeadline(t.phone.name, 30)
    while not end.expired():
        start = t.phone.size()
        t.console('media now', r'media: now -?\d+')
        if re.search(rb'media: now track=\S+ .*state=playing', t.phone.log.read_bytes()[start:]):
            return True
        time.sleep(0.5)
    return False


def first_pages(t):
    phone = t.phone
    t.check(t.console('net status', r'net: if lo 127\.0\.0\.1/8 RUNNING mtu \d+'),
            'the loopback device is up')
    err = phone.command('test-cfg trace=1 hold=1 noanim=1')
    mark = phone.size()
    err = err or phone.key('center') or phone.key('3')
    t.check(not err and not phone.await_path('agave/page', mark),
            f'the menu opens it by key 3 ({err or phone.path})')
    t.check(bool(phone.wait(PAINT, mark, 60)), 'its start page is painted')

    t.check(t.console('httpd start', r'httpd: listening 127\.0\.0\.1:80'), 'the test server starts')
    t.page('http://127.0.0.1/', 'page', 'the test page is painted', 4)
    t.page('http://127.0.0.1/redirect', 'redirect', 'a redirect is followed', 4)
    m = open_page(phone, 'http://127.0.0.1/none')
    t.check(bool(m) and m.group(2) == b'404', 'a missing page answers 404')



def pages(t):
    first_pages(t)
    phone = t.phone
    t.check(background_music(t), 'music plays in the background')
    t.page('http://127.0.0.1/index.html', 'music', 'the page is painted while music plays', 4)
    start = phone.size()
    t.console('media now', r'media: now -?\d+')
    t.check(b'state=playing' in phone.log.read_bytes()[start:], 'and the music still plays')
    t.console('heap', r'fw89: heap used=\d+ free=\d+ largest=\d+')
    t.console('media stop', 'media: stop')

    t.check(t.console('httpd stop', r'httpd: stopped \(\d+ served\)'), 'the test server stops')
    m = open_page(phone, 'http://127.0.0.1/gone')
    t.check(bool(m) and b'failed err=' in m.group(0), 'a refused connection is reported')
    emu.phone_sleep(phone.name, 1)
    emu_ok('shot', phone.name, t.out / 'refused.png')


def tls_pages(t):
    phone, url = t.phone, f'https://127.0.0.1:{TLS_PORT}/'
    t.check(t.console(f'httpd start --tls {TLS_PORT}',
                      rf'httpd: listening 127\.0\.0\.1:{TLS_PORT} tls'), 'the TLS server starts')
    t.console('time set 86400', r'time: set 86400 0')
    m = open_page(phone, url)
    t.check(bool(m) and bool(re.search(rb'failed err=-?\d+ tls=[1-9]', m.group(0))),
            f'TLS is refused with the clock before 2020 ({m and m.group(0).decode().strip()})')
    now = int(time.time())
    t.console(f'time set {now}', rf'time: set {now} 0')
    t.page(url, 'tls', 'the page over TLS is painted', 4)
    t.console('httpd stop', r'httpd: stopped \(\d+ served\)')


def package(t):
    """Uninstalled in Settings → Apps, missed by the menu, installed again by Files."""
    phone = t.phone
    start = phone.size()
    ok = t.console('apps manage', 'apps: OK') and t.console('apps show agave', 'apps: OK')
    err = phone.key('soft_left')
    emu_ok('shot', phone.name, t.out / 'uninstall.png')
    err = err or phone.key('soft_left')
    t.check(ok and not err and bool(phone.wait(re.compile(rb'store: agave uninstalled'), start, 60)),
            'Settings → Apps uninstalls it')
    t.check(bool(phone.wait(re.compile(rb'ui: closing agave for the store'), start, 5)),
            'which closes it first')
    # hold=1 keeps the "Uninstalled" toast; the message below is the screen to compare.
    t.console('test-cfg hold=0', 'test-cfg: OK')
    emu.phone_sleep(phone.name, 5)
    t.console('test-cfg hold=1 clock=14:41', 'test-cfg: OK')
    err = phone.key('end') or phone.key('center') or phone.key('3')
    emu.phone_sleep(phone.name, 1)
    t.check(not err and golden_ok(emu_ok, phone.name, t.out / 'missing.png',
                                 ROOT / f'test/emu/{phone.board}/goldens/agave-missing.png', t.update),
            f'the menu says that it is not installed ({err or "goldens/agave-missing.png"})')
    phone.key('soft_right')
    start = phone.size()
    t.console('files option /data/pkg/agave.pkg89 files.install_package', r'files: (OK|FAIL)')
    err = phone.key('soft_left')
    t.check(not err and bool(phone.wait(re.compile(rb'store: agave installed'), start, 120)),
            'Files installs it again from its .pkg89')
    t.console('httpd start 8080', r'httpd: listening 127\.0\.0\.1:8080')
    t.page('http://127.0.0.1:8080/', 'again', 'and it opens a page', 4)
    t.console('httpd stop', r'httpd: stopped \(\d+ served\)')


def tun_up(phone, tries=12):
    """Whether the GPRS TUN has an address (the built-in cell attaches on its own)."""
    for _ in range(tries):
        start = phone.size()
        if emu_ok('serial', phone.name, '--send', r'fw89 net status\r', '--expect', r'net: OK',
                  '--timeout', 10):
            m = phone.wait(re.compile(rb'net: if fw89tun0 (\S+) (\S+) mtu'), start, timeout=5)
            if m and m.group(2) == b'RUNNING' and m.group(1) != b'0.0.0.0/0':
                return True
        emu.phone_sleep(phone.name, 5)
    return False


def gprs(t):
    now = int(time.time())
    t.console(f'time set {now}', rf'time: set {now} 0')
    m = open_page(t.phone, 'https://example.com/', 180)
    t.check(bool(m) and m.group(2) == b'200',
            f'https://example.com/ over GPRS ({m.group(0).decode().strip() if m else "no answer"})')


def tone(path):
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(8000)
        w.writeframes(b''.join(struct.pack('<h', int(8000 * math.sin(i * 0.3)))
                               for i in range(8000 * 120)))
    subprocess.run(['oggenc', '-Q', '-q', '0', str(path)], check=True)
    path.unlink()


def sgold2_flash(board, base, pkg, out):
    with tempfile.TemporaryDirectory(prefix='agave-data-') as data:
        data = Path(data)
        (data / 'pkg').mkdir()
        shutil.copyfile(pkg, data / 'pkg/agave.pkg89')
        (data / 'music').mkdir()
        tone(data / 'music/tone.wav')
        run(FW89 + ['flash', '--board', board, '--debug', '--base', base, '--data-dir', str(data),
                    '--no-samples', '--out', str(out)])


def s66_flash(base, out):
    """The debug image with its default packages on a copy of the fullflash."""
    build = ROOT / 'build/sgold-132x176-debug'
    full.package('s66', Path(base).read_bytes(), (build / 'fw89-sgold-132x176.img').read_bytes(), out)
    data = bytearray(out.read_bytes())
    start, end = boardgen.SGOLD_APPS['a'][0]
    major, minor = (re.search(rf'FW89_API_VERSION_{n} (\d+)', (ROOT / 'sdk/include/fw89/version.h').read_text())[1]
                    for n in ('MAJOR', 'MINOR'))
    area = bytearray(b'\xff' * (end - start))
    print(appstore.install(area, 0xA0000000 + start, [(0xA0000000 + start, end - start, 0x20000, False)],
                           appstore.core_description(build / 'fw89-sgold-132x176.elf', f'{major}.{minor}'),
                           image_files.default_packages(build / 'packages')))
    data[start:end] = area
    out.write_bytes(data)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's66'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: agave-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the screenshot compared above as its golden')
    p.add_argument('--gprs', action='store_true',
                   help='only https://example.com/ over GPRS (77 without a TUN address)')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'skipped (FW89_FULLFLASH_{a.board.upper()} not set)')
        return SKIP
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    name = a.name or f'agave-{a.board}'
    out = ROOT / 'build/check' / name
    out.mkdir(parents=True, exist_ok=True)
    pkg = ROOT / f'build/{GEN[a.board]}-debug/packages/agave.pkg89'
    (out / 'flash.bin').unlink(missing_ok=True)
    if a.board == 's66':
        s66_flash(base, out / 'flash.bin')
    else:
        sgold2_flash(a.board, base, pkg, out / 'flash.bin')
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', str(out / 'flash.bin'),
               '--serial', '--rw'])
    phone = Phone(name, a.board)
    t = Test(phone, out, a.update_goldens)
    try:
        if t.check(emu_ok('serial', name, '--expect', 'input: END released', '--timeout', 150) and
                   boot_screen_gone(name), 'the phone starts'):
            if a.gprs:
                if not tun_up(phone):
                    print(f'SKIP {a.board}: agave: the TUN has no address')
                    return SKIP
                gprs(t)
            elif a.board == 's66':
                first_pages(t)
                start = phone.size()
                t.console('heap', r'fw89: heap used=\d+ free=\d+ largest=\d+')
                m = phone.wait(re.compile(rb'heap used=\d+ free=(\d+)'), start)
                t.check(bool(m) and int(m[1]) >= 4 << 20, f'memory is left ({m and int(m[1]) >> 10} KiB)')
            else:
                pages(t)
                tls_pages(t)
                package(t)
            log = re.sub(r'\x1b\[[0-9;]*m', '', phone.log.read_text(errors='replace'))
            bad = [line for line in log.splitlines() if BAD.search(line)]
            t.check(not bad, f'the log is clean {bad[:1] or ""}')
    finally:
        emu_ok('stop', name)
        if phone.log.exists():
            shutil.copyfile(phone.log, out / 'serial.log')
        (out / 'flash.bin').unlink(missing_ok=True)
    if t.failures:
        print(f'FAIL {a.board}: agave: {len(t.failures)} failed: ' + '; '.join(t.failures))
        return 1
    print(f'PASS {a.board}: agave{": gprs" if a.gprs else ""}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
