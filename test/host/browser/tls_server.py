#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A TLS server for the browser's host tests (test/host/browser/test_fetch.c): the test
certificates of test/fixtures/tls/gen.py, served on 127.0.0.1.

  tls_server.py --cert PEM --key PEM [--port N] [--min VER] [--max VER] [--weak] [--silent]

It prints "PORT <n>" once it listens (a free port unless --port) and serves one connection at a
time until its stdin closes. The pages are the test's: / the HTML page with Content-Length,
/echo?... (the request's path and query as the body), /chunked, /redirect (302 to /), /404, /big
(80 KiB of letters), /close (HTTP/1.0, to the end of the connection, without close_notify).
--min and --max are TLS versions (TLSv1_1, TLSv1_2, TLSv1_3); --weak allows the old versions'
ciphers at OpenSSL's security level 0 (the TLS 1.1-only server the client must refuse). --silent
accepts the connection and never speaks TLS, for Cancel and the timeout.
"""
import argparse
import select
import socket
import ssl
import sys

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
    head, body = answer(path if path.startswith('/echo') else path.split('?')[0])
    tls.sendall(head + body)
    try:
        tls.unwrap()  # close_notify, as a server that speaks TLS properly does
    except (ssl.SSLError, OSError):
        pass


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--cert', required=True)
    p.add_argument('--key', required=True)
    p.add_argument('--port', type=int, default=0)
    p.add_argument('--min', default=None)
    p.add_argument('--max', default=None)
    p.add_argument('--weak', action='store_true')
    p.add_argument('--silent', action='store_true', help='accept, never speak TLS')
    a = p.parse_args()

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(a.cert, a.key)
    for name, value in (('minimum_version', a.min), ('maximum_version', a.max)):
        if value:
            setattr(ctx, name, getattr(ssl.TLSVersion, value))
    if a.weak:
        ctx.set_ciphers('ALL:@SECLEVEL=0')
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
            serve(ctx.wrap_socket(conn, server_side=True))
        except (ssl.SSLError, OSError) as e:
            print(f'tls_server: {e}', file=sys.stderr, flush=True)
        finally:
            conn.close()


if __name__ == '__main__':
    main()
