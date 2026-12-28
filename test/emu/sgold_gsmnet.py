# SPDX-License-Identifier: MIT
"""An emulated phone on the Osmocom network, for the sgold_gsmnet_*.py tests and gsmnet_phone.py (doc/gsm.md)."""
import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from sgold_shell import command, Console, EMU, ROOT, require, run, wait
SIEGSM = ROOT / 'third_party/siegsm'
sys.path[:0] = [str(ROOT), str(ROOT / 'tools/emu'), str(SIEGSM / 'test/emu'), str(SIEGSM / 'tools'),
                str(ROOT / 'tools/re')]
import gsmnet_call  # noqa: E402
import gsmnet_pair  # noqa: E402
from stock_accessory import device_of  # noqa: E402
from tools.sgold.full import package  # noqa: E402

SGOLD2 = ('el71', 'e71', 's75', 's68', 'c81')


def options(doc):
    parser = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', choices=['s66'], default='s66')
    parser.add_argument('--phone', default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    return parser


def shutdowns():
    """How often osmo-bts-trx gave up because the emulated air was late."""
    return sum(log.read_text(errors='replace').count('Shutting down BTS, exit')
               for log in (ROOT / 'build/gsmnet/logs').glob('bts*.log'))


def steady(con, step, endpoint=None, tries=6):
    """STEP's result. On a loaded host the base station shuts down now and then (doc/emu-gaps/
    2026-12-16-gsm-trx-clock-skew.md) and starts again: only then a failed STEP is repeated, on a phone that has
    registered anew."""
    for left in reversed(range(tries)):
        before = shutdowns()
        try:
            return step()
        except (ValueError, gsmnet_pair.Failure) as exc:
            if shutdowns() == before or not left:
                raise
            print(f'the base station gave up on a loaded host; again after: {str(exc)[:80]}', flush=True)
        if endpoint and endpoint.ref is not None:
            endpoint.released.wait(60)
            endpoint.new_call()
        for state in ('off', 'on'):
            at = len(con.text())
            command(con, f'radio {state}', rf'radio: {state} 0', 60)
        wait(con, r'telephony: registered [^\r\n]* signal [1-9]', at, 400)


@contextmanager
def phone_on_network(a, *net_options, prepare=lambda flash: None, started=lambda: None, stopping=lambda: None,
                     device='', emu_options=(), ready=lambda: None):
    """The console of the registered phone. `prepare` gets the flash copy, `started` runs once the network is up,
    `ready` once it has the subscriber, `stopping` before it goes."""
    base = os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base or not shutil.which('osmo-bsc') or not shutil.which('osmo-bts-trx'):
        print(f'skipped: needs FW89_FULLFLASH_{a.phone.upper()} and the Osmocom programs (doc/gsm-test-network.md)')
        sys.exit(77)
    sgold = a.phone not in SGOLD2
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176' if sgold else a.phone, '--debug')
    up = running = False
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        if sgold:
            flash = Path(directory) / 'flash.bin'
            image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
            package(a.phone, Path(base).read_bytes(), image, flash)
        else:
            flash = gsmnet_pair.flash_for(a.phone, a.name)
        prepare(flash)
        require(gsmnet_call.net('status').returncode, 'the Osmocom network runs already')
        r = gsmnet_call.net('start', '--cells', '1', *net_options)
        require(r.returncode == 0, 'the Osmocom network did not start: ' + r.stdout[-200:])
        try:
            started()
            up = True
            require(gsmnet_call.net('subscriber', gsmnet_call.IMSI).returncode == 0, 'no subscriber')
            ready()
            con = Console(a.name)
            run(*EMU, 'start', a.name, '--device', device_of(a.phone, directory) + device, '--flash', flash, '--rw',
                '--serial', *(['--accessory', 'none'] if sgold else []), '--gsm', 'trxmux', '--sim-imsi', gsmnet_call.IMSI, *emu_options)
            running = True
            wait(con, r'telephony: registered [^\r\n]* signal [1-9]', timeout=400)
            yield con
        finally:
            if running:
                subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
            try:
                if up:
                    stopping()
            finally:
                gsmnet_call.net('stop')
