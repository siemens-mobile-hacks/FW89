#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Expose one FW89 UART to stock adb via a loopback TCP connection."""
import argparse
import socket
import struct
import sys
import select
import subprocess
import time
import zlib

import serial


class LinkError(OSError):
    """A negotiated UART link lost data."""


def frame(seq, payload):
    header = struct.pack('<HH', len(payload), seq & 65535)
    return header + struct.pack('<I', zlib.crc32(header + payload)) + payload


def exact(port, n, timeout):
    data = bytearray()
    deadline = time.monotonic() + timeout
    while len(data) < n and time.monotonic() < deadline:
        data.extend(port.read(n - len(data)))
    return data


def negotiate(port, boot, ceiling):
    base = port.baudrate
    tried = set()
    deadline = time.monotonic() + 40
    probe = bytes(((i * 73) ^ (i >> 2)) & 255 for i in range(512))
    while time.monotonic() < deadline:
        port.write(b'\x03fw89 adb serial auto\r')
        reply = bytearray()
        until = time.monotonic() + 2
        while time.monotonic() < until:
            chunk = port.read(1)
            if boot and chunk:
                boot.write(chunk)
            reply.extend(chunk)
            del reply[:-512]
            if reply.endswith(b'\n') and b'FW89-ADB/2 ' in reply:
                break
        else:
            continue
        rates = reply.rsplit(b'FW89-ADB/2 ', 1)[-1].split()
        candidates = [int(r) for r in rates if r.isdigit() and len(r) <= 8
                      and base < int(r) <= ceiling and int(r) not in tried]
        rate = max(candidates, default=0)
        tried.add(rate)
        port.write(struct.pack('<IB', rate, 0))
        try:
            if exact(port, 3, 0.5) != b'GO\n':
                raise OSError('no switch confirmation')
            if rate:
                port.baudrate = rate
            if exact(port, len(probe), 0.65) != probe:
                raise OSError('bad speed probe')
            port.write(probe)
            if exact(port, 3, 0.6) != b'OK\n':
                raise OSError('no probe acknowledgement')
            print(f'FW89 UART {rate or base} baud',
                  file=sys.stderr, flush=True)
            return
        except (ValueError, OSError) as exc:
            print(f'FW89 UART {rate or base} failed: {exc}', file=sys.stderr)
            # Keep stray bytes out of the console until the phone abandons this probe.
            time.sleep(1)
            port.baudrate = base
            port.reset_input_buffer()
    raise TimeoutError('no working FW89 ADB link')


def bridge(port, client, boot, ceiling):
    client.settimeout(0.01)
    negotiate(port, boot, ceiling)
    tx = rx = 0
    buf = bytearray()
    last = time.monotonic()
    heartbeat = last
    while True:
        try:
            data = client.recv(1024)
            if not data:
                return
            port.write(frame(tx, data))
            tx += 1
        except socket.timeout:
            pass
        now = time.monotonic()
        if now >= heartbeat:
            port.write(frame(tx, b''))
            tx += 1
            heartbeat = now + 0.5
        if now - last > 8:
            raise LinkError('UART heartbeat lost')
        buf.extend(port.read(min(8192, port.in_waiting)))
        while len(buf) >= 8:
            size, seq, crc = struct.unpack_from('<HHI', buf)
            if size > 1024 or seq != (rx & 65535):
                if boot:
                    boot.write(buf)
                raise LinkError('UART framing lost')
            if len(buf) < size + 8:
                break
            payload = buf[8:8 + size]
            if zlib.crc32(buf[:4] + payload) != crc:
                raise LinkError('UART checksum mismatch')
            del buf[:8 + size]
            rx += 1
            last = time.monotonic()
            if payload:
                client.settimeout(4)
                client.sendall(payload)
                client.settimeout(0.01)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True, help='COM5 or /dev/ttyUSB0')
    parser.add_argument('--baud', default=115200, type=int, help='current phone baud rate')
    parser.add_argument('--max-baud', type=int, default=3250000, help='cap negotiated speed (use --baud value for fixed speed)')
    parser.add_argument('--listen', type=int, default=5555)
    parser.add_argument('--boot-log', help='append raw serial output while outside ADB mode')
    parser.add_argument('--auto-connect', action='store_true', help='run adb connect after each disconnect')
    args = parser.parse_args()
    boot = open(args.boot_log, 'ab', buffering=0) if args.boot_log else None
    with socket.create_server(('127.0.0.1', args.listen)) as listener:
        device = f'127.0.0.1:{listener.getsockname()[1]}'
        print(f'adb connect {device}', flush=True)
        ceiling = args.max_baud
        connector = None
        retry = 0
        while True:
            try:
                with serial.Serial(args.port, args.baud, timeout=0.02, write_timeout=3) as port:
                    while True:
                        now = time.monotonic()
                        if args.auto_connect and now >= retry and (not connector or connector.poll() is not None):
                            connector = subprocess.Popen(['adb', 'connect', device])
                            retry = now + 4
                        if not select.select([listener], [], [], 0.02)[0]:
                            data = port.read(max(1, min(port.in_waiting, 4096)))
                            if boot and data:
                                boot.write(data)
                            continue
                        client, _ = listener.accept()
                        with client:
                            try:
                                bridge(port, client, boot, ceiling)
                                ceiling = args.max_baud
                            except LinkError as exc:
                                ceiling = max(args.baud, port.baudrate - 1)
                                print(f'{exc}. Next connection capped at {ceiling} baud', file=sys.stderr)
                            except OSError as exc:
                                print(exc, file=sys.stderr)
                            finally:
                                # A disconnected client cannot resume a partially sent ADB packet.
                                port.write(b'\xff' * 8)
                                port.flush()
                                port.baudrate = args.baud
                                retry = time.monotonic() + 1
            except serial.SerialException as exc:
                print(exc, file=sys.stderr)
                time.sleep(1)


if __name__ == '__main__':
    main()
