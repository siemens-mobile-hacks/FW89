# SPDX-License-Identifier: MIT
"""Exercise the device protocol using an isolated, unmodified Android Platform Tools server."""
import os
from pathlib import Path
import pty
import socket
import struct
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
    assert b'sendrecv_v2_lz4' in run('features')
    assert run('shell', 'ps') == b'task list\n'
    run('shell', 'invalid', status=7)
    assert b'test log' in run('logcat', '-d')
    shell = subprocess.run([*adb, '-s', device, 'shell', '-tt'], input=b'ps\rexit\r',
                           capture_output=True, timeout=4)
    assert shell.stdout == b'fw89$ ps\r\ntask list\r\nfw89$ exit\r\n', shell
    assert run('exec-out', 'ps') == b'task list\n'
    with child(*adb, '-s', device, 'shell', 'fw89 dmesg -w') as logs:
        assert b'test log' in logs.stdout.readline()
        assert b'task list' in run('exec-out', 'ps')
        src = root / 'data'
        src.write_bytes(os.urandom(78901))
        dest = root / 'onphone' / 'file.bin'
        run('push', '-z', 'lz4', str(src), str(dest))
        run('pull', '-z', 'lz4', str(dest), str(root / 'back'))
        assert (root / 'back').read_bytes() == src.read_bytes()
        for opts, data in [(['-z', 'lz4'], b''), (['-Z'], os.urandom(65537)),
                           (['-z', 'lz4'], (b'linked-blocks' * 13000) + b'!')]:
            src.write_bytes(data)
            run('push', *opts, str(src), str(dest))
            run('pull', *opts, str(dest), str(root / 'back'))
            assert (root / 'back').read_bytes() == data
        src.write_bytes(b'replacement' * 2000)
        run('push', str(src), str(dest))
        folder = root / ('dir-' + device.split(':')[1])
        run('pull', str(dest.parent), str(folder))
        assert (folder / dest.name).read_bytes() == src.read_bytes()
        nested = dest.parent / 'fw89var' / 'logs'
        nested.mkdir(parents=True, exist_ok=True)
        (nested / 'boot.txt').write_bytes(b'boot\n')
        relative = str(dest.parent).lstrip('/') + '/fw89var'
        run('push', str(src), relative + '/')
        assert (nested.parent / src.name).read_bytes() == src.read_bytes()
        assert b'logs' in run('ls', relative)
        assert b'boot.txt' in run('ls', relative + '/logs/../logs')
        tree = root / ('relative-' + device.split(':')[1])
        run('pull', relative, str(tree))
        assert (tree / 'logs' / 'boot.txt').read_bytes() == b'boot\n'
        run('pull', relative + '/missing', str(tree), status=1)
        assert b'task list' in run('shell', 'ps')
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
                assert data[4] == 0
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
        bridge.negotiate(adapter, None, 921600)
        assert adapter.requested == [921600, 460800] and adapter.baudrate == 460800
        bridge.negotiate(adapter, None, 460800)
        assert adapter.requested[-1] == 0
    for block in (bytes(range(256)), b'a' * 1024, b'abc' * 300, os.urandom(1024)):
        packet = bridge.frame(0, block)
        assert int.from_bytes(packet[:2], 'little') == len(block)
        assert packet[8:] == block


def sync_checks(root):
    path = root / 'raw,file'
    name = os.fsencode(path)
    done = b'DONE' + bytes(4)

    def packet(tag, data):
        return struct.pack('<4sI', tag, len(data)) + data

    def sync(data, error=False, rename=None, usb_card=False):
        env = dict(os.environ)
        if usb_card:
            env['FW89_TEST_USB_CARD'] = '1'
        if rename:
            env['FW89_TEST_RENAME'] = rename
        result = subprocess.run([SERVER, '--sync'], input=data + b'QUIT' + bytes(4), env=env,
                                capture_output=True, timeout=5)
        assert result.returncode == int(error), result.stderr
        if error:
            assert result.stdout.startswith(b'FAIL')
        return result.stdout

    assert sync(packet(b'STAT', b'dev/null'))[:4] == b'STAT'
    assert sync(packet(b'RECV', b'/dev/null')) == done
    assert sync(packet(b'STAT', b'missing/' + b'x' * 600)) == b'STAT' + bytes(12)
    assert sync(packet(b'LIST', b'missing/no-such-directory')) == b'DONE' + bytes(16)
    card = packet(b'SEND', b'card//FW89-test.upd89,33188')
    assert sync(card, error=True).endswith(b'memory card is not mounted')
    assert b'turn off Disk sharing' in sync(card, error=True, usb_card=True)
    for invalid in (b'', b'/', b'..', b'/dev/null', b'dev/null', b'./dev/null', b'//dev/null',
                    name + b'/..', name + b'/../other', name + b'/', name + b'/.'):
        assert sync(packet(b'SEND', invalid + b',33188'), error=True).endswith(b'invalid upload path')
    legacy = packet(b'SEND', name.lstrip(b'/') + b',33188') + packet(b'DATA', b'old') + done
    assert sync(legacy, error=True, rename='lost').endswith(b'upload verification failed')
    assert not path.exists() and not list(root.glob('.adb-*'))
    assert sync(legacy + packet(b'RECV', name)) == b'OKAY' + bytes(4) + packet(b'DATA', b'old') + done

    replacement = packet(b'SEND', name + b',33188') + packet(b'DATA', b'new bytes')
    sync(replacement, error=True)
    assert path.read_bytes() == b'old' and not list(root.glob('.adb-*'))
    sync(replacement + done, error=True, rename='restore')
    backup, = root.glob('.adb-*')
    assert backup.suffix == '.old' and backup.read_bytes() == b'old' and not path.exists()
    backup.rename(path)
    sync(replacement + done, error=True, rename='rollback')
    assert path.read_bytes() == b'old' and not list(root.glob('.adb-*'))
    path.chmod(0o444)
    sync(replacement + done, error=True)
    assert path.read_bytes() == b'old' and not list(root.glob('.adb-*'))
    path.chmod(0o644)
    assert sync(replacement + done, rename='sieffs') == b'OKAY' + bytes(4)
    assert path.read_bytes() == b'new bytes' and not list(root.glob('.adb-*'))
    assert sync(legacy, rename='sieffs') == b'OKAY' + bytes(4)
    send = packet(b'SND2', name.lstrip(b'/')) + struct.pack('<4sII', b'SND2', 0o100644, 2)
    recv = packet(b'RCV2', name) + b'RCV2'
    header = bytes.fromhex('04224d184040c0')
    raw = struct.pack('<I', 0x80000008) + b'abcdefgh'
    match = struct.pack('<I', 9) + bytes([4, 8, 0, 0x50]) + b'12345'
    frame = header + raw + match + bytes(4)
    for invalid in (b'bad', frame[:-1], frame + b'x', header + match + bytes(4),
                    header + struct.pack('<I', 65537), header + raw + match[:5] + bytes(12)):
        sync(send + packet(b'DATA', invalid) + done, error=True)
        assert path.read_bytes() == b'old' and not list(root.glob('.adb-*'))
    sync(recv + struct.pack('<I', 4), error=True)
    split = b''.join(packet(b'DATA', bytes([byte])) for byte in frame)
    assert sync(send + split + done) == b'OKAY' + bytes(4)
    expected = b'abcdefghabcdefgh12345'
    assert sync(recv + bytes(4)) == packet(b'DATA', expected) + done
    # A full raw block after a short one wraps the dictionary. The match
    # reaches back across that boundary and the DATA split bisects a block.
    full = os.urandom(65536)
    wrapped = header + raw + struct.pack('<I', 0x80010000) + full + match + bytes(4)
    chunks = packet(b'DATA', wrapped[:65536]) + packet(b'DATA', wrapped[65536:])
    assert sync(send + chunks + done) == b'OKAY' + bytes(4)
    assert path.read_bytes() == b'abcdefgh' + full + full[-8:] + b'12345'
    path.write_bytes(expected * 5000)
    wire = sync(recv + struct.pack('<I', 2))
    assert wire.startswith(packet(b'DATA', bytes.fromhex('04224d18604082')))
    assert wire.endswith(done) and len(wire) < path.stat().st_size // 4


def main():
    serial_checks()
    adb = [ADB, '-P', str(port())]
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as d:
        root = Path(d).resolve()
        sync_checks(root)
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
