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

With --gprs the image is the telephony modem image (--telephony modem: the Osmocom stack,
AGPL-3.0) and, after the loopback part, https://example.com/ is fetched through the emulator's
slirp network (DNS 10.0.2.3, telephony.defconfig): the TUN only has an address once the GPRS
layer 1 (platform/gsm-l1) brings the PDP context up, so until then that step is "SKIP" and the
test exits 77. That image's status bar shows the network, so the walk's screenshots are not
compared there (--update-goldens still writes them). The instances are stopped; the serial log
is build/run/<name>/serial.log.

  test/emu/browser_test.py --board el71|s75 [--name N] [--no-build] [--update-goldens] [--gprs]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]
WALK = ROOT / 'test/ui/browser.walk'
HTTPS_WALK = ROOT / 'test/ui/browser-https.walk'
CLOCK_WALK = ROOT / 'test/ui/browser-clock.walk'
TLS_PORT = 4443
SKIP = 77

sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import Phone, emu_ok, run  # noqa: E402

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
            if a.gprs and not a.update_goldens:
                pass  # the telephony image's status bar differs: its shots are not compared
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


def check(a, base):
    failures = []
    modem = a.gprs
    out = ROOT / 'build' / (f'{a.board}-debug-tel-modem' if modem else f'{a.board}-debug')
    telephony = ['--telephony', 'modem'] if modem else []
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'] + telephony)
    name = a.name or f'ui-browser-{a.board}'
    flash = out / 'flash-test-browser.bin'
    if subprocess.run(FW89 + ['flash', '--board', a.board, '--debug'] + telephony + ['--base', base,
                           '--no-samples', '--out', str(flash)], cwd=ROOT, stdout=subprocess.DEVNULL,
                      stderr=subprocess.STDOUT).returncode != 0:
        return ['flash failed'], 'no flash'
    rundir = ROOT / 'build/run' / name
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', str(flash), '--serial'] +
        (['--gsm-gsmtap', '127.0.0.1'] if os.environ.get('FW89_GSMTAP') else []))
    summary = []
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: bus OK', '--timeout', 90):
            return ['no "fw89_main: bus OK"'], 'boot'
        phone = Phone(name, a.board)
        if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
                re.compile(rb'input: END released\r?\n'), 0, timeout=60):
            return ['no "input: END released"'], 'boot'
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
        # Beyond the loopback: the TUN of the modem app and the slirp network.
        if modem:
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
            if m and m.group(1) == b'loaded':
                print(f'{a.board}: gprs: {m.group(0).decode().strip()}')
                summary.append('gprs OK')
            else:
                failures.append('GPRS: ' + (m.group(0).decode().strip() if m else
                                             'no answer to http://example.com/ within 90 s'))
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
                   help='the modem image, and http://example.com/ through GPRS (77 without a GPRS layer 1)')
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
