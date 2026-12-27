# SPDX-License-Identifier: MIT
"""Single-client virtual Bluetooth NAP for the FW89 emulator.

The BR/EDR controller is supplied by BlueZ btvirt. No TAP, external network
or forwarding. The only network services are canned replies for this test.
"""
import re
import socket
import struct
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager

SERVER = socket.inet_aton('192.168.44.1')
CLIENT = socket.inet_aton('192.168.44.2')
WEB = socket.inet_aton('192.0.2.89')  # Outside the PAN subnet to exercise the default route.
HOSTS = {'fw89.test': WEB, 'fw89-store.siepatch.dev': WEB, 'pool.ntp.org': SERVER}
BROADCAST = b'\xff' * 4
BNEP_MTU = 1691
CID = 0x0042  # Distinct from the phone's local channel.
BODY = b'<html><head><title>FW89 PAN</title></head><body>Bluetooth OK</body></html>'


def log(message):
    print('nap:', message, flush=True)


def check(data):
    if len(data) % 2:
        data += b'\x00'
    value = sum(n for n, in struct.iter_unpack('!H', data))
    while value >> 16:
        value = (value & 65535) + (value >> 16)
    return value ^ 65535


def ipv4(proto, dst, data, src=SERVER):
    ip = struct.pack('!BBHHHBBH4s4s', 0x45, 0, len(data) + 20, 0, 0, 64, proto, 0, src, dst)
    return ip[:10] + struct.pack('!H', check(ip)) + ip[12:] + data


def udp(src, dst, ip, data):
    return ipv4(17, ip, struct.pack('!HHHH', src, dst, 8 + len(data), 0) + data)


def dhcp(req):
    if len(req) < 243 or req[0] != 1 or req[236:240] != bytes.fromhex('63825363'):
        return None
    i = 240
    while i + 1 < len(req):
        code = req[i]
        if code == 255:
            break
        if code == 53 and req[i + 1] == 1 and i + 2 < len(req):
            kind = req[i + 2]
            if kind not in (1, 3):
                return None
            log('DHCP OFFER' if kind == 1 else 'DHCP ACK')
            options = (bytes([53, 1, 2 if kind == 1 else 5, 54, 4]) + SERVER +
                       bytes([1, 4, 255, 255, 255, 0, 3, 4]) + SERVER +
                       bytes([6, 4]) + SERVER + bytes([51, 4, 0, 0, 14, 16, 255]))
            reply = b'\x02' + req[1:16] + CLIENT + SERVER + req[24:240] + options
            return udp(67, 68, BROADCAST, reply.ljust(300, b'\0'))
        i += 1 if not code else 2 + req[i + 1]
    return None


def dns(req):
    """Known names: the page's, the app store's (its port 443 is closed here) and the time server's."""
    if len(req) < 17 or req[4:6] != b'\x00\x01':
        return None
    end = req.find(b'\x00', 12)
    if end < 0 or end + 5 > len(req):
        return None
    question = req[12:end + 5]
    host = b'.'.join(label for label in re.split(rb'[\x00-\x1f]', question[:-4]) if label).decode().lower()
    known = host in HOSTS
    answer = known and question[-4:] == bytes.fromhex('00010001')
    if answer:
        log(f'DNS {host}')
    return (req[:2] + struct.pack('!HHHHH', 0x8180 if known else 0x8183, 1, int(answer), 0, 0)
            + question + (bytes.fromhex('c00c000100010000001e0004') + HOSTS[host] if answer else b''))


def ntp(req):
    """A time server whose clock is a day ahead of the host's."""
    if len(req) < 48:
        return None
    log('NTP')
    now = time.time() + 86400 + 2208988800
    stamp = struct.pack('!II', int(now), int(now % 1 * 2**32))
    return struct.pack('!BBBbII4s', 0x24, 1, req[2], -20, 0, 0, b'FW89') + stamp + req[40:48] + stamp + stamp


def http(src, dst, data):
    if len(data) < 20:
        return None
    sport, port, seq, ack, offset, flags = struct.unpack_from('!HHIIBB', data)
    if flags & 4:
        return None
    if port != 80:
        log(f'TCP {port} refused')
        packet = struct.pack('!HHIIBBHHH', port, sport, 0, (seq + 1) & 0xffffffff, 0x50, 0x14, 0, 0, 0)
        pseudo = dst + src + struct.pack('!HH', 6, len(packet))
        return ipv4(6, src, packet[:16] + struct.pack('!H', check(pseudo + packet)) + packet[18:], dst)
    request = data[(offset >> 4) * 4:]
    response = b''
    if flags & 2:
        ack, flags, seq = 123456, 0x12, seq + 1
    elif request.startswith(b'GET '):
        log('HTTP GET')
        flags, seq = 0x19, seq + len(request)
        response = (b'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n'
                    b'Content-Length: %d\r\n\r\n' % len(BODY)) + BODY
    elif flags & 1:
        flags, seq = 0x10, seq + 1
    else:
        return None
    packet = struct.pack('!HHIIBBHHH', 80, sport, ack, seq & 0xffffffff, 0x50, flags,
                         8192, 0, 0) + response
    pseudo = dst + src + struct.pack('!HH', 6, len(packet))
    return ipv4(6, src, packet[:16] + struct.pack('!H', check(pseudo + packet)) + packet[18:], dst)


def network(mac, ethertype, data):
    if ethertype == 0x0806 and len(data) >= 28 and data[6:8] == b'\0\1' and data[24:28] == SERVER:
        log('ARP reply')
        return data[:6] + b'\0\2' + mac + SERVER + data[8:18]
    if ethertype != 0x0800 or len(data) < 20:
        return None
    src = data[12:16]
    proto = data[9]
    payload = data[(data[0] & 15) * 4:int.from_bytes(data[2:4], 'big')]
    if proto == 17 and len(payload) >= 8:
        sport, port = struct.unpack_from('!HH', payload)
        if (sport, port) == (68, 67):
            return dhcp(payload[8:])
        if port == 53 and (answer := dns(payload[8:])):
            return udp(53, sport, src, answer)
        if port == 123 and (answer := ntp(payload[8:])):
            return udp(123, sport, src, answer)
    if proto == 1 and len(payload) >= 8 and payload[0] == 8:
        log('ICMP echo')
        return ipv4(1, src, bytes(2) + struct.pack('!H', check(payload[4:])) + payload[4:])
    if proto == 6 and data[16:20] in (WEB, SERVER):
        return http(src, data[16:20], payload)
    return None


class Nap:
    def __init__(self, sock, addr, pin):
        self.sock = sock
        self.mac = addr[::-1]
        self.bonds = {}
        self.pin = pin.encode('ascii')
        if not 1 <= len(pin) <= 16 or not pin.isdecimal():
            raise ValueError('expected 1 to 16 PIN digits')
        self.reset()

    def reset(self):
        self.new_bond = None
        self.handle = self.remote = None
        self.encrypted = self.active = False
        self.buffer = bytearray()

    def command(self, opcode, params):
        self.sock.sendall(struct.pack('<BHB', 1, opcode, len(params)) + params)

    def event(self, code, data):
        if code == 4:  # Connection Request
            self.command(0x0409, data[:6] + b'\x01')
        elif code == 3 and not data[0]:
            self.reset()
            self.handle = int.from_bytes(data[1:3], 'little')
            log('ACL connected')
        elif code == 0x17:
            if data[:6] in self.bonds:
                self.command(0x040b, data[:6] + self.bonds[data[:6]])
            else:
                self.command(0x040c, data[:6])
        elif code == 0x16:
            if data[:6] in self.bonds:
                raise RuntimeError('unexpected PIN on a bonded PAN connection')
            self.command(0x040d, data[:6] + bytes([len(self.pin)]) + self.pin.ljust(16, b'\0'))
        elif code == 0x18:
            self.new_bond = data[:22]
            log('paired')
        elif code == 8:
            self.encrypted = data[0] == 0 and data[3] != 0
            if self.encrypted and self.new_bond:
                self.bonds[self.new_bond[:6]] = self.new_bond[6:]
            log(f'encryption {self.encrypted}')
        elif code == 5:
            self.reset()
            log('ACL disconnected')

    def send(self, cid, payload):
        frame = struct.pack('<HH', len(payload), cid) + payload
        # btvirt reports 192 octets per ACL packet.
        for start in range(0, len(frame), 192):
            part = frame[start:start + 192]
            flags = 0x1000 if start else 0x2000
            self.sock.sendall(struct.pack('<BHH', 2, flags | self.handle, len(part)) + part)

    def signal(self, code, ident, params):
        self.send(1, struct.pack('<BBH', code, ident, len(params)) + params)

    def signaling(self, payload):
        while len(payload) >= 4:
            code, ident, length = struct.unpack_from('<BBH', payload)
            data, payload = payload[4:4 + length], payload[4 + length:]
            if code == 2:  # L2CAP Connection Request
                psm, source = struct.unpack('<HH', data)
                result = 2 if psm != 15 else 3 if not self.encrypted else 0
                self.signal(3, ident, struct.pack('<HHHH', 0 if result else CID, source, result, 0))
                if not result:
                    self.remote = source
                    self.signal(4, 1, struct.pack('<HHBBH', source, 0, 1, 2, BNEP_MTU))
            elif code == 4 and self.remote:
                self.signal(5, ident, struct.pack('<HHH', self.remote, 0, 0))
            elif code == 6:
                self.signal(7, ident, data)
                self.active = False
            elif code == 8:
                self.signal(9, ident, data)
            elif code == 10:
                self.signal(11, ident, data[:2] + b'\x01\x00')  # unsupported info
            elif code not in (1, 5, 7, 9, 11):
                self.signal(1, ident, bytes(2))

    def bnep(self, frame):
        kind = frame[0] & 127
        if kind == 1:
            cmd = frame[1]
            if cmd == 1:
                self.active = frame[2:7] == bytes.fromhex('0211161115')
                self.send(self.remote, bytes([1, 2, 0, 0 if self.active else 1]))
                log(f'BNEP setup {self.active}')
            elif cmd in (3, 5):
                self.send(self.remote, bytes([1, cmd + 1, 0, 0]))
            return
        if not self.active or kind not in (0, 2, 3, 4):
            return
        offset = {0: 13, 2: 1, 3: 7, 4: 7}[kind]
        proto = frame[offset:offset + 2]
        offset += 2
        more = frame[0] & 128
        while more and offset + 2 <= len(frame):
            more = frame[offset] & 128
            offset += 2 + frame[offset + 1]
        reply = network(self.mac, int.from_bytes(proto, 'big'), frame[offset:])
        if reply:
            self.send(self.remote, b'\x02' + proto + reply)

    def acl(self, flags, data):
        if flags & 0xfff != self.handle:
            return
        if flags & 0x3000 != 0x1000:
            self.buffer.clear()
        self.buffer.extend(data)
        if len(self.buffer) < 4:
            return
        size, cid = struct.unpack_from('<HH', self.buffer)
        if len(self.buffer) == size + 4:
            payload = bytes(self.buffer[4:])
            self.buffer.clear()
            if cid == 1:
                self.signaling(payload)
            elif cid == CID and self.remote and self.encrypted and payload:
                self.bnep(payload)

    def serve(self, read):
        while True:
            kind = read(self.sock, 1)[0]
            if kind == 4:
                code, count = read(self.sock, 2)
                self.event(code, read(self.sock, count))
            elif kind == 2:
                handle, count = struct.unpack('<HH', read(self.sock, 4))
                self.acl(handle, read(self.sock, count))
            else:
                raise ValueError(f'unexpected H4 kind {kind}')


@contextmanager
def serve_nap(sock, addr, pin, read):
    nap = Nap(sock, addr, pin)
    sock.settimeout(None)
    with ThreadPoolExecutor(max_workers=1) as pool:
        worker = pool.submit(nap.serve, read)
        try:
            yield
        finally:
            sock.shutdown(socket.SHUT_RDWR)
            try:
                worker.result()
            except EOFError:
                pass
