# SPDX-License-Identifier: MIT
"""The start of the virtual Bluetooth network (tools/emu/bt_peer.py). Runs without btvirt."""
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/emu'))
import bt_peer  # noqa: E402

LATE = f'''#!{sys.executable}
import socket, sys, time
if sys.argv[1] == '-h':
    print('-s[path')
    sys.exit()
s = socket.socket(socket.AF_UNIX)
s.bind(sys.argv[1][2:] + '/bt-server-bredr')
time.sleep(.4)
s.listen()
f = s.accept()[0].makefile('rwb')
while head := f.read(4):
    f.read(head[3])
    f.write(bytes([4, 0x0e, 10, 1]) + head[1:3] + bytes(7))
    f.flush()
'''


class Start(unittest.TestCase):
    def test_listens_after_its_socket_is_there(self):
        with tempfile.TemporaryDirectory() as tmp:
            btvirt = Path(tmp) / 'btvirt'
            btvirt.write_text(LATE)
            btvirt.chmod(0o755)
            with bt_peer.peer(Path(tmp) / 'net', btvirt=str(btvirt)) as (_, addr):
                self.assertEqual(addr, '00:00:00:00:00:00')


if __name__ == '__main__':
    unittest.main()
