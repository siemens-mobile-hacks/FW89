#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The browser (apps/browser, doc/browser.md) in the emulator, on each board whose fullflash is
named: the network stack and the loopback device (fw89 net status), the test HTTP server
(fw89 httpd start), and the app's console command with the test page over the loopback, through
test/ui/browser.walk against test/emu/<board>/goldens/browser-*.png (the page, the links sheet,
the address, the editor, a 404, a redirect, a connection refused, and https:// at the plain
server, refused at once). The walk's "ui browser fetch URL" is the app's console command
(struct fw89_app_def.command); after it, the emulator-only step "loaded" waits for the phone's
"browser: loaded" line (time is judged by the phone's output, not the host's).

Then HTTPS: the test server with TLS ("fw89 httpd start --tls", the test certificate that debug
images trust) on 127.0.0.1:4443, and the phone's clock. With the time before 2020 ("fw89 time
set 86400") the client trusts no date, so browser-clock.walk gets "clock not set" (the error
dialog and the page screen); with the host's time, browser-https.walk loads the page over TLS
(the pill says https, the address keeps the scheme). The emulator's RTC always has the host's
time and reports it as set, so a phone whose RTC was never set is the host tests' case (the
runner's --rtc not-set, apps.test_fetch). Goldens browser-https-*.png and browser-clock-*.png.

Then, once the built-in cell's GPRS has given the TUN an address ("SKIP" otherwise), servers of
the host's behind slirp's 10.0.2.2: leaving a page that is still connecting (a host listener
with a full backlog never completes the connection) for another address, and by Cancel and
Back, with each key answered and no UI watchdog; and a page of 20 links, more than a sheet
holds, whose links list reaches link 13 and loads it. Then a page of one word of 20,000 letters:
the UI answers a key, and its watchdog stays quiet.

With --gprs, after the loopback part, https://example.com/ is fetched over GPRS through the
emulator's slirp network (DNS 10.0.2.3, telephony.defconfig): the TUN only has an address once
the GPRS layer 1 (third_party/siegsm/platform/gsm-l1) brings the PDP context up, so until then that step is "SKIP"
and the test exits 77. Shots are taken once the phone has registered (uidemo.wait_registered). The instances are stopped; the serial log
is build/run/<name>/serial.log.

  test/emu/browser_test.py --board el71|s75 [--name N] [--no-build] [--update-goldens] [--gprs]
"""
import argparse
import http.server
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]
WALK = ROOT / 'test/ui/browser.walk'
HTTPS_WALK = ROOT / 'test/ui/browser-https.walk'
CLOCK_WALK = ROOT / 'test/ui/browser-clock.walk'
TLS_PORT = 4443
LINKS = 20  # more than a sheet's 12 (UI_SHEET_MAX)
SKIP = 77

sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import Phone, boot_screen_gone, emu_ok, run, wait_registered  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

LOADED = re.compile(rb'browser: (loaded|failed) [^\r\n]*\r?\n')


def strip(text):
    return re.sub(r'\x1b\[[0-9;]*m', '', text)


def console(phone, args, expect, timeout=30):
    """`fw89 ARGS...` and its answer line matching expect (a regex)."""
    start = phone.size()
    line = 'fw89 ' + ' '.join(args)
    if not emu_ok('serial', phone.name, '--send', line + r'\r', '--expect', expect,
                  '--timeout', timeout):
        return f'no answer to "{line}"'
    m = re.search(expect.encode(), phone.log.read_bytes()[start:])
    return None if m else f'"{line}" answered otherwise'


def walk(phone, a, rundir, failures, file=WALK, port=80):
    """A browser walk (test/ui/browser*.walk): uidemo.py's steps, plus "emu-only loaded" (the
    download's end). "{httpd}" and "{https}" are the test server's address, plain or TLS."""
    prefix = 'browser'
    text = file.read_text().replace('{httpd}', f'127.0.0.1:{port}').replace(
        '{https}', f'127.0.0.1:{port}')
    mark = 0
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.split(' #')[0].strip()
        if not line or line.startswith('#'):
            continue
        op, *args = line.split()
        emu_only = op == 'emu-only'
        if emu_only:
            op, *args = args
        where = f'{file.name}:{lineno}'
        err = None
        if op in ('cfg', 'status', 'alert'):
            cmd = {'cfg': 'test-cfg', 'status': 'ui-status', 'alert': 'ui-alert'}[op]
            if op == 'cfg' and not phone.traced:
                args = ['trace=1'] + args
                phone.traced = True
            err = phone.command(' '.join([cmd] + args))
        elif op == 'key':
            mark = phone.size()
            err = phone.key(args[0])
        elif op == 'type':
            for d in args[0]:
                err = err or phone.key(d)
        elif op == 'await':
            err = None if phone.path == args[0] else phone.await_path(args[0], mark)
        elif op == 'expect':
            if phone.path != args[0]:
                err = f'front is {phone.path}, expected {args[0]}'
        elif op == 'loaded' and emu_only:
            # The download runs on its own thread; the page shows once "browser: loaded" came
            # and the screen was drawn after it.
            m = phone.wait(LOADED, mark, timeout=20)
            if not m:
                err = 'no "browser: loaded" within 20 s'
            else:
                shown = phone.wait(re.compile(rb'ui: shown \S+ keys \d+\r?\n'), m.end(), timeout=10)
                if not shown:
                    err = 'no screen after "browser: loaded"'
                else:
                    phone.path = shown.group(0).decode().split()[2]
        elif op == 'shot':
            out = rundir / f'{prefix}-{args[0]}.png'
            golden = ROOT / 'test/emu' / a.board / 'goldens' / f'{prefix}-{args[0]}.png'
            if err := wait_registered(phone.name):
                pass
            elif a.update_goldens:
                if emu_ok('shot', phone.name, out):
                    golden.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(out, golden)
                else:
                    err = f'screenshot {out.name} failed'
            else:
                diff = out.with_name(out.stem + '-diff.png')
                if not emu_ok('shot', phone.name, out, '--compare', golden, '--diff', diff):
                    err = f'{out.name} differs from {golden.relative_to(ROOT)} (diff: {diff})'
        elif op == 'ui' and not emu_only:
            mark = phone.size()
            err = phone.command(' '.join(args))
        elif op == 'wait' and not emu_only:
            pass  # host-only: the emulator's own time passes
        else:
            err = f'unknown step {op}'
        if err:
            failures.append(f'{where}: {err}')
            if op not in ('shot', 'expect'):
                return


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


def connecting(phone, failures):
    """Leaving a page that is still connecting (U2): a new address, then Cancel and Back. The
    server is a host listener whose backlog is full, behind slirp's 10.0.2.2, so the phone's
    connect never completes. The UI thread must not wait for it: no watchdog, each key answered.
    Returns the summary's word."""
    hole = socket.socket()
    queued = socket.socket()
    hole.bind(('127.0.0.1', 0))
    hole.listen(0)
    queued.connect(hole.getsockname())
    url = f'http://10.0.2.2:{hole.getsockname()[1]}/'
    start = phone.size()
    steps = [
        ('ui', f'browser fetch {url}'), ('await', 'browser/page+progress'),
        ('ui', 'browser fetch http://127.0.0.1:1/'), ('failed', 'http://127.0.0.1:1/'),
        ('key', 'soft_right', 'browser/page'), ('key', 'soft_right', 'browser/address'),
        ('ui', f'browser fetch {url}'), ('await', 'browser/page+progress'),
        ('key', 'soft_right', 'browser/page'), ('key', 'soft_right', 'browser/address'),
        ('key', 'soft_right', 'home'),
    ]
    err = None
    try:
        for op, arg, *want in steps:
            # An await looks from before the command it follows: the screen can be drawn and
            # logged with the command's own reply.
            if op != 'await':
                mark = phone.size()
            if op == 'ui':
                err = phone.command(arg)
            elif op == 'await':
                err = phone.await_path(arg, mark)
            elif op == 'failed':
                if not phone.wait(re.compile(rb'browser: failed ' + re.escape(arg.encode())),
                                  start, timeout=20):
                    err = f'no "browser: failed {arg}" within 20 s'
            else:
                err = phone.key(arg)
                if not err and phone.path != want[0]:
                    err = f'front is {phone.path} after {arg}, expected {want[0]}'
            if err:
                err = f'connecting: {op} {arg}: {err}'
                break
    finally:
        queued.close()
        hole.close()
    if b'wdt: ' in phone.log.read_bytes()[start:]:
        err = err or 'connecting: the UI watchdog fired'
    if err:
        failures.append(err)
        return 'connecting FAIL'
    return 'connecting OK'


class LinksPage(http.server.BaseHTTPRequestHandler):
    """/ has LINKS links, /lN is page N, /word one long word."""

    def do_GET(self):
        if self.path == '/':
            body = ''.join(f'<p><a href="/l{n}">link {n}</a></p>\n' for n in range(1, LINKS + 1))
        elif self.path == '/word':
            body = '<p>' + 'word' * 5000 + '</p>'
        else:
            body = f'<p>page {self.path[2:]}</p>\n'
        data = f'<html><body>{body}</body></html>\n'.encode()
        self.send_response(200)
        self.send_header('Content-Type', 'text/html')
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


def many_links(phone, failures):
    """A page with more links than a sheet holds (U-L6), from a host server behind slirp's
    10.0.2.2: the links list reaches link 13, and choosing it loads it. Needs the TUN up."""
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), LinksPage)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f'http://10.0.2.2:{server.server_address[1]}'
    start = phone.size()
    err = phone.command(f'browser fetch {base}/')
    if not err and not phone.wait(re.compile(rb'browser: loaded ' + re.escape(base.encode()) +
                                             rb'/ status=200 bytes=\d+ links=%d' % LINKS),
                                  start, timeout=30):
        err = f'no "browser: loaded {base}/ ... links={LINKS}" within 30 s'
    if not err:
        phone.wait(re.compile(rb'ui: shown browser/page keys \d+\r?\n'), start, timeout=10)
    keys = [('soft_left', 'browser/links')] + [('down', 'browser/links')] * 12 + [('center', None)]
    for key, want in keys if not err else []:
        err = phone.key(key)
        if not err and want and phone.path != want:
            err = f'front is {phone.path} after {key}, expected {want}'
        if err:
            break
    mark = phone.size()
    if not err and not phone.wait(re.compile(rb'browser: loaded ' + re.escape(base.encode()) +
                                             rb'/l13 status=200'), start, timeout=30):
        err = f'link 13 did not load (no "browser: loaded {base}/l13")'
    if not err:
        phone.wait(re.compile(rb'ui: shown browser/page keys \d+\r?\n'), mark, timeout=10)
        mark = phone.size()
        err = phone.command(f'browser fetch {base}/word')
        if not err and not phone.wait(re.compile(rb'browser: loaded ' + re.escape(base.encode()) +
                                                 rb'/word status=200'), mark, timeout=180):
            err = 'the page of one word did not load within 180 s'
        err = err or phone.key('down')
        if not err and b'wdt: ' in phone.log.read_bytes()[start:]:
            err = 'a word of 20,000 letters: the UI watchdog fired'
    if not err:
        phone.wait(re.compile(rb'ui: shown browser/page keys \d+\r?\n'), mark, timeout=10)
        for key, want in (('soft_right', 'browser/address'), ('soft_right', 'home')):
            err = phone.key(key)
            if not err and phone.path != want:
                err = f'front is {phone.path} after {key}, expected {want}'
            if err:
                break
    server.shutdown()
    server.server_close()
    if err:
        failures.append(f'links: {err}')
        return 'links FAIL'
    return 'links OK'


def check(a, base):
    failures = []
    gprs = a.gprs
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    name = a.name or f'ui-browser-{a.board}'
    flash = out / 'flash-test-browser.bin'
    if subprocess.run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base,
                           '--no-samples', '--out', str(flash)], cwd=ROOT, stdout=subprocess.DEVNULL,
                      stderr=subprocess.STDOUT).returncode != 0:
        return ['flash failed'], 'no flash', False
    rundir = ROOT / 'build/run' / name
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', str(flash), '--serial'] +
        (['--gsm-gsmtap', '127.0.0.1'] if os.environ.get('FW89_GSMTAP') else []))
    summary = []
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: bus OK', '--timeout', 90):
            return ['no "fw89_main: bus OK"'], 'boot', False
        phone = Phone(name, a.board)
        if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
                re.compile(rb'input: END released\r?\n'), 0, timeout=60):
            return ['no "input: END released"'], 'boot', False
        if not boot_screen_gone(name):
            return ['the boot screen stayed up, or "Battery low" came up'], 'boot', False
        # The stack: the loopback device with its address, up.
        if err := console(phone, ['net', 'status'], r'net: if lo 127\.0\.0\.1/8 RUNNING mtu \d+'):
            failures.append(err)
        else:
            summary.append('net OK')
        # The test server, and the walk (the browser's console command loads its page).
        if err := console(phone, ['httpd', 'start'], r'httpd: listening 127\.0\.0\.1:80'):
            failures.append(err)
        walk(phone, a, rundir, failures)
        summary.append('walk OK' if not failures else f'walk {len(failures)} failure(s)')
        if err := console(phone, ['httpd', 'stop'], r'httpd: stopped \(\d+ served\)'):
            failures.append(err)

        # HTTPS: the test server with TLS, with a clock that can't be (before 2020), then with
        # the time.
        https_failures = []
        if err := console(phone, ['httpd', 'start', '--tls', str(TLS_PORT)],
                          rf'httpd: listening 127\.0\.0\.1:{TLS_PORT} tls'):
            failures.append(err)
        else:
            if err := console(phone, ['time', 'set', '86400'], r'time: set 86400 0'):
                https_failures.append(err)
            start = phone.size()
            walk(phone, a, rundir, https_failures, CLOCK_WALK, TLS_PORT)
            clock_line = strip(phone.log.read_bytes()[start:].decode(errors='replace'))
            if 'browser: tls clock not set' not in clock_line:
                https_failures.append('no "browser: tls clock not set" with the time before 2020')
            now = int(time.time())
            if err := console(phone, ['time', 'set', str(now)], rf'time: set {now} 0'):
                https_failures.append(err)
            walk(phone, a, rundir, https_failures, HTTPS_WALK, TLS_PORT)
            if err := console(phone, ['httpd', 'stop'], r'httpd: stopped \(\d+ served\)'):
                https_failures.append(err)
        summary.append('https OK' if not https_failures else f'https {len(https_failures)} failure(s)')
        failures += https_failures
        # Through the built-in cell's GPRS to servers of the host's (slirp's 10.0.2.2).
        if tun_up(phone):
            summary.append(connecting(phone, failures))
            summary.append(many_links(phone, failures))
        else:
            print(f'{a.board}: connecting, links: skipped (the TUN has no address: no GPRS layer 1)')
            summary.append('connecting SKIP, links SKIP')
        # Beyond the loopback: the telephony app's TUN and the slirp network.
        if gprs:
            start = phone.size()
            if not emu_ok('serial', name, '--send', r'fw89 net status\r', '--expect', r'net: OK',
                          '--timeout', 10):
                failures.append('no "fw89 net status" answer')
            m = phone.wait(re.compile(rb'net: if fw89tun0 (\S+) (\S+) mtu'), start, timeout=10)
            up = m and m.group(2) == b'RUNNING' and m.group(1) != b'0.0.0.0/0'
            start = phone.size()
            emu_ok('serial', name, '--send', r'fw89 browser fetch https://example.com/\r')
            m = phone.wait(LOADED, start, timeout=90)
            if not up:
                # No GPRS layer 1 on this board yet: the loopback part above still counts.
                print(f'{a.board}: gprs: skipped (the TUN has no address yet: no GPRS layer 1)')
                summary.append('gprs SKIP')
                return failures, ', '.join(summary), True
            # A connection the server ended before answering "loads" an empty page (status=0).
            if m and m.group(1) == b'loaded' and b' status=200 ' in m.group(0):
                print(f'{a.board}: gprs: {m.group(0).decode().strip()}')
                summary.append('gprs OK')
            else:
                failures.append('GPRS: ' + (m.group(0).decode().strip() if m else
                                             'no answer to https://example.com/ within 90 s'))
                summary.append('gprs FAIL')
    finally:
        emu_ok('stop', name)
    return failures, ', '.join(summary), False


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: ui-browser-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the screenshots to the goldens instead of comparing')
    p.add_argument('--gprs', action='store_true',
                   help='also https://example.com/ over GPRS (77 without a GPRS layer 1)')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'skipped (FW89_FULLFLASH_{a.board.upper()} not set)')
        return SKIP
    if a.gprs and not (ROOT / 'build/osmocom-src/osmocom-bb').is_dir():
        print('skipped (no Osmocom sources: run tools/telephony/fetch_osmocom.py first)')
        return SKIP
    failures, summary, skipped = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    for line in Path(ROOT / 'build/run' / (a.name or f'ui-browser-{a.board}') / 'serial.log') \
            .read_text(errors='replace').splitlines():
        if 'browser: ' in line or 'httpd: ' in line or line.startswith('net:'):
            print(f'{a.board}: {strip(line).strip()[:120]}')
    status = 'FAIL' if failures else 'SKIP' if skipped else 'PASS'
    print(f'{status} {a.board}: browser: {summary}')
    return 1 if failures else SKIP if skipped else 0


if __name__ == '__main__':
    sys.exit(main())
