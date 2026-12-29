# SPDX-License-Identifier: MIT
"""Exercise the device protocol using an isolated, unmodified Android Platform Tools server."""
import os
from pathlib import Path
import pty
import socket
import subprocess
import sys
import tempfile
import tty
from contextlib import contextmanager

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
from adb_host import convert

SERVER, ADB = sys.argv[1:]


def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


@contextmanager
def child(*args, **kwargs):
    proc = subprocess.Popen(args, stdout=subprocess.PIPE, **kwargs)
    try:
        yield proc
    finally:
        proc.terminate()
        proc.wait(timeout=4)
        proc.stdout.close()


def exercise(adb, device, root):
    def run(*args, status=0):
        r = subprocess.run([*adb, '-s', device, *args], capture_output=True, timeout=12)
        print(args, r.returncode, r.stdout[:90], r.stderr[:90], flush=True)
        assert r.returncode == status
        return r.stdout

    run('connect', device)
    assert b'EL71' in run('devices', '-l')
    assert b'task list' in run('shell', 'ps')
    run('shell', 'invalid', status=7)
    assert b'test log' in run('logcat', '-d')
    shell = subprocess.run([*adb, '-s', device, 'shell', '-tt'], input=b'ps\rexit\r',
                           capture_output=True, timeout=4)
    assert b'task list' in shell.stdout, shell
    with child(*adb, '-s', device, 'shell', 'fw89 dmesg -w') as logs:
        assert b'test log' in logs.stdout.readline()
        assert b'task list' in run('exec-out', 'ps')
        src = root / 'data'
        src.write_bytes(os.urandom(78901))
        dest = root / 'onphone' / 'file.bin'
        run('push', str(src), str(dest))
        run('pull', str(dest), str(root / 'back'))
        assert (root / 'back').read_bytes() == src.read_bytes()
        src.write_bytes(b'replacement' * 2000)
        run('push', str(src), str(dest))
        folder = root / ('dir-' + device.split(':')[1])
        run('pull', str(dest.parent), str(folder))
        assert (folder / dest.name).read_bytes() == src.read_bytes()
    for mode in ('forward', 'reverse'):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            s.listen()
            s.settimeout(3)
            p = int(run(mode, 'tcp:0', f'tcp:{s.getsockname()[1]}'))
            with socket.create_connection(('127.0.0.1', p), timeout=3) as client:
                client.sendall(b'abc')
                with s.accept()[0] as peer:
                    peer.settimeout(3)
                    assert peer.recv(3) == b'abc'
                    peer.sendall(b'xyz')
                    assert client.recv(3) == b'xyz'
            run(mode, '--remove', f'tcp:{p}')
    run('disconnect', device)


def serial_checks():
    import adb_bridge as bridge
    from unittest.mock import patch

    class Adapter:
        baudrate = 115200
        received = bytearray()
        requested = []

        def write(self, data):
            if data.startswith(b'\x03'):
                self.received.extend(b'FW89-ADB/2 115200 460800 921600 3250000\n')
            elif len(data) == 5:
                rate = int.from_bytes(data[:4], 'little')
                self.requested.append(rate)
                probe = bytes(((i * 73) ^ (i >> 2)) & 255 for i in range(512))
                self.received.extend(b'GO\n' + (bytes(512) if rate == 921600 else probe))
            else:
                assert len(data) == 512
                self.received.extend(b'OK\n')

        def read(self, n):
            data = self.received[:n]
            del self.received[:n]
            return data

        def reset_input_buffer(self):
            self.received.clear()

    adapter = Adapter()
    with patch.object(bridge.time, 'sleep'):
        bridge.negotiate(adapter, None, 921600, True)
        assert adapter.requested == [921600, 460800] and adapter.baudrate == 460800
        bridge.negotiate(adapter, None, 460800, False)
        assert adapter.requested[-1] == 0
    for block in (bytes(range(256)), b'a' * 1024, b'abc' * 300, os.urandom(1024)):
        assert bridge.unpack(bridge.pack(block)) == block
        assert len(bridge.frame(0, block, True)) <= len(block) + 8
    assert len(bridge.frame(0, b'a' * 1024, True)) < 64
    for invalid in (b'\x80', b'\x80\0\0', b'\x03a', b'\0a' + b'\xff\1\0' * 8):
        try:
            bridge.unpack(invalid)
        except OSError:
            continue
        raise AssertionError('invalid compressed data accepted')


def main():
    serial_checks()
    adb = [ADB, '-P', str(port())]
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as d:
        root = Path(d).resolve()
        os.environ['HOME'] = str(root)
        os.environ.pop('ADB_VENDOR_KEYS', None)
        try:
            subprocess.run([*adb, 'start-server'], check=True)
            public = root / '.android/adbkey.pub'
            key = root / 'adb.host'
            key.write_bytes(convert(public.read_bytes()))
            for args in ([], [key]):
                with child(SERVER, *args, cwd=root) as server:
                    device = '127.0.0.1:' + server.stdout.readline().decode().strip()
                    exercise(adb, device, root)
                    assert server.wait(3) == 0
            key.write_bytes(b'\0' * 256)
            with child(SERVER, key, cwd=root) as server:
                device = '127.0.0.1:' + server.stdout.readline().decode().strip()
                with child(*adb, 'connect', device):
                    assert server.wait(5) == 0
                    devices = subprocess.check_output([*adb, 'devices'])
                    assert (device + '\tdevice').encode() not in devices
            master, slave = pty.openpty()
            tty.setraw(slave)
            try:
                with child(SERVER, 'serial', str(master), pass_fds=(master,), cwd=root) as server, \
                     child(sys.executable, ROOT / 'tools/adb_bridge.py', '--port', os.ttyname(slave),
                           '--listen', '0') as bridge:
                    device = bridge.stdout.readline().decode().split()[-1]
                    exercise(adb, device, root)
                    os.write(slave, b'\xff' * 8)
                    assert server.wait(3) == 0
            finally:
                os.close(master)
                os.close(slave)
        finally:
            subprocess.run([*adb, 'kill-server'])


if __name__ == '__main__':
    main()
