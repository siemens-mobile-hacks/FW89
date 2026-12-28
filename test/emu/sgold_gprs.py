#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Packet data on an emulated S66, on the emulator's own cell (doc/gsm.md, doc/browser.md).

  test/emu/sgold_gprs.py --board s66 --name N [--no-build]

The phone attaches and gets its context and address on its own. Agave, which the PC's
installer put into the apps area, then loads two pages of a server on this host, the second of PAGE bytes, and
the app store asks for its server's name over the same link."""
import http.server
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading

from sgold_shell import Console, EMU, FAULT, ROOT, require, run, wait
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/emu')]
import emu  # noqa: E402
import fw89  # noqa: E402
from sgold_gsmnet import options  # noqa: E402
from tools.sgold.full import package  # noqa: E402

HOST = '10.0.2.2'  # this machine, for the emulator's network
PAGE = 24000
IMAGE = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
LIMIT_S = 300


class Pages(http.server.BaseHTTPRequestHandler):
    sent = {}

    def do_GET(self):
        size = PAGE if self.path == '/big' else 200
        body = b'<html><title>FW89</title><body><h1>Packet data</h1>'
        body += b'<p>A line of the page.</p>\n' * ((size - len(body)) // 27 + 1) + b'</body></html>'
        self.send_response(200)
        self.send_header('Content-Type', 'text/html')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.sent[self.path] = len(body)
        self.wfile.write(body)

    def log_message(self, *_):
        pass


def main():
    a = options(__doc__).parse_args()
    base = os.environ.get('FW89_FULLFLASH_S66')
    if not base:
        print('skipped: FW89_FULLFLASH_S66 not set')
        sys.exit(77)
    require(a.phone == 's66', 'write_sgold_apps() knows only the area of the S66')
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Pages)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    con = Console(a.name)

    def ask(line, pattern, timeout=60):
        at = len(con.text())
        emu.serial_send(a.name, b'fw89 ' + line.encode() + b'\r')
        return wait(con, pattern, at, timeout)

    def key(*names):
        for name in names:
            emu.phone_sleep(a.name, 1)
            emu.monitor(a.name, f'sendkey {name} 120')

    def start(flash):
        run(*EMU, 'start', a.name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial', '--accessory', 'none',
            '--battery', '4000')
        wait(con, r'fw89_main: ui 0', timeout=120)
        ask('test-cfg trace=1 hold=1 noanim=1 lang=en', r'test-cfg: OK')

    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash = Path(directory) / 'flash.bin'
        package('s66', Path(base).read_bytes(), IMAGE.read_bytes(), flash)
        fw89.write_sgold_apps(IMAGE, flash, None, [IMAGE.parent / 'packages/agave.pkg89'])
        try:
            start(flash)
            for _ in range(12):
                ask('net status', r'net: OK')
                if up := re.search(r'net: if fw89tun0 (?!0\.0\.0\.0)(\S+) RUNNING', con.text()):
                    break
                emu.phone_sleep(a.name, 5)
            require(up, 'no address')
            print(f'gprs: address {up[1]}')
            for path in ('/small', '/big'):
                at = len(con.text())
                ask(f'app-open agave http://{HOST}:{server.server_port}{path}', r'app-open: OK')
                got = int(wait(con, r'agave: response 200 bytes=(\d+)\r?\n', at, LIMIT_S)[1])
                wait(con, r'agave: paint \d+x\d+ ', at, LIMIT_S)
                require(got == Pages.sent.get(path), f'{path}: {got} bytes of {Pages.sent.get(path)}')
                print(f'gprs: {path} {got} bytes')
            subprocess.run([*EMU, 'shot', a.name, ROOT / 'build/run' / a.name / 'page.png'], cwd=ROOT, check=True)
            at = len(con.text())
            ask('app-open market', r'app-open: OK')
            key('kp_enter')
            print(f'gprs: store {wait(con, r"fetch: timeline[^\r\n]*", at, 200)[0]}')
            require(not re.search(FAULT, con.text()), 'fault')
        finally:
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
            server.shutdown()
    print('PASS S66: packet data')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc!r}')
