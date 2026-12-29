#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Expose one FW89 debug UART to stock adb via a loopback TCP connection."""
import argparse
import socket
import struct
import sys
import select
import subprocess
import time
import zlib

import serial


def frame(seq, payload):
    header = struct.pack('<HH', len(payload), seq & 65535)
    return header + struct.pack('<I', zlib.crc32(header + payload)) + payload


def bridge(port, client, boot):
    client.settimeout(0.01)
    start = time.monotonic()
    banner = bytearray()
    retry = 0
    while not banner.endswith(b'FW89-ADB/1\n'):
        now = time.monotonic()
        if now - start > 20:
            raise TimeoutError('no FW89 ADB banner')
        if now >= retry:
            port.write(b'\x03fw89 adb serial\r')
            retry = now + 2
        chunk = port.read(1)
        if boot and chunk:
            boot.write(chunk)
        banner.extend(chunk)
        del banner[:-64]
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
            raise TimeoutError('UART heartbeat lost')
        buf.extend(port.read(min(8192, port.in_waiting)))
        while len(buf) >= 8:
            size, seq, crc = struct.unpack_from('<HHI', buf)
            if size > 1024 or seq != (rx & 65535):
                if boot:
                    boot.write(buf)
                raise OSError('UART framing lost')
            if len(buf) < size + 8:
                break
            payload = buf[8:8 + size]
            if zlib.crc32(buf[:4] + payload) != crc:
                raise OSError('UART checksum mismatch')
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
    parser.add_argument('--listen', type=int, default=5555)
    parser.add_argument('--boot-log', help='append raw serial output while outside ADB mode')
    parser.add_argument('--auto-connect', action='store_true', help='run adb connect after each disconnect')
    args = parser.parse_args()
    boot = open(args.boot_log, 'ab', buffering=0) if args.boot_log else None
    with socket.create_server(('127.0.0.1', args.listen)) as listener:
        device = f'127.0.0.1:{listener.getsockname()[1]}'
        print(f'adb connect {device}', flush=True)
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
                                bridge(port, client, boot)
                            except OSError as exc:
                                print(exc, file=sys.stderr)
                            finally:
                                # A disconnected client cannot resume a partially sent ADB packet.
                                port.write(b'\xff' * 8)
                                retry = time.monotonic() + 1
            except serial.SerialException as exc:
                print(exc, file=sys.stderr)
                time.sleep(1)


if __name__ == '__main__':
    main()
