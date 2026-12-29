#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Expose one FW89 UART to stock adb via a loopback TCP connection."""
import argparse
import logging
import socket
import struct
import sys
import select
import subprocess
import time
import zlib

import serial

log = logging.getLogger('fw89')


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


def send(port, data, chunk):
    if not chunk:
        port.write(data)
        return
    # Some FT232 cables lose bytes across USB packet boundaries.
    for i in range(0, len(data), chunk):
        port.write(data[i:i + chunk])
        port.flush()
        time.sleep(0.001)


def negotiate(port, boot, ceiling, chunk_size=0):
    base = port.baudrate
    tried = set()
    deadline = time.monotonic() + 40
    probe = bytes(((i * 73) ^ (i >> 2)) & 255 for i in range(512))
    attempts = received = 0
    while time.monotonic() < deadline:
        attempts += 1
        log.info('Attempt %d at %d baud: requesting FW89-ADB/2', attempts, base)
        port.write(b'\x03fw89 adb serial auto\r')
        reply = bytearray()
        count = 0
        until = time.monotonic() + 2
        while time.monotonic() < until:
            chunk = port.read(1)
            if boot and chunk:
                boot.write(chunk)
            reply.extend(chunk)
            count += len(chunk)
            received += len(chunk)
            del reply[:-512]
            if reply.endswith(b'\n') and b'FW89-ADB/2 ' in reply:
                break
        else:
            log.warning('No banner, received %d bytes', count)
            if count:
                log.debug('Serial tail: %r', bytes(reply[-120:]))
            continue
        rates = reply.rsplit(b'FW89-ADB/2 ', 1)[-1].split()
        log.debug('Phone offered %r, ceiling %d', rates, ceiling)
        candidates = [int(r) for r in rates if r.isdigit() and len(r) <= 8
                      and base < int(r) <= ceiling and int(r) not in tried]
        rate = max(candidates, default=0)
        tried.add(rate)
        log.info('Testing %d baud', rate or base)
        port.write(struct.pack('<IB', rate, 0))
        try:
            answer = exact(port, 3, 0.5)
            if answer != b'GO\n':
                raise OSError(f'expected GO, received {bytes(answer)!r}')
            if rate:
                port.baudrate = rate
            answer = exact(port, len(probe), 0.65)
            if answer != probe:
                offset = next((i for i, b in enumerate(answer) if b != probe[i]), len(answer))
                raise OSError(f'probe received {len(answer)}/512 bytes, first error at {offset}')
            log.debug('GO and 512-byte probe received, echoing')
            send(port, probe, chunk_size)
            answer = exact(port, 3, 0.6)
            if answer != b'OK\n':
                raise OSError(f'expected OK after echo, received {bytes(answer)!r}')
            print(f'FW89 UART {rate or base} baud',
                  file=sys.stderr, flush=True)
            return
        except (ValueError, OSError) as exc:
            print(f'FW89 UART {rate or base} failed: {exc}', file=sys.stderr)
            # Keep stray bytes out of the console until the phone abandons this probe.
            time.sleep(1)
            port.baudrate = base
            port.reset_input_buffer()
    raise TimeoutError(f'No working FW89 ADB link after {attempts} attempts '
                       f'({received} console bytes). Check cable, --baud and phone console.')


def bridge(port, client, boot, ceiling, chunk_size=0):
    client.settimeout(0.01)
    negotiate(port, boot, ceiling, chunk_size)
    try:
        relay(port, client, boot, chunk_size)
    finally:
        # Break framing only after entering ADB, never at a console prompt.
        port.write(b'\xff' * 8)
        port.flush()


def relay(port, client, boot, chunk_size):
    tx = rx = 0
    buf = bytearray()
    last = time.monotonic()
    heartbeat = last
    while True:
        try:
            data = client.recv(1024)
            if not data:
                return
            send(port, frame(tx, data), chunk_size)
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
                raise LinkError(f'UART framing lost: size={size} seq={seq} expected={rx & 65535}')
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
    parser.add_argument('-v', '--verbose', action='store_true', help='show serial replies and probe details')
    parser.add_argument('--tx-chunk', type=int, default=0, help='pace writes in chunks (try 63 for FT232)')
    parser.add_argument('--boot-log', help='append raw serial output while outside ADB mode')
    parser.add_argument('--auto-connect', action='store_true', help='run adb connect after each disconnect')
    args = parser.parse_args()
    if args.tx_chunk < 0:
        parser.error('--tx-chunk must be nonnegative')
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format='%(asctime)s %(message)s', datefmt='%H:%M:%S')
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
                    log.info('Opened %s at %d baud, waiting for adb', args.port, args.baud)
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
                        client, peer = listener.accept()
                        log.info('Client %s:%d connected', *peer)
                        with client:
                            try:
                                bridge(port, client, boot, ceiling, args.tx_chunk)
                                ceiling = args.max_baud
                            except LinkError as exc:
                                ceiling = max(args.baud, port.baudrate - 1)
                                print(f'{exc}. Next connection capped at {ceiling} baud', file=sys.stderr)
                            except OSError as exc:
                                print(exc, file=sys.stderr)
                            finally:
                                port.baudrate = args.baud
                                log.info('Client disconnected, restored %d baud', args.baud)
                                retry = time.monotonic() + 1
            except serial.SerialException as exc:
                print(exc, file=sys.stderr)
                time.sleep(1)


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        log.info('Bridge stopped')
