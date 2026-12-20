#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Give a pipod EL71 emulator one session with a dedicated RTL8761BU.

Run 'python3 -I tools/emu/bt_radio.py host' as the desktop user on Linux.
The guest runs 'python3 tools/emu/bt_radio.py guest' and connects emu.py
with --bt-socket tmp/bt-radio.sock -- -global brf6150.external-radio=on.
Requires Python 3.13+ with TLS PSK, bluez-utils on the host, and a shared
worktree. The worktree must be trusted. No USB/IP or guest kernel changes.
"""
import argparse
import contextlib
import fcntl
import os
from pathlib import Path
import re
import secrets
import select
import signal
import socket
import ssl
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
TMP = ROOT / 'tmp'
SESSION = TMP / 'bt-radio.session'
SOCKET = TMP / 'bt-radio.sock'
IDENTITY = 'fw89-radio'
MGMT = '/usr/bin/btmgmt'
PROXY = '/usr/bin/btproxy'


def adapter():
    matches = []
    for hci in Path('/sys/class/bluetooth').glob('hci[0-9]*'):
        if not re.fullmatch(r'hci\d+', hci.name):
            continue
        for dev in hci.resolve().parents:
            if (dev / 'idVendor').exists() and (dev / 'idProduct').exists():
                ids = ':'.join((dev / k).read_text().strip() for k in ('idVendor', 'idProduct'))
                if ids == '0bda:8771':
                    matches.append((hci.name, dev.name))
                break
    if len(matches) != 1:
        raise RuntimeError(f'Expected one Realtek 0bda:8771 adapter, found {len(matches)}')
    return matches[0]


def mgmt(name, *args):
    return subprocess.check_output(['/usr/bin/sudo', MGMT, '-i', name[3:], *args],
                                   text=True, env={**os.environ, 'LC_ALL': 'C'})


@contextlib.contextmanager
def real_radio(duration='20m'):
    name, port = adapter()
    print(f'Reserving {name} (USB {port}) for FW89.', flush=True)
    info = mgmt(name, 'info')
    settings = re.search(r'current settings:([^\n]*)', info)
    if not settings:
        raise RuntimeError('Cannot read adapter power state from btmgmt')
    powered = 'powered' in settings[1].split()
    with tempfile.TemporaryDirectory(prefix='fw89-radio-', dir='/tmp') as private:
        path = Path(private) / 'hci'
        if adapter() != (name, port):
            raise RuntimeError('Adapter changed. Run the helper again.')
        try:
            if powered:
                mgmt(name, 'power', 'off')
            # Only packaged BlueZ tools run as root. The socket is inside a
            # private directory since btproxy itself makes it world writable.
            with subprocess.Popen(['/usr/bin/sudo', '/usr/bin/timeout', '--foreground',
                                   duration, PROXY, '-i', name, f'--unix={path}']) as proc:
                try:
                    for _ in range(100):
                        if proc.poll() is not None:
                            raise RuntimeError('btproxy exited during startup')
                        if path.exists():
                            break
                        time.sleep(0.05)
                    with socket.socket(socket.AF_UNIX) as radio:
                        radio.connect(str(path))
                        if select.select([radio], [], [], 0.3)[0] and not radio.recv(1, socket.MSG_PEEK):
                            raise RuntimeError('btproxy could not acquire the adapter')
                        print('Radio attached. Keep this window open. Ctrl+C releases it.', flush=True)
                        yield radio
                finally:
                    if proc.poll() is None:
                        proc.terminate()
        finally:
            print('Releasing the adapter to Linux.', flush=True)
            if powered:
                for _ in range(25):
                    try:
                        current, usb = adapter()
                        if usb == port:
                            mgmt(current, 'power', 'on')
                            print('Restored Bluetooth power.', flush=True)
                            break
                    except (OSError, RuntimeError, subprocess.CalledProcessError):
                        pass
                    time.sleep(0.2)
                else:
                    print('Check Bluetooth power in KDE after the controller comes back.')


def tls_context(key, server):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER if server else ssl.PROTOCOL_TLS_CLIENT)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    if server:
        ctx.num_tickets = 0
        ctx.set_psk_server_callback(lambda identity: key if identity == IDENTITY else b'')
    else:
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE  # The one-time PSK authenticates both endpoints.
        ctx.set_psk_client_callback(lambda hint: (IDENTITY, key))
    return ctx


def relay(tls, local):
    # Both endpoints are H4 byte streams. Do not log payloads, PINs or keys.
    tls.settimeout(10)
    local.settimeout(10)
    while True:
        ready = [tls] if tls.pending() else select.select([tls, local], [], [])[0]
        for src in ready:
            data = src.recv(32768)
            if not data:
                return
            (local if src is tls else tls).sendall(data)


def reset_controller(tls):
    """Finish a previous guest's ACL before attaching another BRF6150."""
    deadline = time.monotonic() + 6

    def read(size):
        data = bytearray()
        while len(data) < size:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError('Controller reset timed out')
            tls.settimeout(remaining)
            chunk = tls.recv(size - len(data))
            if not chunk:
                raise ConnectionError('Radio closed during reset')
            data.extend(chunk)
        return data

    tls.sendall(bytes.fromhex('01 03 0c 00'))
    while True:
        kind = read(1)[0]
        if kind == 4:
            event, size = read(2)
            data = read(size)
            if event == 14 and data[1:3] == b'\x03\x0c':
                if data[3:] != b'\0':
                    raise RuntimeError('Controller rejected reset')
                return
        elif kind == 2:
            read(int.from_bytes(read(4)[2:], 'little'))
        elif kind == 3:
            read(read(3)[2])
        else:
            raise RuntimeError('Invalid H4 frame while resetting controller')


def serve(controller, wait=180):
    key = secrets.token_bytes(32)
    ctx = tls_context(key, True)
    with socket.socket() as listener:
        listener.bind(('127.0.0.1', 0))
        listener.listen(1)
        listener.settimeout(wait)
        port = listener.getsockname()[1]
        with tempfile.NamedTemporaryFile(dir=TMP, delete=False) as f:
            f.write(f'{port} {key.hex()}\n'.encode())
        Path(f.name).replace(SESSION)
        print(f'Waiting for pipod on localhost (up to {wait // 60} minutes)...', flush=True)
        try:
            conn, _ = listener.accept()
            with conn:
                conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                conn.settimeout(10)
                with ctx.wrap_socket(conn, server_side=True) as tls:
                    listener.close()
                    SESSION.unlink(missing_ok=True)
                    with controller() as radio:
                        tls.sendall(b'OK')
                        relay(tls, radio)
        finally:
            SESSION.unlink(missing_ok=True)


@contextlib.contextmanager
def emulator(flash, name):
    if not flash:
        yield
        return
    cmd = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    if (ROOT / 'build/run' / name).exists():
        raise RuntimeError(f'Choose a fresh run name, {name} already exists')
    subprocess.run([*cmd, 'start', name, '--device', 'siemens-el71',
                    '--flash', str(flash), '--serial', '--gsm', 'off',
                    '--bt-socket', str(SOCKET), '--', '-global', 'brf6150.external-radio=on'],
                   check=True)
    try:
        yield
    finally:
        subprocess.run([*cmd, 'stop', name], check=False)


def guest(host='host.docker.internal', flash=None, name=None):
    print('Waiting for Manjaro to start the radio helper...', flush=True)
    deadline = time.monotonic() + 1200
    while not SESSION.exists():
        if time.monotonic() > deadline:
            raise TimeoutError('Host helper did not start in 20 minutes')
        time.sleep(0.25)
    port, key = SESSION.read_text().split()
    ctx = tls_context(bytes.fromhex(key), False)
    with socket.create_connection((host, int(port)), 10) as conn:
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        with ctx.wrap_socket(conn, server_hostname=host) as tls:
            if tls.getpeercert(binary_form=True):
                raise RuntimeError('Expected a PSK-only connection')
            tls.settimeout(90)
            if tls.recv(1) != b'O' or tls.recv(1) != b'K':
                raise RuntimeError('Manjaro could not attach the controller')
            reset_controller(tls)
            with socket.socket(socket.AF_UNIX) as listener:
                listener.bind(str(SOCKET))
                try:
                    listener.listen(1)
                    listener.settimeout(120)
                    print(f'Radio ready at {SOCKET}', flush=True)
                    with emulator(flash, name):
                        local, _ = listener.accept()
                        with local:
                            listener.close()
                            relay(tls, local)
                finally:
                    SOCKET.unlink(missing_ok=True)


def stop(signum, frame):
    raise KeyboardInterrupt


def reserve(hours):
    """Keep the same HCI user channel between emulator runs."""
    signal.signal(signal.SIGALRM, stop)
    signal.alarm(hours * 3600)
    try:
        with real_radio(f'{hours}h') as radio:
            print(f'Reserved for up to {hours} hours. Ctrl+C releases it early.', flush=True)
            while True:
                try:
                    serve(lambda: contextlib.nullcontext(radio), hours * 3600)
                except (ConnectionError, ssl.SSLEOFError):
                    print('Guest disconnected.', flush=True)
                if select.select([radio], [], [], 0)[0] and not radio.recv(1, socket.MSG_PEEK):
                    raise RuntimeError('Controller disconnected')
    finally:
        signal.alarm(0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('side', choices=['guest', 'host'])
    parser.add_argument('--flash', type=Path, help='guest: launch the EL71 with this debug flash')
    parser.add_argument('--name', default='bt-incoming-real', help='guest: fresh emulator run name')
    parser.add_argument('--background', action='store_true', help='guest: run independently of the terminal')
    parser.add_argument('--hours', type=int, choices=range(1, 13),
                        help='host: keep the radio across guest restarts for this many hours')
    args = parser.parse_args()
    if args.hours and args.side != 'host':
        parser.error('--hours applies to the host')
    if args.side == 'host' and (args.flash or args.background):
        parser.error('--flash and --background apply to the guest')
    if args.flash and not args.flash.is_file():
        parser.error('missing flash image')
    if not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9._-]*', args.name):
        parser.error('invalid run name')
    if not getattr(ssl, 'HAS_PSK', False):
        raise RuntimeError('Python 3.13 or newer with OpenSSL PSK support required')
    TMP.mkdir(mode=0o700, exist_ok=True)
    os.umask(0o077)
    signal.signal(signal.SIGTERM, stop)
    if args.background:
        log = TMP / 'bt-radio-guest.log'
        with log.open('a') as out:
            proc = subprocess.Popen([sys.executable, '-I', '-u', str(Path(__file__).resolve()),
                                     *[arg for arg in sys.argv[1:] if arg != '--background']],
                                    stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                                    start_new_session=True)
        print(f'Guest relay PID {proc.pid}, log {log}')
        return
    if args.side == 'guest':
        with (TMP / 'bt-radio.lock').open('a') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            if SOCKET.is_socket():
                SOCKET.unlink()
            guest(flash=args.flash, name=args.name)
        return
    if os.geteuid() == 0:
        raise RuntimeError('Run as your desktop user. Only the BlueZ commands need sudo.')
    if not all(os.access(p, os.X_OK) for p in (MGMT, PROXY)):
        raise RuntimeError('Install bluez-utils for btmgmt and btproxy')
    name, usb = adapter()
    print(f'FW89 will temporarily disconnect devices on {name} (Realtek 0bda:8771, USB {usb}).')
    subprocess.run(['/usr/bin/sudo', '-v'], check=True)
    with (TMP / 'bt-radio-host.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if args.hours:
            return reserve(args.hours)
        serve(real_radio)


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        print('Stopped.')
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        sys.exit(f'Bluetooth bridge: {exc}')
