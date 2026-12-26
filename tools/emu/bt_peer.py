#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A named, discoverable virtual Bluetooth Classic peer for EL71 emulator tests.

  python3 tools/emu/bt_peer.py --dir /tmp/fw89-bt-qa --name FW89-peer --nap-pin 1234
  python3 tools/emu/emu.py start ... --bt-socket /tmp/fw89-bt-qa/bt-server-bredr
  python3 tools/emu/bt_peer.py --dir /tmp/fw89-bt-qa --inquire

Use an unused directory. The first command keeps the peer up until Ctrl-C. The
last command connects a separate virtual controller and lists visible devices.
Omit --nap-pin for discovery only. With it, the simulated NAP uses legacy
PIN pairing, a single encrypted channel on PSM 15, and DHCP. Browse to
http://fw89.test/ to fetch its synthetic page via DNS and the PAN router.
It has no SDP, Internet forwarding, kernel Bluetooth interface or radio.

Use BlueZ btvirt with -s[path] support. Set BTVIRT to its executable,
or put a copy at build/tools/btvirt in the main FW89 checkout. To reproduce
with pmb887x-emu b843c39334 and its QEMU BlueZ submodule a083e526, run
the following from a fresh copy of qemu/third_party/bluez:

  ./bootstrap
  ./configure --enable-testing --disable-systemd --disable-udev --disable-obex \
      --disable-cups --disable-client --disable-manpages
  make -j4 emulator/btvirt
  export BTVIRT="$PWD/emulator/btvirt"

"""

import argparse
import os
import signal
import socket
import struct
import subprocess
import sys
import time
from contextlib import contextmanager, nullcontext
from pathlib import Path

from bt_nap import serve_nap

BUNDLED = Path('/workspace/FW89/build/tools/btvirt')


def read(sock, count):
    data = bytearray()
    while len(data) < count:
        part = sock.recv(count - len(data))
        if not part:
            raise EOFError('btvirt closed the connection')
        data.extend(part)
    return bytes(data)


def event(sock):
    kind, code, size = read(sock, 3)
    if kind != 4:
        raise ValueError(f'unexpected H4 packet {kind}')
    return code, read(sock, size)


def command(sock, opcode, data=b''):
    sock.sendall(struct.pack('<BHB', 1, opcode, len(data)) + data)
    code, reply = event(sock)
    if code == 0x0e:  # Command Complete
        _, actual, status = struct.unpack_from('<BHB', reply)
    elif code == 0x0f:  # Command Status
        status, _, actual = struct.unpack('<BBH', reply)
    else:
        raise ValueError(f'unexpected event {code:#x} for {opcode:#x}')
    if actual != opcode or status:
        raise ValueError(f'command {opcode:#x} got {actual:#x} status {status:#x}')
    return reply[4:]


def controller(path):
    sock = socket.socket(socket.AF_UNIX)
    sock.settimeout(6)
    try:
        sock.connect(str(path))
        command(sock, 0x0c03)  # Reset
        return sock
    except BaseException:
        sock.close()
        raise


def inquire(path):
    """Run a brief inquiry and resolve names on the isolated virtual network."""
    with controller(path) as sock:
        command(sock, 0x0401, bytes.fromhex('338b9e 01 00'))
        devices = []
        while True:
            code, result = event(sock)
            if code == 1:  # Inquiry Complete
                if result != b'\x00':
                    raise ValueError(f'inquiry failed: {result.hex()}')
                break
            if code != 2 or result[0] != 1:
                raise ValueError(f'unexpected inquiry event {code:#x}')
            devices.append(result[1:7])
        for addr in devices:
            command(sock, 0x0419, addr + bytes(4))
            code, result = event(sock)
            if code != 7 or result[:7] != b'\x00' + addr:
                raise ValueError(f'remote name failed: {result[:7].hex()}')
            yield addr[::-1].hex(':'), result[7:].split(b'\0')[0].decode(errors='replace')


def phone_address(path):
    """The address the virtual radio has for FW89, lowest byte first. Not the one FW89 shows: the
    factory address stays in the emulator (doc/emu-gaps/2026-12-26-bluetooth-address.md)."""
    found = [addr for addr, name in inquire(path) if name.startswith('FW89 ')]
    if len(found) != 1:
        raise ValueError(f'{len(found)} phones on the virtual radio')
    return bytes.fromhex(found[0].replace(':', ''))[::-1]


@contextmanager
def peer(directory, name='FW89-peer', btvirt=None, nap_pin=None, expose_socket=False):
    """Start a private BR/EDR network. Yield its H4 socket and the peer address."""
    exe = btvirt or os.environ.get('BTVIRT') or (BUNDLED if BUNDLED.is_file() else 'btvirt')
    name = name.encode()
    if not name or len(name) > 248 or b'\0' in name:
        raise ValueError('name must be 1–248 UTF-8 bytes without NUL')
    help_text = subprocess.check_output([exe, '-h'], stderr=subprocess.STDOUT)
    if b'-s[path' not in help_text:
        raise ValueError('btvirt needs -s[path] support for private sockets')
    directory = Path(directory).resolve()
    directory.mkdir(mode=0o700)
    path = directory / 'bt-server-bredr'
    try:
        with subprocess.Popen([exe, f'-s{directory}'], stdout=subprocess.DEVNULL) as proc:
            try:
                deadline = time.monotonic() + 5
                while True:
                    try:
                        sock = controller(path)
                        break
                    # The file is there before btvirt listens.
                    except (FileNotFoundError, ConnectionRefusedError):
                        if proc.poll() is not None or time.monotonic() >= deadline:
                            raise RuntimeError(f'btvirt failed to open {path}') from None
                        time.sleep(.02)
                with sock:
                    addr = command(sock, 0x1009)
                    command(sock, 0x0c13, name.ljust(248, b'\0'))  # Local Name
                    command(sock, 0x0c24, bytes.fromhex('0c0100'))  # Laptop
                    command(sock, 0x0c1a, b'\x03')  # Inquiry and page scan
                    with serve_nap(sock, addr, nap_pin, read) if nap_pin else nullcontext():
                        yield path, sock if expose_socket else addr[::-1].hex(':')
            finally:
                proc.terminate()
    finally:
        for entry in directory.glob('bt-server-*'):
            if entry.is_socket():
                entry.unlink()
        directory.rmdir()


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--dir', type=Path, required=True)
    parser.add_argument('--name', default='FW89-peer')
    parser.add_argument('--btvirt')
    parser.add_argument('--nap-pin', help='offer a simulated network access point with this PIN')
    parser.add_argument('--inquire', action='store_true')
    args = parser.parse_args()
    if args.inquire:
        for addr, name in inquire(args.dir / 'bt-server-bredr'):
            print(addr, name)
        return
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    with peer(args.dir, args.name, args.btvirt, args.nap_pin) as (path, addr):
        print(f'{args.name} {addr} ready at {path}', flush=True)
        signal.pause()


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError, EOFError, RuntimeError) as exc:
        sys.exit(f'bt_peer: {exc}')
