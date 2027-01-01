#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The files of the Nano J2ME package when the power or the room runs out, and its HTTP (test_nano.c).

  test_nano.py TEST_NANO WORK     # needs a javac; skips without one

Compiles NanoStoreMIDlet.java as packages/nano/test.py compiles its MIDlet and runs TEST_NANO with it.
"""
import shutil
import subprocess
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from threading import Thread
from zipfile import ZipFile

import test_midp

ROOT = Path(__file__).resolve().parents[3]
NAME = 'NanoStoreMIDlet'


def pack(work, name, extra=''):
    path = work / (name + '.jar')
    with ZipFile(path, 'w') as jar:
        jar.writestr('META-INF/MANIFEST.MF',
                     f'Manifest-Version: 1.0\r\nMIDlet-1: {NAME},,{NAME}\r\n'
                     f'MIDlet-Name: {NAME}\r\nMIDlet-Version: 1.0\r\nMIDlet-Vendor: FW89\r\n'
                     'MicroEdition-Configuration: CLDC-1.1\r\n'
                     f'MicroEdition-Profile: MIDP-2.0\r\n{extra}\r\n')
        jar.write(work / (NAME + '.class'), NAME + '.class')
    return path


def http(test, work):
    """An address arrives whole, however long its query is, or not at all."""
    asked = []

    class Server(BaseHTTPRequestHandler):
        def do_GET(self):
            asked.append(self.path)
            self.send_response(200)
            self.send_header('Content-Length', '0')
            self.end_headers()

        def log_message(self, *args):
            pass

    with HTTPServer(('127.0.0.1', 0), Server) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        jar = pack(work, 'http', f'port: {server.server_port}\r\n')
        out = subprocess.run([test, jar, work / 'drive'], capture_output=True, text=True).stdout
        server.shutdown()
    want = ['/score?' + ''.join(chr(ord('a') + i % 26) for i in range(n)) for n in (20, 1500)]
    assert asked == want, ([len(a) for a in asked], out)
    for line in ('Http: 200 query 20', 'Http: 200 query 1500', 'Http: refused 3000'):
        assert line in out, out


def main():
    jdk = test_midp.jdk8()
    javac = jdk / 'bin/javac' if jdk else shutil.which('javac')
    if not javac:
        print('SKIP: no JDK')
        return 77
    test, work = sys.argv[1], Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    subprocess.run([javac, '-source', '8', '-target', '8', '-Xlint:-options', '-d', work,
                    '-sourcepath', f'{ROOT}/test/java/stubs:{ROOT}/services/java/midp/src',
                    Path(__file__).parent / (NAME + '.java')], check=True)
    http(test, work)
    jars = [pack(work, 'store'), pack(work, 'wait', 'wait: yes\r\n'),
            pack(work, 'delete', 'delete: yes\r\n')]
    return subprocess.run([test, *jars, work / 'drive']).returncode


if __name__ == '__main__':
    sys.exit(main())
