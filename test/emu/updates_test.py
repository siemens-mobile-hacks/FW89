#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The Store's Updates screens: the channel, an update that was found, the two build lists and one
build, then the apps alone updated from the testing channel.

The phone lacks the Alarm app. A private HTTPS store offers this build under another commit, so
there is firmware and one app to update. Screenshots and the serial trace stay in build/run/NAME.
Use --update-goldens to accept the screens.
"""
import argparse
import hashlib
import http.server
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from apps_after_update_test import Store, inventory
from market_update_test import FW89, HOST, IMAGES, online, require, run, serve, store_address
from uidemo import ROOT, Phone, emu, emu_golden, emu_ok, shot_below_bar

sys.path[:0] = [str(ROOT / 'tools')]
import image_files  # noqa: E402

OFFERED, OLDER = '0123456', '89abcde'


def builds(model, rows):
    """A history.json. The last row also has a matching set of apps."""
    def row(release, commit, bundle):
        item = dict(name='FW89', release=release, version=commit, title='FW89', size=3565158,
                    description='', build='', models=[model], url=f'/files/{commit}.upd89',
                    sha256=hashlib.sha256(commit.encode()).hexdigest())
        if bundle:
            item['apps'] = dict(name='apps', title='Apps', version=commit, size=5138022,
                                url=f'/files/{commit}.pkg89', sha256='a' * 64)
        return item
    return [row(*r) for r in rows]


def store(work, image, board):
    """What the store serves. The testing channel's update has this build's contents."""
    digest, files = inventory(work, image)
    release = files[f'/files/{digest}.json']
    platform, model = IMAGES[board], board
    files[f'/v1/{platform}/testing/release.json'] = release
    exports = json.loads(release)['firmware']['exportsSha256']
    files[f'/files/{exports}.exports.json'] = (work / 'core.exports.json').read_bytes()
    files[f'/v1/{platform}/channels.json'] = json.dumps(dict(
        schema=1, channels={model: ['stable', 'testing', 'testing-plan']},
        releases=dict(stable={OLDER: '0.1.0'}, testing={OFFERED: '2027-01-02-01'}))).encode()
    for channel, rows in (('stable', [('0.1.0', OLDER, True)]),
                          ('testing', [('2027-01-02-01', OFFERED, False),
                                       ('2026-12-30-01', 'fedcba9', True)])):
        updates = builds(model, rows)
        for u in updates:
            u['build'] = platform
        files[f'/v1/{platform}/{channel}/history.json'] = json.dumps(
            dict(schema=1, updates=updates)).encode()
    return files


def flash(work, image, board, base, port):
    """This build without the Alarm app."""
    store_address(work, port)
    packages = [p for p in image_files.default_packages(image / 'packages') if p.stem != 'alarm']
    if image.name == 'sgold':
        from sgold_audio import with_files
        from tools import fw89
        from tools.sgold.full import package
        firmware = image / 'fw89-sgold.img'
        stock = with_files(work, Path(base).read_bytes(), work / 'data')
        package(board, bytes(stock), firmware.read_bytes(), work / 'flash.bin')
        fw89.write_sgold_apps(firmware, work / 'flash.bin', None, packages)
        return
    run(*FW89, 'flash', '--board', board, '--base', base, '--no-samples', '--no-default-packages',
        *(arg for p in packages for arg in ('--package', p)),
        '--data-dir', work / 'data', '--out', work / 'flash.bin')


class Walk:
    def __init__(self, phone, update):
        self.phone, self.update = phone, update

    def wait(self, path, at, timeout=90):
        pattern = re.compile(rb'ui: shown market/' + re.escape(path.encode()) + rb' keys ')
        found = self.phone.wait(pattern, at, timeout)
        require(found, f'did not reach {path}')
        return found.end()

    def key(self, button, path):
        at = self.phone.size()
        error = self.phone.key(button)
        require(not error, error)
        return self.wait(path, at)

    def shot(self, step, frame=False):
        """frame: for a screen with this build's commit in it."""
        name = f'updates-{step}.png'
        error = shot_below_bar(self.phone.name, self.phone.log.parent / name,
                               emu_golden(self.phone.board, name), self.update, frame)
        require(not error, error)


def walk(phone, server, update):
    w = Walk(phone, update)
    online(phone)
    error = phone.command('app-open market')
    require(not error, error)
    at = phone.size()
    for _ in range(3):
        w.key('down', 'market')
    w.key('center', 'market-updates')
    require(phone.wait(re.compile(rb'fetch: timeline .*?\(err 0\)'), at), 'the names were not fetched')
    w.shot('main', frame=True)
    w.key('down', 'market-updates')
    w.key('center', 'market-choice')
    w.key('down', 'market-choice')
    w.shot('channel')
    w.key('center', 'market-updates')
    w.key('up', 'market-updates')
    w.key('center', 'market-release')
    w.shot('found', frame=True)
    w.key('down', 'market-release')
    w.key('center', 'market-choice')
    w.shot('what')
    w.key('down', 'market-choice')
    w.key('down', 'market-choice')
    w.key('center', 'market-release')
    w.key('down', 'market-release')
    w.key('center', 'market-choice')
    w.shot('how')
    w.key('soft_right', 'market-release')
    w.shot('apps', frame=True)
    w.key('soft_right', 'market-updates')
    for _ in range(2):
        w.key('down', 'market-updates')
    w.key('center', 'market-list')
    w.shot('testing')
    w.key('left', 'market-list')
    w.shot('stable')
    w.key('center', 'market-detail')
    w.shot('build', frame=True)
    w.key('soft_right', 'market-list')
    w.key('soft_right', 'market-updates')
    # The channel outlives the Store.
    for path in ('market', None):
        error = phone.key('soft_right')
        require(not error and (not path or phone.path == f'market/{path}'), error or phone.path)
    error = phone.command('app-open market')
    require(not error, error)
    for _ in range(3):
        w.key('down', 'market')
    w.key('center', 'market-updates')
    w.key('center', 'market-release')
    require([p for p in server.fetched if p.endswith('release.json')]
            == [f'/v1/{IMAGES[phone.board]}/testing/release.json'] * 2, f'fetched {server.fetched}')
    w.key('down', 'market-release')
    w.key('center', 'market-choice')
    w.key('down', 'market-choice')
    w.key('down', 'market-choice')
    w.key('center', 'market-release')
    w.key('up', 'market-release')
    at = phone.size()
    error = phone.key('center')
    require(not error, error)
    require(phone.wait(re.compile(rb'store: step finish'), at, 180), 'the apps were not updated')
    w.wait('market-release+dialog', at)
    w.shot('complete')
    fetched = [p for p in server.fetched if p.endswith('.pkg89')]
    require(len(fetched) == 1, f'expected the missing package alone, fetched {fetched}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=IMAGES, required=True)
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--update-goldens', action='store_true')
    a = parser.parse_args()
    name = a.name or f'updates-{a.board}'
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: no fullflash')
        return 77
    if not a.no_build:
        run(*FW89, 'build', '--board', 'sgold' if IMAGES[a.board] == 'sgold' else a.board)
    image = ROOT / 'build' / IMAGES[a.board]
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as folder, \
            http.server.ThreadingHTTPServer(('127.0.0.1', 0), Store) as server:
        work = Path(folder)
        server.files = store(work, image, a.board)
        server.interrupt = False
        server.queries, server.agents, server.fetched = [], set(), []
        flash(work, image, a.board, base, server.server_port)
        serve(server, work)
        try:
            require(emu_ok('start', name, '--device', f'siemens-{a.board}', '--flash',
                           work / 'flash.bin', '--serial', '--accessory', 'none'),
                    'emulator start failed')
            try:
                walk(Phone(name, a.board), server, a.update_goldens)
            finally:
                emu_ok('stop', name)
        finally:
            server.shutdown()
    print(f'PASS {a.board}: the Updates screens, and the apps updated from the testing channel')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (RuntimeError, OSError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL updates: {exc}')
