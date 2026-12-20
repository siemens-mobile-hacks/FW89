# SPDX-License-Identifier: MIT
"""One virtual PANU on the private btvirt network."""
import os
import re
import select
import socket
import struct
import subprocess
import tempfile
from pathlib import Path

from bt_nap import ipv4, check, BROADCAST
from uidemo import emu_ok

PC = socket.inet_aton('192.168.89.2')
PHONE = socket.inet_aton('192.168.89.1')


def receive(pc):
    event = pc.pump()
    if not event:
        return b''
    cid, packet = event
    assert cid == 65
    if packet[0] != 0:
        return b''
    if packet[13:15] == b'\x08\x06':
        arp = packet[15:]
        if arp[6:8] == b'\0\1' and arp[24:28] == PC:
            pc.send(pc.remote, b'\x02\x08\x06' + arp[:6] + b'\0\2' + pc.mac + PC + arp[8:18])
        return b''
    return packet[15:] if packet[13:15] == b'\x08\0' else b''


def dhcp(pc, kind):
    body = bytearray(300)
    body[:8] = bytes.fromhex('0101060089abcdef')
    body[28:34] = pc.mac
    options = bytes.fromhex('638253633501') + bytes([kind])
    if kind == 3:
        options += b'\x32\x04' + PC + b'\x36\x04' + PHONE
    body[236:237+len(options)] = options + b'\xff'
    udp = struct.pack('!HHHH', 68, 67, 308, 0) + body
    pc.send(pc.remote, b'\x02\x08\x00' + ipv4(17, BROADCAST, udp, bytes(4)))
    while True:
        reply = receive(pc)
        if len(reply) >= 271 and reply[9] == 17 and reply[20:24] == bytes.fromhex('00430044'):
            assert reply[44:48] == PC and reply[270] == (2 if kind == 1 else 5)
            return


def ssh(pc, identity, port, stop):
    with tempfile.TemporaryDirectory() as tmp, socket.socket() as listener:
        listener.bind(('127.0.0.1', 0))
        listener.listen(1)
        listener.settimeout(10)
        cmd = ['ssh', '-F', '/dev/null', '-tt', '-i', identity, '-o', 'IdentitiesOnly=yes',
               '-o', 'PreferredAuthentications=publickey', '-o', 'BatchMode=yes',
               '-o', 'StrictHostKeyChecking=accept-new', '-o', f'UserKnownHostsFile={tmp}/known',
               '-p', str(listener.getsockname()[1]), 'fw89@127.0.0.1']
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as client:
            try:
                with listener.accept()[0] as stream:
                    relay(pc, stream, client, port, stop)
            finally:
                client.terminate()


def relay(pc, stream, client, port, stop):
    # Minimal ordered TCP endpoint for the lossless test socket.
    seq, ack = 12345, 0

    def send(flags, payload=b''):
        nonlocal seq
        tcp = struct.pack('!HHIIBBHHH', port, 2222, seq, ack, 0x50, flags, 8192, 0, 0) + payload
        pseudo = PC + PHONE + struct.pack('!HH', 6, len(tcp))
        tcp = tcp[:16] + struct.pack('!H', check(pseudo + tcp)) + tcp[18:]
        pc.send(pc.remote, b'\x02\x08\x00' + ipv4(6, PHONE, tcp, PC))
        seq = (seq + len(payload) + int(bool(flags & 2))) & 0xffffffff

    send(2)
    output = b''
    sent = False
    closing = False
    while True:
        sources = [pc.sock] if closing else [pc.sock, client.stdout] + ([stream] if ack else [])
        ready = select.select(sources, [], [], 45)[0]
        if not ready:
            raise RuntimeError('SSH timed out')
        if client.stdout in ready:
            chunk = os.read(client.stdout.fileno(), 4096)
            if not chunk:
                raise RuntimeError('SSH ended before shell response')
            output += chunk
            if not sent and b'nsh>' in output:
                sent = True
                client.stdin.write(b'pwd\n')
                client.stdin.flush()
            if sent and re.search(rb'\n/[^\r\n]*\r*\n', output):
                print('PASS OpenSSH interactive NSH pwd')
                stop()
                closing = True
        if not closing and stream in ready:
            chunk = stream.recv(512)
            if not chunk:
                raise RuntimeError('SSH transport closed')
            send(0x18, chunk)
        if pc.sock in ready:
            ip = receive(pc)
            if len(ip) < 40 or ip[9] != 6 or ip[20:24] != struct.pack('!HH', 2222, port):
                continue
            tcp = ip[20:int.from_bytes(ip[2:4], 'big')]
            remote = int.from_bytes(tcp[4:8], 'big')
            data = tcp[(tcp[12] >> 4)*4:]
            if closing and tcp[13] & 4:
                return
            if tcp[13] & 4 or (not closing and tcp[13] & 1):
                raise RuntimeError('SSH peer disconnected')
            if closing and tcp[13] & 1:
                ack = (remote + len(data) + 1) & 0xffffffff
                # The test client closes abortively after the server ends its shell.
                send(0x14)
                return
            if tcp[13] & 2:
                ack = (remote + 1) & 0xffffffff
                send(0x10)
            elif data:
                if remote == ack:
                    stream.sendall(data)
                    ack = (ack + len(data)) & 0xffffffff
                send(0x10)


def exercise_network(phone, pc, keys, mode, identity):
    dhcp(pc, 1)
    dhcp(pc, 3)
    start = phone.size()
    assert emu_ok('serial', phone.name, '--send', 'fw89 net status\r', '--expect', 'net: OK')
    status = phone.log.read_bytes()[start:]
    print(status.decode(errors='replace'))
    assert b'bnep0 192.168.89.1/24 RUNNING' in status
    for item in (b'via 192.168.89.2', b'dns 192.168.89.2'):
        assert (item in status) == (mode == 'reverse')
    print('PASS phone NAP DHCP and routes', mode)
    keys('down', 'down', 'down', 'center')
    assert phone.path == 'settings/bt-ssh'
    from bluetooth_test import check_ssh_stopped
    keys('down', 'center', 'up')
    # Stop with a live shell, complete TCP close and reuse the listener.
    for port in ([40001, 40002] if mode == 'local' else [40001]):
        start = phone.size()
        keys('center')
        assert phone.wait(re.compile(rb'dropbear: listening on port 192\.168\.89\.1:2222'), start, 45)
        ssh(pc, identity, port, lambda: keys('center'))
        check_ssh_stopped(phone)
    keys('soft_right')
    if mode == 'reverse':
        browse_via_pc(phone, pc)


def browse_via_pc(phone, pc):
    from bt_nap import WEB, BODY, dns, http
    start = phone.size()
    assert emu_ok('serial', phone.name, '--send', 'fw89 browser fetch http://fw89.test/\r',
                  '--expect', 'browser: OK', '--timeout', 15)
    resolved = False
    while True:
        ip = receive(pc)
        if len(ip) < 28 or ip[12:16] != PHONE:
            continue
        payload = ip[20:int.from_bytes(ip[2:4], 'big')]
        if ip[9] == 17 and ip[16:20] == PC and payload[2:4] == b'\0\x35':
            answer = dns(payload[8:])
            assert answer
            resolved |= answer.endswith(WEB)
            udp = b'\0\x35' + payload[:2] + struct.pack('!HH', len(answer) + 8, 0) + answer
            reply = ipv4(17, PHONE, udp, PC)
        elif ip[9] == 6 and ip[16:20] == WEB:
            assert resolved
            reply = http(PHONE, WEB, payload)
        else:
            continue
        if reply:
            pc.send(pc.remote, b'\x02\x08\x00' + reply)
            if reply.endswith(BODY):
                break
    assert phone.wait(re.compile(rb'browser: loaded [^\r\n]*status=200 bytes=' +
                                 str(len(BODY)).encode() + rb' '), start, 45)
    print('PASS reverse PAN DNS and HTTP via PC')
