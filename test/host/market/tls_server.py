#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A TLS server for the market client's host tests (test/host/market/test_fetch.c): the test
certificates of test/fixtures/tls/gen.py, served on 127.0.0.1.

  tls_server.py --cert PEM --key PEM [--port N] [--min VER] [--max VER] [--weak] [--silent]
                [--trickle SECONDS]

It prints "PORT <n>" once it listens (a free port unless --port) and serves one connection at a
time until its stdin closes. The pages are the test's: / the HTML page with Content-Length,
/echo?... (the request's path and query as the body), /chunked, /redirect (302 to /), /404, /big
(80 KiB of letters), /record (15000 bytes: one TLS record), /close (HTTP/1.0, to the end of the
connection, without close_notify).
--min and --max are TLS versions (TLSv1_1, TLSv1_2, TLSv1_3); --weak allows the old versions'
ciphers and keys at OpenSSL's security level 0 (the TLS 1.1-only server the client must refuse,
gen.py's RSA-1024 "worst" certificate). --silent
accepts the connection and never speaks TLS, for Cancel and the timeout. --trickle sends the
answer's TLS bytes 2000 at a time, SECONDS apart: a record that takes longer to arrive than the
client's timeout, with bytes all along (GPRS).
"""
import argparse
import io
import select
import socket
import ssl
import sys
import time
import zipfile
from pathlib import Path

BODY = b'<html><body><p>Hello, <b>phone</b>!</p></body></html>'


def answer(path):
    """The HTTP answer for a path: (head, body, keep_open)."""
    if path == '/' or path == '/index.html':
        return (f'HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n'
                f'Content-Length: {len(BODY)}\r\nConnection: close\r\n\r\n').encode(), BODY
    if path.startswith('/echo'):
        return (f'HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: {len(path)}\r\n'
                f'Connection: close\r\n\r\n').encode(), path.encode()
    if path == '/chunked':
        return (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n'
                b'C\r\n<html><body>\r\nE\r\n<p>phone!</p>\n\r\n7\r\n</body>\r\n0\r\n\r\n'), b''
    if path == '/redirect':
        return b'HTTP/1.1 302 Found\r\nLocation: /index.html\r\nContent-Length: 0\r\n\r\n', b''
    if path == '/404':
        return (b'HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\nContent-Length: 9\r\n'
                b'Connection: close\r\n\r\nnot found'), b''
    if path == '/big':
        return (b'HTTP/1.1 200 OK\r\nContent-Length: 81920\r\nConnection: close\r\n\r\n',
                b''.join(bytes([ord('a') + i % 26]) * 1024 for i in range(80)))
    if path == '/record':
        return (b'HTTP/1.1 200 OK\r\nContent-Length: 15000\r\nConnection: close\r\n\r\n',
                bytes(ord('a') + i % 26 for i in range(15000)))
    if path == '/close':
        return b'HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n' + BODY, b''
    return b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n', b''


def serve(tls):
    """One request, one answer. Returns when the connection is done."""
    req = b''
    while b'\r\n\r\n' not in req and len(req) < 4096:
        data = tls.recv(1024)
        if not data:
            return
        req += data
    line = req.split(b'\r\n')[0].split()
    path = line[1].decode() if len(line) > 1 else '/'
    if path == '/stall':
        # One full record and a short tail remain. Leave the socket open without
        # sending either. The first retry must precede the ordinary 1.5 s timeout.
        assert b'Connection: keep-alive\r\n' in req
        size, cut = 573848, 556680
        body = b''.join(bytes([97 + i % 26]) * 1024 for i in range(561))[:size]
        if b'Range:' not in req:
            tls.sendall(f'HTTP/1.1 200 OK\r\nContent-Length: {size}\r\n'
                        'Accept-Ranges: bytes\r\n\r\n'.encode())
            tls.sendall(body[:cut])
            tls.settimeout(1.3)
            try:
                assert not tls.recv(1)
            except TimeoutError as err:
                raise AssertionError('client did not reconnect early') from err
        else:
            assert f'Range: bytes={cut}-\r\n'.encode() in req
            tls.sendall(f'HTTP/1.1 206 Partial Content\r\nContent-Length: {size - cut}\r\n'
                        f'Content-Range: bytes {cut}-{size - 1}/{size}\r\n\r\n'.encode())
            tls.sendall(body[cut:])
        return
    if path == '/v1/logs':
        headers, _, data = req.partition(b'\r\n\r\n')
        assert line == [b'POST', b'/v1/logs', b'HTTP/1.1']
        assert b'User-Agent: FW89/0123456789abcd+ (EL71abc)\r\n' in headers
        length = int(headers.split(b'Content-Length: ')[1].split(b'\r\n')[0])
        assert length > 65536
        while len(data) < length:
            block = tls.recv(4096)
            if not block:
                return
            data += block
        assert len(data) == length
        if b'multipart/form-data' in headers:
            boundary = headers.split(b'boundary=')[1].split(b'\r\n')[0]
            start, note, archive, end = data.split(b'--' + boundary)
            assert not start and end == b'--\r\n'
            assert b'name="description"' in note and b'name="logs"' in archive
            assert note.split(b'\r\n\r\n')[1] == 'It froze\nЗависло\r\n'.encode()
            data = archive.split(b'\r\n\r\n', 1)[1][:-2]
        else:
            assert b'Content-Type: application/zip' in headers
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            assert sorted(z.namelist()) == ['logs/dmesg.log', 'logs/sub/crash.log']
            for name in z.namelist():
                assert z.read(name) == Path(name).read_bytes()
        tls.sendall(b'HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n')
        return
    head, body = answer(path if path.startswith('/echo') else path.split('?')[0])
    tls.sendall(head + body)
    try:
        tls.unwrap()  # close_notify, as a server that speaks TLS properly does
    except (ssl.SSLError, OSError):
        pass


def serve_trickled(conn, ctx, pause):
    """serve() through memory buffers, so that the answer's bytes can be paced."""
    inc, out = ssl.MemoryBIO(), ssl.MemoryBIO()
    tls = ctx.wrap_bio(inc, out, server_side=True)

    def flush(step=0):
        data = out.read()
        for i in range(0, len(data), step or len(data) or 1):
            conn.sendall(data[i:i + (step or len(data))])
            if step:
                time.sleep(pause)

    def call(fn, *args):
        while True:
            try:
                return fn(*args)
            except ssl.SSLWantReadError:
                flush()
                data = conn.recv(4096)
                if not data:
                    raise OSError('the client closed')
                inc.write(data)

    call(tls.do_handshake)
    flush()
    req = b''
    while b'\r\n\r\n' not in req and len(req) < 4096:
        req += call(tls.read, 1024)
    line = req.split(b'\r\n')[0].split()
    head, body = answer(line[1].decode() if len(line) > 1 else '/')
    tls.write(head + body)
    flush(2000)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--cert', required=True)
    p.add_argument('--key', required=True)
    p.add_argument('--port', type=int, default=0)
    p.add_argument('--min', default=None)
    p.add_argument('--max', default=None)
    p.add_argument('--weak', action='store_true')
    p.add_argument('--silent', action='store_true', help='accept, never speak TLS')
    p.add_argument('--trickle', type=float, default=0, metavar='SECONDS')
    a = p.parse_args()

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    if a.weak:
        ctx.set_ciphers('ALL:@SECLEVEL=0')
    ctx.load_cert_chain(a.cert, a.key)
    for name, value in (('minimum_version', a.min), ('maximum_version', a.max)):
        if value:
            setattr(ctx, name, getattr(ssl.TLSVersion, value))
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('127.0.0.1', a.port))
    s.listen(4)
    print(f'PORT {s.getsockname()[1]}', flush=True)
    stdin = sys.stdin.buffer
    while True:
        ready, _, _ = select.select([s, stdin], [], [])
        if stdin in ready and not stdin.read(1):
            return  # the test closed our stdin: done
        if s not in ready:
            continue
        try:
            conn, _ = s.accept()
        except OSError:
            return
        if a.silent:
            # Hold the connection open until the client gives up: its FIN ends our recv.
            conn.settimeout(30)
            try:
                while conn.recv(1024):
                    pass
            except OSError:
                pass
            conn.close()
            continue
        try:
            if a.trickle:
                serve_trickled(conn, ctx, a.trickle)
            else:
                serve(ctx.wrap_socket(conn, server_side=True))
        except (ssl.SSLError, OSError) as e:
            print(f'tls_server: {e}', file=sys.stderr, flush=True)
        finally:
            conn.close()


if __name__ == '__main__':
    main()
