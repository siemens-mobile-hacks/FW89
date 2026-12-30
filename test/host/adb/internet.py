# SPDX-License-Identifier: MIT
"""Exercise the PC relay with a loopback UDP server and no external connections."""
from pathlib import Path
import select
import socket
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
from adb_internet import Gateway

PHONE = bytes.fromhex('02890000000f')
ROUTER = bytes.fromhex('52550a590002')
PHONE_IP = socket.inet_aton('10.89.0.15')
ROUTER_IP = socket.inet_aton('10.89.0.2')


def send(gateway, frame):
    buf = bytearray(len(frame).to_bytes(2, 'big'))
    gateway.input(buf)
    buf.extend(frame)
    gateway.input(buf)
    assert not buf


def udp(port, payload):
    datagram = struct.pack('!4H', 12345, port, 8 + len(payload), 0) + payload
    header = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 20 + len(datagram), 1, 0, 64, 17, 0, PHONE_IP, ROUTER_IP)
    total = sum(struct.unpack('!10H', header))
    checksum = 0xffff - (total & 0xffff) - (total >> 16)
    return ROUTER + PHONE + b'\x08\0' + header[:10] + struct.pack('!H', checksum) + header[12:] + datagram


def check(allow_host, server):
    gateway = Gateway(allow_host)
    try:
        send(gateway, b'\xff' * 6 + PHONE + bytes.fromhex('0806 0001 0800 0604 0001') +
             PHONE + PHONE_IP + bytes(6) + ROUTER_IP)
        assert gateway.out[2:44] == (PHONE + ROUTER + bytes.fromhex('0806 0001 0800 0604 0002') +
                                     ROUTER + ROUTER_IP + PHONE + PHONE_IP)
        gateway.out.clear()
        send(gateway, udp(server.getsockname()[1], b'phone'))
        if not allow_host:
            assert not select.select([server], [], [], .1)[0]
            return
        request, peer = server.recvfrom(100)
        assert request == b'phone'
        server.sendto(b'reply', peer)
        gateway.poll(select.poll(), 1000)
        assert gateway.out[2:14] == PHONE + ROUTER and gateway.out[44:49] == b'reply', gateway.out
    finally:
        gateway.close()


with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
    server.bind(('127.0.0.1', 0))
    server.settimeout(2)
    check(False, server)
    check(True, server)
