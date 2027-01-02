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


def ssh(pc, identity, port, stop, password=None, refused=False, line=b'pwd'):
    """OpenSSH's client over the PAN: a login with the key identity, or with password; then stop() ends the
    server under its shell, once line, which starts with pwd, has answered. refused: the login must fail."""
    with tempfile.TemporaryDirectory() as tmp, socket.socket() as listener:
        listener.bind(('127.0.0.1', 0))
        listener.listen(1)
        listener.settimeout(10)
        env = dict(os.environ)
        if password:
            ask = Path(tmp) / 'ask'
            ask.write_text('#!/bin/sh\nprintf "%s\\n" "$FW89_TEST_PASSWORD"\n')
            ask.chmod(0o700)
            env.update(SSH_ASKPASS=str(ask), SSH_ASKPASS_REQUIRE='force', FW89_TEST_PASSWORD=password)
            login = ['-o', 'PreferredAuthentications=password', '-o', 'PubkeyAuthentication=no',
                     '-o', 'NumberOfPasswordPrompts=1']
        else:
            login = ['-i', identity, '-o', 'IdentitiesOnly=yes', '-o', 'PreferredAuthentications=publickey',
                     '-o', 'BatchMode=yes']
        cmd = ['ssh', '-F', '/dev/null', '-tt', *login,
               '-o', 'StrictHostKeyChecking=accept-new', '-o', f'UserKnownHostsFile={tmp}/known',
               '-p', str(listener.getsockname()[1]), 'fw89@127.0.0.1']
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env) as client:
            try:
                with listener.accept()[0] as stream:
                    relay(pc, stream, client, port, stop, refused, line)
            finally:
                client.terminate()


def relay(pc, stream, client, port, stop, refused=False, line=b'pwd'):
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
            if not chunk and refused:
                send(0x14)
                return
            if not chunk:
                raise RuntimeError('SSH ended before shell response')
            output += chunk
            if not sent and b'nsh>' in output:
                sent = True
                client.stdin.write(line + b'\n')
                client.stdin.flush()
            if refused and sent:
                raise RuntimeError('the login was not refused')
            if sent and re.search(rb'\n/[^\r\n]*\r*\n', output):
                print('PASS OpenSSH interactive NSH pwd')
                stop()
                closing = True
        if not closing and stream in ready:
            chunk = stream.recv(512)
            if not chunk and refused:
                send(0x14)
                return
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
                # As a PC's TCP does: without the phone's reset its port now waits two minutes.
                send(0x11)
                closed(pc, port)
                return
            if tcp[13] & 2:
                ack = (remote + 1) & 0xffffffff
                send(0x10)
            elif data:
                if remote == ack:
                    stream.sendall(data)
                    ack = (ack + len(data)) & 0xffffffff
                send(0x10)


def closed(pc, port):
    """Takes what the phone still sends of the connection, for a second."""
    while select.select([pc.sock], [], [], 1)[0]:
        ip = receive(pc)
        if len(ip) >= 40 and ip[9] == 6 and ip[20:24] == struct.pack('!HH', 2222, port) and ip[33] & 4:
            return


def adb_key(identity, folder):
    key = identity.with_suffix('.pem')
    subprocess.run(['openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048',
                    '-out', key], stderr=subprocess.PIPE, check=True)
    modulus = subprocess.check_output(['openssl', 'rsa', '-in', key, '-modulus', '-noout'])
    (folder / 'adb.host').write_bytes(bytes.fromhex(modulus.decode().split('=')[1]))


def adb_pan(phone, pc, identity):
    from adb_test import send, read
    assert emu_ok('serial', phone.name, '--send', 'fw89 adb pan on\r',
                  '--expect', 'adb: listening 192.168.89.1:5555')

    class Link:
        seq = 12345
        ack = 0
        buf = bytearray()

        def tcp(self, flags, payload=b''):
            tcp = struct.pack('!HHIIBBHHH', 40989, 5555, self.seq, self.ack, 0x50, flags, 8192, 0, 0) + payload
            pseudo = PC + PHONE + struct.pack('!HH', 6, len(tcp))
            tcp = tcp[:16] + struct.pack('!H', check(pseudo + tcp)) + tcp[18:]
            pc.send(pc.remote, b'\x02\x08\x00' + ipv4(6, PHONE, tcp, PC))
            self.seq = (self.seq + len(payload) + int(bool(flags & 2))) & 0xffffffff

        def poll(self):
            if not select.select([pc.sock], [], [], 30)[0]:
                raise TimeoutError('ADB PAN peer')
            ip = receive(pc)
            if len(ip) < 40 or ip[9] != 6 or ip[20:24] != struct.pack('!HH', 5555, 40989):
                return
            tcp = ip[20:int.from_bytes(ip[2:4], 'big')]
            seq = int.from_bytes(tcp[4:8], 'big')
            assert not tcp[13] & 5, ('ADB refused or disconnected', tcp.hex(), self.buf.hex())
            data = tcp[(tcp[12] >> 4) * 4:]
            if tcp[13] & 2:
                self.ack = (seq + 1) & 0xffffffff
                self.tcp(16)
            elif data:
                if seq == self.ack:
                    self.buf.extend(data)
                    self.ack = (self.ack + len(data)) & 0xffffffff
                self.tcp(16)

        def send(self, data):
            self.tcp(24, data)

        def receive(self, n):
            while len(self.buf) < n:
                self.poll()
            result = bytes(self.buf[:n])
            del self.buf[:n]
            return result

    link = Link()
    link.tcp(2)
    while not link.ack:
        link.poll()
    send(link, b'CNXN', 0x1000000, 4096, b'host::')
    op, kind, _, token = read(link)
    assert (op, kind, len(token)) == (b'AUTH', 1, 20)
    sig = subprocess.check_output(['openssl', 'pkeyutl', '-sign', '-inkey', identity.with_suffix('.pem'),
                                   '-pkeyopt', 'digest:sha1'], input=token)
    send(link, b'AUTH', 2, 0, sig)
    assert read(link)[0] == b'CNXN'
    send(link, b'OPEN', 1, 0, b'shell:echo pan-ready\0')
    op, peer, _, _ = read(link)
    assert op == b'OKAY'
    result = b''
    while True:
        op, _, _, data = read(link)
        if op == b'CLSE':
            break
        assert op == b'WRTE'
        result += data
        send(link, b'OKAY', 1, peer)
    assert b'pan-ready' in result, result
    link.tcp(20)
    assert emu_ok('serial', phone.name, '--send', 'fw89 adb pan off\r', '--expect', 'adb: PAN stopped')
    print('PASS authenticated ADB shell on PAN')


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
    if identity.with_suffix('.pem').exists():
        adb_pan(phone, pc, identity)
    keys('down', 'down', 'down', 'center')
    assert phone.path == 'settings/bt-ssh'
    from bluetooth_test import check_ssh_stopped
    keys('down', 'center', 'up')
    # Stop with a live shell, and start again right after it: the port is free at once.
    for port in ([40001, 40002] if mode == 'local' else [40001]):
        start = phone.size()
        keys('center')
        assert phone.wait(re.compile(rb'dropbear: listening on port 192\.168\.89\.1:2222'), start, 45)
        ssh(pc, identity, port, lambda: keys('center'))
        check_ssh_stopped(phone)
    keys('soft_right')
    if mode == 'reverse':
        browse_via_pc(phone, pc)


def exercise_package(phone, pc, keys, identity):
    """The server's package, ssh (doc/pan-ssh.md): missing, installed while the phone runs, password and key
    logins, removed and replaced under a live shell. The SGOLD phones come without it."""
    from bluemoon_peer import SGOLD
    from bluetooth_test import check_ssh_stopped

    def term(line, expect=None):
        start = phone.size()
        assert emu_ok('serial', phone.name, '--send', f'fw89 terminal type {line}\r', '--timeout', 3)
        assert not expect or phone.wait(re.compile(expect.encode()), start, 120), f'{line}: no "{expect}"'

    def shot(what):
        assert emu_ok('shot', phone.name, phone.log.parent / f'ssh-{what}.png')

    def used():
        start = phone.size()
        assert emu_ok('serial', phone.name, '--send', 'fw89 free\r', '--expect', 'free midlet-heap')
        return int(re.search(rb'free heap \d+ used (\d+)', phone.log.read_bytes()[start:])[1])

    def start_server():
        start = phone.size()
        keys('center')
        assert phone.wait(re.compile(rb'dropbear: listening on port 192\.168\.89\.1:2222'), start, 45)

    def ssh_row():
        """The terminal's commands come from the Terminal app, over Settings."""
        if err := phone.command('app-open settings page:bluetooth'):
            raise RuntimeError(err)
        keys('down', 'down', 'down', 'down', 'center')

    def missing(what):
        ssh_row()
        assert 'bt-ssh' not in phone.path, phone.path
        shot(what)
        keys('center')

    dhcp(pc, 1)
    dhcp(pc, 3)
    assert emu_ok('serial', phone.name, '--send', 'fw89 terminal mirror\r', '--timeout', 3)
    if phone.board not in SGOLD:
        term('uninstall ssh', 'ssh uninstalled')
    missing('missing')
    print('PASS no SSH without its package')

    term('install /data/ssh.pkg89', 'ssh installed')
    ssh_row()
    assert phone.path == 'settings/bt-ssh', phone.path
    keys('down', 'down', 'down', 'center')
    shot('password')
    start = phone.size()
    assert emu_ok('serial', phone.name, '--send', 'fw89 bt ssh\r', '--expect', 'bt: OK')
    password = re.search(rb'bt: ssh password (Fw!7\w{15})', phone.log.read_bytes()[start:])[1].decode()
    keys('up', 'up', 'up')
    idle = used()
    start_server()
    running = used()
    keys('center')
    check_ssh_stopped(phone)
    kept = used() - idle
    start_server()
    print(f'bluetooth: SSH takes {(running - idle) // 1024} KiB while it waits, {kept} bytes stay after it')
    ssh(pc, identity, 40011, None, 'Fw!7' + 'A' * 15, refused=True)
    print('PASS a wrong password is refused')

    def remove():
        print(f'bluetooth: SSH takes {(used() - idle) // 1024} KiB with a shell')
        term('uninstall ssh')

    start = phone.size()
    ssh(pc, identity, 40012, remove, password)
    assert phone.wait(re.compile(rb'ssh uninstalled'), start, 120)
    check_ssh_stopped(phone)
    print('PASS password login, and the package removed under its shell')
    missing('gone')

    term('install /data/ssh.pkg89', 'ssh installed')
    ssh_row()
    start_server()
    start = phone.size()
    ssh(pc, identity, 40013, lambda: term('install /data/ssh.pkg89'))
    assert phone.wait(re.compile(rb'ssh installed'), start, 120)
    check_ssh_stopped(phone)
    ssh_row()
    start_server()
    keys('center')
    check_ssh_stopped(phone)
    after = []
    for _ in range(4):
        start_server()
        keys('center')
        check_ssh_stopped(phone)
        after.append(used())
    print(f'bluetooth: heap used after each stop: {after}')
    assert after[-1] - after[0] < 4096
    print('PASS key login, the package replaced under its shell, and started again')

    # A command that writes when the server stops ends by itself, and /data stays usable.
    start_server()
    ssh(pc, identity, 40014, lambda: keys('center'), line=b'pwd; cp /data/big.bin /data/copy.bin')
    busy = phone.path.endswith('+error')
    if busy:
        shot('busy')
        keys('center')
    assert emu_ok('serial', phone.name, '--send', r'echo ok > /data/used.txt\rfw89 net status\r',
                  '--expect', 'net: OK'), '/data is locked after the stop'
    for left in reversed(range(60)):
        try:
            check_ssh_stopped(phone)
            break
        except RuntimeError:
            assert left, 'the shell never ended'
            emu_ok('wait', phone.name, '--seconds', 2)
    start = phone.size()
    assert emu_ok('serial', phone.name, '--send', 'fw89 fs ls /data\r', '--expect', 'fs: ls done')
    files = dict(re.findall(rb'fs: ls (\S+) (\d+)\r?\n', phone.log.read_bytes()[start:]))
    assert files.get(b'copy.bin') == files[b'big.bin'] and files.get(b'used.txt') == b'3', files
    start_server()
    keys('center')
    check_ssh_stopped(phone)
    print('PASS a copy outlived the stop of its server' + (', which the screen said' if busy else ''))


def browse_via_pc(phone, pc):
    from bt_nap import WEB, BODY, dns, http
    start = phone.size()
    assert emu_ok('serial', phone.name, '--send', 'fw89 app-open agave http://fw89.test/\r',
                  '--expect', 'app-open: OK', '--timeout', 15)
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
    assert phone.wait(re.compile(rb'agave: response 200 bytes=' +
                                 str(len(BODY)).encode() + rb'\r?\n'), start, 45)
    print('PASS reverse PAN DNS and HTTP via PC')
