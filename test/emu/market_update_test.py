#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Search for and update an installed Alarm from a private HTTPS fixture through the Store's own UI.

EL71 and S66 update directly, which writes the package while it arrives. S75 and SL65 download first.
With --broken the connection is lost for good near the end: the Store says that the app needs to be
installed again, which then works. Alarm is the only package there, so it is written over.
With --cut the update is cancelled while the package's files arrive, which costs the app too. In the next
try the power goes at that point, and the next start removes what is there.
Screenshots and the serial trace stay in build/run/NAME. Use --update-goldens to accept the stable screens.
"""
import argparse
import hashlib
import http.server
import json
import os
from pathlib import Path
import random
import re
import shutil
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
from urllib.parse import parse_qs, urlsplit
import zlib

import numpy as np

from uidemo import ROOT, Phone, boot_screen_gone, emu, emu_golden, emu_ok, screen, shot_below_bar

IMAGES = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176', 's66': 'sgold', 'sl65': 'sgold'}
HOST = '10.0.2.2'  # the emulator's route to host loopback
TLS = ROOT / 'test/fixtures/tls/phone'
FW89 = [sys.executable, 'tools/fw89.py']
PKG = [sys.executable, 'tools/sdk/fw89pkg.py']


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True, stdout=subprocess.DEVNULL)


def alarm(work, image, version):
    """Keep both test versions fixed when the shipping Alarm changes version."""
    elf = work / f'alarm-{version}.elf'
    run(*PKG, 'elf', '--sdk', image / 'sdk', '--name', 'alarm', '--version', version,
        '--kind', 'ui', '--entry', 'fw89_app_alarm', '--firmware', '--title', 'Alarm',
        '-o', elf, image / 'packages/obj/alarm/alarm.o')
    return elf


def catalog(work, image, cut):
    # A compressible resource keeps the transfer small but gives flash writes time to show.
    pkg, resource = work / 'alarm.pkg89', work / 'sample'
    # For a cut it can't be compressed, so the files take longer to arrive than the code.
    resource.write_bytes(random.Random(1).randbytes(128 * 1024) if cut else bytes(range(256)) * 512)
    run(*PKG, 'pkg', '--name', 'alarm', '--version', '1.1', '--title', 'Alarm',
        '--res', f'sample={resource}', '-o', pkg, alarm(work, image, '1.1'))
    manifest = json.loads((ROOT / 'apps/alarm/fw89.json').read_text())
    body = pkg.read_bytes()
    digest = hashlib.sha256(body).hexdigest()
    path = f'/files/{digest}.pkg89'
    app = dict(name='alarm', title='Alarm', version='1.1', icon=manifest['icon'],
               description=manifest['description']['en'], size=len(body), sha256=digest, url=path)
    files = {path: body}
    app['screenshots'] = []
    # The SGOLD listing uses the app's 132x176 previews on both panels.
    panel = '240x320' if image.name == 'sgold2-240x320' else '132x176'
    for file in manifest['screenshots'][panel][:2]:
        data = (ROOT / file).read_bytes()
        url = f'/files/{hashlib.sha256(data).hexdigest()}.png'
        files[url] = data
        app['screenshots'].append(url)
    files['/v1/apps'] = json.dumps(dict(schema=1, total=1, apps=[app])).encode()
    return files


class Fixture(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.server.agents.add(self.headers.get('User-Agent'))
        url = urlsplit(self.path)
        if url.path == '/v1/apps' and parse_qs(url.query).get('limit') != ['25']:
            self.send_error(400)
            return
        if url.path not in self.server.files:
            self.send_error(404)
            return
        body = self.server.files[url.path]
        if url.path == '/v1/apps':
            query = parse_qs(url.query).get('q', [''])[0]
            self.server.queries.append(query)
            if query.casefold() not in 'alarm':
                body = b'{"schema":1,"apps":[],"total":0}'
        length = len(body)
        if self.server.broken and url.path.endswith('.pkg89'):
            if 'Range' in self.headers:
                self.send_error(404)
                return
            self.send_response(200)
            body = body[:length * 97 // 100]
        elif self.server.interrupt and url.path.endswith('.pkg89'):
            cut = length * 97 // 100
            if 'Range' not in self.headers:
                self.send_response(200)
                body = body[:cut]
            elif self.headers['Range'] == f'bytes={cut}-':
                self.server.resumed = True
                self.send_response(206)
                self.send_header('Content-Range', f'bytes {cut}-{length - 1}/{length}')
                body = body[cut:]
                length = len(body)
            else:
                self.send_error(416)
                return
        else:
            self.send_response(200)
        self.send_header('Content-Length', str(length))
        self.end_headers()
        # Separate TLS records let the download meter advance before the last read.
        # A package comes slowly, so that the phone has a speed and a time left to show.
        for i in range(0, len(body), 1024):
            self.wfile.write(body[i:i + 1024])
            if url.path.endswith('.pkg89'):
                time.sleep(0.1)


def serve(server, work):
    # The phone's test certificate names 127.0.0.1. Sign a leaf for the guest-visible
    # loopback address with the same test CA, without changing any checked-in fixture.
    key, cert = TLS / 'server.key', work / 'server.pem'
    ext = work / 'server.ext'
    ext.write_text(f'subjectAltName=IP:{HOST}\nextendedKeyUsage=serverAuth\n')
    run('openssl', 'req', '-new', '-key', key, '-subj', '/CN=Store test', '-out', work / 'req')
    run('openssl', 'x509', '-req', '-in', work / 'req', '-CA', TLS / 'ca.pem', '-CAkey',
        TLS / 'ca.key', '-set_serial', '2', '-extfile', ext, '-out', cert)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    server.socket = ctx.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()


def store_address(work, port):
    # lib/settings' single string record for the Store URL.
    url = f'https://{HOST}:{port}'.encode()
    data = b'FWST' + struct.pack('<BBHHH', 1, 0, 1, 1, 0) + struct.pack('<HBBH', 1, 3, 0, len(url)) + url
    settings = work / 'data/fw89var/settings'
    settings.mkdir(parents=True)
    (settings / 'app-market').write_bytes(data + struct.pack('<I', zlib.crc32(data)))


def flash(work, image, board, base, port, alone):
    store_address(work, port)
    packages = [alarm(work, image, '1.0')]
    # Alone it has no larger neighbour to be written beside.
    for name in () if alone else ('calculator', 'calendar', 'camera', 'converter', 'countdown', 'date_calc', 'notes'):
        packages.append(image / f'packages/{name}.elf')
    if image.name == 'sgold':
        # S66 and SL65 share layout A. Their /data is a stock FFS split over two spans.
        from sgold_audio import with_files
        from tools import fw89
        from tools.sgold.full import package
        firmware = image / 'fw89-sgold.img'
        stock = with_files(work, Path(base).read_bytes(), work / 'data')
        package(board, bytes(stock), firmware.read_bytes(), work / 'flash.bin')
        fw89.write_sgold_apps(firmware, work / 'flash.bin', None, packages)
        return
    run(*FW89, 'flash', '--board', board, '--base', base, '--no-samples', '--no-default-packages',
        *(arg for path in packages for arg in ('--package', path)),
        '--data-dir', work / 'data', '--out', work / 'flash.bin')


def progress(phone, step, update):
    """Require the live bar to advance. Compare the dialog except the moving values. A download is
    compared late, when its speed and the time left are in the stage's place."""
    out = phone.log.parent / f'market-{step}.png'
    golden = emu_golden(phone.board, out.name)
    # The square layout has no status bar and fits the dialog more tightly.
    # Compare the title, app name and softkeys while the meter and counts move.
    bounds = {
        (320, 240): (17, 150, 160, 180, 196),
        (176, 132): (11, 82, 88, 104, 116),
        (130, 130): (11, 59, 64, 78, 89),
    }
    first = None
    deadline = emu.PhoneDeadline(phone.name, 60)
    while not deadline.expired():
        emu.shot(phone.name, out)
        actual = screen.load_rgb(out)
        x, y, counts, size, bottom = bounds[actual.shape[:2]]
        row = actual[y, x:-x]
        filled = np.all(row == (255, 105, 57), axis=1).sum()
        if not 0 < filled < len(row):
            if step == 'downloading':
                emu.phone_sleep(phone.name, 0.25)
            continue
        if first is None or filled < first:  # the last frame may be the step before, at 100 %
            first = filled
        if filled > first and filled >= len(row) * (2 if step == 'downloading' else 1) // 3:
            break
    else:
        raise RuntimeError(f'{step} meter did not advance')
    print(f'{step}: {first} to {filled} of {len(row)} pixels', flush=True)
    mask = np.zeros(actual.shape[:2], dtype=bool)
    mask[y - 1:y + 3, x:-x] = True
    mask[counts:size, x:-x] = True
    if step == 'downloading':
        mask[size:bottom, x:-x] = True
    # The moving fields must still contain a stage on the left and a percentage on the right.
    ink = np.all(actual[counts:size] == (165, 170, 181), axis=2)
    require(ink[:, x:actual.shape[1] // 2].any() and ink[:, -4 * x:-x].any(),
            f'{step} missing stage or percentage')
    if update:
        shutil.copyfile(out, golden)
        return
    result = screen.below_status(actual, screen.load_rgb(golden), mask)
    if not result.ok:
        if result.diff is not None:
            screen.save_png(result.diff, out.with_suffix('.diff.png'))
        raise RuntimeError(f'{step}: {result.message}')


def online(phone):
    """Waits for the start, sets the phone up for screenshots and the test's CA, and for mobile data."""
    name = phone.name

    def command(cmd, answer):
        at = phone.size()
        emu.serial_send(name, f'fw89 {cmd}\r'.encode())
        require(phone.wait(re.compile(answer), at), f'no response to {cmd}')

    boot = 'fw89_main: ui 0' if IMAGES[phone.board] == 'sgold' else 'fw89_main: bus OK'
    require(emu_ok('wait', name, '--serial', boot, '--timeout', 120)
            and boot_screen_gone(name), 'boot failed')
    error = phone.command('test-cfg trace=1 noanim=1 hold=1 clock=14:41 lang=en theme=dark')
    require(not error, error)
    command(f'time set {int(time.time()) + 60}', rb'time: set \d+ 0')
    # The debug phone's TLS self-test loads its CA in memory for this boot.
    command('httpd start --tls 8443', rb'httpd: listening 127\.0\.0\.1:8443 tls')
    command('httpd stop', rb'httpd: stopped')
    for _ in range(20):
        command('net status', rb'net: OK')
        if re.search(rb'net: if fw89tun0 (?!0\.0\.0\.0)\S+ RUNNING', phone.log.read_bytes()):
            break
        emu.phone_sleep(name, 3)
    else:
        raise RuntimeError('no mobile data connection')


def walk(phone, update, server):
    name = phone.name
    out = phone.log.parent
    queries = server.queries

    def command(cmd, answer):
        at = phone.size()
        emu.serial_send(name, f'fw89 {cmd}\r'.encode())
        require(phone.wait(re.compile(answer), at), f'no response to {cmd}')

    def wait(path, at):
        pattern = re.compile(rb'ui: shown market/market' + re.escape(path.encode()) + rb' keys ')
        require(phone.wait(pattern, at, 120), f'did not reach market{path}')

    def key(button, path):
        at = phone.size()
        error = phone.key(button)
        require(not error, error)
        wait(path, at)
        return at

    def detail():
        at = key('center', '-detail')
        for _ in range(2):
            done = phone.wait(re.compile(rb'fetch: timeline .*?\(err 0\)'), at, 90)
            require(done, 'no thumbnail response')
            at = done.end()
        wait('-detail', at)
        emu.phone_sleep(name, 0.5)

    def shot(step):
        if server.cut or (server.broken_run and 'broken' not in step):
            return
        result = out / f'market-{step}.png'
        error = shot_below_bar(name, result, emu_golden(phone.board, result.name), update)
        require(not error, error)

    online(phone)
    error = phone.command('app-open market')
    require(not error, error)
    key('center', '-list')
    shot('all-installed')
    key('right', '-list')

    def search(button, expected):
        at = key(button, '-list+progress')
        done = phone.wait(re.compile(rb'fetch: timeline .*?\(err 0\)'), at, 90)
        require(done, 'no search response')
        wait('-list', done.end())
        require(queries[-1] == expected, f'expected search for {expected!r}, got {queries[-1]!r}')

    key('soft_left', '-list+sheet')
    key('center', '-search')
    key('2', '-search')
    shot('search-editor')
    search('soft_left', 'A')
    shot('search-results')
    key('left', '-list')
    shot('search-empty')
    key('right', '-list')
    key('soft_left', '-list+sheet')
    key('center', '-search')
    # The editor keeps the query. Alternating keys enter 16 characters without
    # relying on a multi-tap timeout. The old editor stopped at 14.
    for digit in '323232323232323':
        key(digit, '-search')
    search('center', 'A' + 'da' * 7 + 'd')
    shot('search-long')
    before = len(queries)
    key('soft_right', '-list')
    require(len(queries) == before, 'Back reloaded the catalog')
    key('soft_left', '-list+sheet')
    key('down', '-list+sheet')
    search('center', '')
    require(len(queries) == before + 1, 'Refresh did not reload the catalog')
    shot('available-update')
    key('down', '-list')
    shot('update-indicator')
    key('up', '-list')
    detail()
    shot('update')
    key('soft_left', '-detail+sheet')
    key('down', '-detail+sheet')  # Run precedes the install methods
    staged = phone.board in ('s75', 'sl65')
    if staged:
        key('down', '-detail+sheet')
    shot('method')
    at = key('center', '-detail+progress')
    # No key but Cancel and END acts on the screen under a transfer.
    for button in ('center', 'soft_left', 'left'):
        key(button, '-detail+progress')
    if staged:
        progress(phone, 'downloading', update)
        wait('-detail+dialog', at)
        shot('confirm')
        at = key('soft_left', '-detail+progress')
        if phone.board == 's75':
            error = phone.key('app_switcher')
            require(not error and phone.path == 'switcher', error or f'installer: {phone.path}')
            key('soft_right', '-detail+progress')
        progress(phone, 'updating', update)
    elif server.cut:
        written = phone.wait(re.compile(rb'store: step write \d+ ms'), at, 90)
        require(written, 'nothing was written')
        emu.phone_sleep(name, 1)  # the code is there, its files not yet
        at = key('soft_right', '-detail+error')
        broke = re.compile(rb'store: alarm was not updated and can no longer be used.*\(-\d+\)')
        require(phone.wait(broke, at, 30), 'Cancel did not end it')
        key('soft_right', '-detail')
        key('soft_left', '-detail+sheet')
        at = key('center', '-detail+progress')
        require(phone.wait(re.compile(rb'store: step write \d+ ms'), at, 90), 'nothing was written again')
        emu.phone_sleep(name, 2)
        require(not phone.wait(re.compile(rb'store: alarm'), at, 0), 'the install ended before the cut')
        return
    elif not server.broken:
        progress(phone, 'streaming', update)
    if not staged:
        written = phone.wait(re.compile(rb'store: step check \d+ ms'), at, 90)
        done = phone.wait(re.compile(rb'fetch: timeline '), at, 90)
        require(written and done and written.start() < done.start(),
                'nothing was written while the package arrived')
    if server.broken:
        broke = re.compile(rb'store: alarm was not updated and can no longer be used.*\(-\d+\)')
        require(phone.wait(broke, at, 90), 'no failure')
        wait('-detail+error', at)
        shot('broken')
        server.broken = False
        key('soft_right', '-detail')
        key('soft_left', '-detail+sheet')
        shot('broken-options')
        at = key('center', '-detail+progress')
        require(phone.wait(re.compile(rb'store: alarm installed \(0\)'), at, 120), 'no second install')
        wait('-detail+dialog', at)
        at = phone.size()
        error = phone.key('soft_left')  # Run it now
        require(not error, error)
        require(phone.wait(re.compile(rb'ui: shown alarm/alarm keys '), at), 'the app does not run')
        return
    require(phone.wait(re.compile(rb'store: alarm updated \(0\)'), at, 90), 'installer failed')
    wait('-list+toast', at)
    shot('updated')
    at = phone.size()
    command('test-cfg hold=0', rb'test-cfg: OK')
    wait('-list', at)
    shot('updated-list')
    command('test-cfg hold=1', rb'test-cfg: OK')
    detail()
    shot('updated-detail')
    key('soft_left', '-detail+sheet')
    shot('current-options')
    at = phone.size()
    error = phone.key('center')  # Run the updated app
    require(not error, error)
    require(phone.wait(re.compile(rb'ui: shown alarm/alarm keys '), at), 'Run did not open Alarm')


def after_cut(name, board, work):
    shutil.copyfile(ROOT / 'build/run' / name / 'serial.log', ROOT / f'build/run/{name}-cut.log')
    for n, lines in ((1, 1), (2, 0)):
        shutil.copyfile(ROOT / 'build/run' / name / 'flash.bin', work / 'cut.bin')
        require(emu_ok('start', name, '--device', f'siemens-{board}', '--flash', work / 'cut.bin',
                       '--serial', '--rw', '--accessory', 'none'), 'emulator start failed')
        try:
            phone = Phone(name, board)
            require(emu_ok('wait', name, '--serial', 'fw89_main: (ui 0|bus OK)', '--timeout', 120),
                    'boot failed')
            emu.phone_sleep(name, 3)
            log = phone.log.read_text(errors='replace')
            require(len(re.findall('store: alarm was installed in part: alarm uninstalled', log)) == lines,
                    f'start {n}: a part of Alarm was ' + ('not removed' if lines else 'there again'))
        finally:
            emu_ok('stop', name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=IMAGES, required=True)
    parser.add_argument('--name')
    parser.add_argument('--broken', action='store_true')
    parser.add_argument('--cut', action='store_true')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--update-goldens', action='store_true')
    a = parser.parse_args()
    name = a.name or f'market-update-{a.board}'
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: no fullflash')
        return 77
    if not a.no_build:
        run(*FW89, 'build', '--board', 'sgold' if IMAGES[a.board] == 'sgold' else a.board)
    image = ROOT / 'build' / IMAGES[a.board]
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as folder, \
            http.server.ThreadingHTTPServer(('127.0.0.1', 0), Fixture) as server:
        work = Path(folder)
        server.files = catalog(work, image, a.cut)
        server.interrupt = a.board == 'el71' and not (a.broken or a.cut)
        server.broken = server.broken_run = a.broken
        server.cut = a.cut
        server.resumed = False
        server.queries = []
        server.agents = set()
        flash(work, image, a.board, base, server.server_port, a.broken or a.cut)
        serve(server, work)
        try:
            require(emu_ok('start', name, '--device', f'siemens-{a.board}', '--flash', work / 'flash.bin',
                           '--serial', '--accessory', 'none', *(['--rw'] if a.cut else [])), 'emulator start failed')
            try:
                walk(Phone(name, a.board), a.update_goldens, server)
                require(not server.interrupt or server.resumed, 'package did not resume at 97%')
                agent, = server.agents
                require(re.fullmatch(rf'FW89/[0-9a-f]{{7,}}\+? \({a.board.upper()}\)', agent),
                        f'user agent {agent!r}')
                print(f'user agent: {agent}', flush=True)
            finally:
                emu_ok('stop', name)
            if a.cut:
                after_cut(name, a.board, work)
        finally:
            server.shutdown()
    print(f'PASS {a.board}: Alarm updated through the Store')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (RuntimeError, OSError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL market update: {exc}')
