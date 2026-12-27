# SPDX-License-Identifier: MIT
"""An emulated SGOLD phone on the Osmocom network, for the sgold_gsmnet_*.py tests (doc/gsm.md)."""
import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from sgold_shell import Console, EMU, ROOT, require, run, wait
SIEGSM = ROOT / 'third_party/siegsm'
sys.path[:0] = [str(ROOT), str(ROOT / 'tools/emu'), str(SIEGSM / 'test/emu'), str(SIEGSM / 'tools')]
import gsmnet_call  # noqa: E402
from tools.sgold.full import package  # noqa: E402


def options(doc):
    parser = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', choices=['s66'], default='s66')
    parser.add_argument('--phone', default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    return parser


@contextmanager
def phone_on_network(a, *net_options, prepare=lambda flash: None, started=lambda: None, stopping=lambda: None,
                     device='', emu_options=()):
    """The console of the registered phone. `prepare` gets the flash copy, `started` runs once the network is up,
    `stopping` before it goes."""
    base = os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base or not shutil.which('osmo-bsc') or not shutil.which('osmo-bts-trx'):
        print(f'skipped: needs FW89_FULLFLASH_{a.phone.upper()} and the Osmocom programs (doc/gsm-test-network.md)')
        sys.exit(77)
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
    require(gsmnet_call.net('status').returncode, 'the Osmocom network runs already')
    r = gsmnet_call.net('start', '--cells', '1', *net_options)
    require(r.returncode == 0, 'the Osmocom network did not start: ' + r.stdout[-200:])
    ready = running = False
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash = Path(directory) / 'flash.bin'
        package(a.phone, Path(base).read_bytes(), image, flash)
        prepare(flash)
        try:
            started()
            ready = True
            require(gsmnet_call.net('subscriber', gsmnet_call.IMSI).returncode == 0, 'no subscriber')
            con = Console(a.name)
            run(*EMU, 'start', a.name, '--device', f'siemens-{a.phone}{device}', '--flash', flash, '--rw',
                '--serial', '--accessory', 'none', '--gsm', 'trxmux', '--sim-imsi', gsmnet_call.IMSI, *emu_options)
            running = True
            wait(con, r'telephony: registered 001-01 signal [1-9]', timeout=400)
            yield con
        finally:
            if running:
                subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
            try:
                if ready:
                    stopping()
            finally:
                gsmnet_call.net('stop')
