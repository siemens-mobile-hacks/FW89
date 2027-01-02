#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The start after a system update: the apps still missing are fetched once there is a connection.

The phone starts with an approved update (fw89var/updates/pending) and without the Alarm app. The
Store must stay closed while there is no default route, then open by itself, fetch the approved
manifest and the one missing package from a private HTTPS store, and install it.
"""
import argparse
import hashlib
import http.server
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import time
import zlib

from market_update_test import FW89, IMAGES, Fixture, require, run, serve, store_address
from uidemo import ROOT, Phone, emu_ok

sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/appstore')]
import image_files  # noqa: E402
import release  # noqa: E402
import upd89  # noqa: E402

APPSTORE_MAX = 96
LATEST = 10  # seconds of the phone's from the connection to the Store


class Store(Fixture):
    def do_GET(self):
        self.server.fetched.append(self.path)
        super().do_GET()


def inventory(work, image):
    """The manifest and packages of this build as the store serves them: its digest and files."""
    commit, = re.findall(r'#define FW89_BUILD_COMMIT "([^"]+)"',
                         (image / 'cmake/ui/gen/fw89_build.h').read_text())
    core = work / 'core.upd89'
    firmware = image / f'fw89-{image.name}.img'
    if image.name == 'sgold':
        from tools.sgold import update
        update.pack(core, firmware.read_bytes(), commit)
    else:
        upd89.pack(core, 'FW89', commit, '', [], [(upd89.FW_OFFSET, firmware)])
    body = release.generate(image, core, ROOT / 'tools/appstore/updates.toml').read_bytes()
    # A build with local changes has a commit that is no number. Updating the apps alone ignores it.
    body = body.replace(f'"commit":"{commit}"'.encode(), b'"commit":"0123456"')
    body = body.replace(b'"channel":null', b'"channel":"testing"')
    require(b'"channel":"testing"' in body, 'no channel in the manifest')
    digest = hashlib.sha256(body).hexdigest()
    files = {f'/files/{digest}.json': body}
    for package in (work / 'packages').glob('*.pkg89'):
        files[f'/files/{package.name}'] = package.read_bytes()
    return digest, files


def approve(work, digest):
    """sdk/src/update_state.c's struct consent: the apps, streamed straight to flash."""
    data = struct.pack('<65s8sBBx', digest.encode(), b'testing', 2, 0) + bytes(8 * APPSTORE_MAX)
    folder = work / 'data/fw89var/updates'
    folder.mkdir(parents=True)
    (folder / 'pending').write_bytes(struct.pack('<I', zlib.crc32(data)) + data)


def walk(phone, server):
    name = phone.name
    require(emu_ok('wait', name, '--serial', 'fw89_main: bus OK', '--timeout', 120), 'boot failed')
    for cmd, answer in ((f'time set {int(time.time()) + 60}', r'time: set \d+ 0'),
                        # The debug phone's TLS self-test loads its CA in memory for this boot.
                        ('httpd start --tls 8443', r'httpd: listening 127\.0\.0\.1:8443 tls'),
                        ('httpd stop', r'httpd: stopped')):
        require(emu_ok('serial', name, '--send', f'fw89 {cmd}\\r', '--expect', answer,
                       '--timeout', 30), f'no response to {cmd}')
    error = phone.command('test-cfg trace=1 noanim=1 lang=en')
    require(not error, error)
    opened = re.compile(rb'ui: shown market/')
    up = phone.wait(re.compile(rb'Rx SM Activate PDP Context Accept'), 0, 180)
    require(up, 'no mobile data connection')
    require(not opened.search(phone.log.read_bytes()[:up.start()]), 'the Store opened offline')
    require(phone.wait(opened, up.end(), LATEST), f'no Store within {LATEST} s of the connection')
    print('the Store opened by itself once connected', flush=True)
    require(phone.wait(re.compile(rb'store: step finish'), up.end(), 120), 'nothing was installed')
    fetched = [p for p in server.fetched if p.endswith('.pkg89')]
    require(len(fetched) == 1, f'expected the missing package alone, fetched {fetched}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=('el71', 's75'), required=True)
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    name = a.name or f'apps-after-update-{a.board}'
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: no fullflash')
        return 77
    if not a.no_build:
        run(*FW89, 'build', '--board', a.board)
    image = ROOT / 'build' / IMAGES[a.board]
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as folder, \
            http.server.ThreadingHTTPServer(('127.0.0.1', 0), Store) as server:
        work = Path(folder)
        digest, server.files = inventory(work, image)
        server.interrupt = server.broken = False
        server.queries, server.agents, server.fetched = [], set(), []
        approve(work, digest)
        store_address(work, server.server_port)
        packages = [p for p in image_files.default_packages(image / 'packages') if p.stem != 'alarm']
        run(*FW89, 'flash', '--board', a.board, '--base', base, '--no-samples', '--no-default-packages',
            *(arg for p in packages for arg in ('--package', p)),
            '--data-dir', work / 'data', '--out', work / 'flash.bin')
        serve(server, work)
        try:
            require(emu_ok('start', name, '--device', f'siemens-{a.board}', '--flash',
                           work / 'flash.bin', '--serial', '--accessory', 'none'),
                    'emulator start failed')
            try:
                walk(Phone(name, a.board), server)
            finally:
                emu_ok('stop', name)
        finally:
            server.shutdown()
    print(f'PASS {a.board}: the apps of an update are fetched as soon as there is a connection')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (RuntimeError, OSError) as exc:
        sys.exit(f'FAIL apps after update: {exc}')
