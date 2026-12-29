# SPDX-License-Identifier: MIT
"""Run the E71 playback test with one optional delay returning HCI completions."""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path('test/emu').resolve()))
import playback_test as play  # noqa: E402

air = play.bt_air


class Peer(air.Radio):
    delay = 0

    def copy(self, src, dst):
        # H4 from btvirt to the BRF6150. Keep the packet bytes and order.
        try:
            while True:
                kind = air.exactly(src, 1)
                if kind == b'\x04':
                    header = air.exactly(src, 2)
                    size = header[1]
                elif kind == b'\x02':
                    header = air.exactly(src, 4)
                    size = int.from_bytes(header[2:], 'little')
                else:
                    raise ValueError(f'Unexpected H4 type {kind!r}')
                data = kind + header + air.exactly(src, size)
                if hold and not Peer.delay and self.packets >= 450 and data[:2] == b'\x04\x13':
                    start = self.clock.now()
                    until = time.monotonic() + 15
                    while self.clock.now() - start < .70 and time.monotonic() < until:
                        time.sleep(.002)
                    Peer.delay = self.clock.now() - start
                    print(f'Host delayed HCI event 0x13 for {Peer.delay * 1000:.0f} ms of phone time')
                dst.sendall(data)
                self.returned(data)
                # Only status and opcode, never device addresses, handles or media.
                if data[:2] in (b'\x04\x0e', b'\x04\x0f') and len(data) >= 7:
                    complete = data[1] == 0x0e
                    opcode = int.from_bytes(data[4:6] if complete else data[5:7], 'little')
                    if opcode in (0x0809, 0x080d, 0x0c2d, 0x1401, 0x1403, 0x1405, 0x1406):
                        status = data[6] if complete else data[3]
                        print(f'btvirt answered 0x{opcode:04x} with 0x{status:02x}')
        except OSError:
            return


if __name__ == '__main__':
    if len(sys.argv) != 2 or sys.argv[1] not in ('control', 'hold'):
        sys.exit('Run from FW89 with control or hold')
    hold = sys.argv[1] == 'hold'
    name = f'{Path.cwd().name}-acl-{sys.argv[1]}'
    air.Radio = Peer
    sys.argv[1:] = ['--board', 'e71', '--name', name, '--no-build', '--output', 'sbc',
                    '--kinds', 'wav', '--loads', 'quiet', '--air', '0,0', '--seconds', '18',
                    '--gsm', 'on']
    failed = play.main()
    if hold and Peer.delay < .70:
        sys.exit('The peer did not hold a completion for 700 ms of phone time')
    sys.exit(failed)
