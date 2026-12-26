#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Music on a Bluetooth headset (test/emu/bt_headset.py) while its link ends (doc/audiod.md,
"Output errors"). Another codec picked in Settings: the link is made again and the music goes on
there without a key. The headset switched off: the music pauses, and stays paused when the user
connects the headset again; Play goes on.

  test/emu/bt_codec_switch_test.py --no-build [--board s75] [--name N]
"""
import argparse
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

from uidemo import EMU, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
from bluetooth_test import check_screen  # noqa: E402
from bt_headset import Headset  # noqa: E402
from bt_peer import command, peer  # noqa: E402
import emu  # noqa: E402

FAILED = b'audio: error -107'


def tone(path, seconds, rate=22050):
    second = b''.join(struct.pack('<h', int(9000 * math.sin(2 * math.pi * 441 * i / rate)))
                      for i in range(rate))
    with wave.open(str(path), 'wb') as w:
        w.setparams((1, 2, rate, 0, 'NONE', ''))
        w.writeframes(second * seconds)


class Test:
    def __init__(self, args, sock):
        self.name, self.phone, self.sock = args.name, Phone(args.name, args.board), sock

    def keys(self, *seq):
        for k in seq:
            if err := self.phone.key(k):
                raise RuntimeError(err)

    def console(self, *args):
        if err := self.phone.console(('audio', *args)):
            raise RuntimeError(err)

    def state(self):
        size = self.phone.size()
        assert emu_ok('serial', self.name, '--send', r'fw89 audio status\r', '--expect',
                      'audio: status 0', '--timeout', '30')
        found = self.phone.wait(re.compile(rb'audio: status state=(\w+) pos=(\d+) '), size)
        assert found
        return found[1].decode(), int(found[2])

    def plays(self, headset, what):
        before = headset.packets
        headset.wait(lambda h: h.packets > before + 40, 60)
        state, at = self.state()
        assert state == 'playing', f'{what}: {state}'
        print(f'bluetooth: {what}: playing at {at} ms, codec {headset.codec}', flush=True)
        return at

    def run(self):
        phone = self.phone
        assert phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 180)
        if b'input: END held at start' in phone.log.read_bytes():
            assert phone.wait(re.compile(rb'input: END released'), 0, 60)
        if err := phone.command('test-cfg trace=1 hold=1 noanim=1 lang=en theme=dark'):
            raise RuntimeError(err)
        self.keys('center', 'hash', 'up', 'center', 'center')
        assert phone.wait(re.compile(rb'controller ready '), 0, 60)
        check_screen(phone, 'on')
        headset = Headset(self.sock)
        headset.caps[0x0c] = headset.caps[0x0c][:-1] + b'\x2f'  # bitpool 47 at most: no SBC High above AAC in the menu
        headset.start()
        self.keys('down', 'center')
        check_screen(phone, 'found')
        self.keys('down', 'center', 'soft_right', 'center', 'soft_left')
        assert phone.wait(re.compile(rb'ui: shown bt-incoming'), 0, 60)
        self.keys(*'1234', 'center')
        headset.wait(lambda h: h.playing, 60)
        headset.delay = 2
        self.console('play', '/card/tone.wav')
        at = self.plays(headset, 'connected')

        # The device's page: Disconnect, Mode, the codec: Automatic (the default), SBC, AAC, ...
        for choice, codec in ((1, 'sbc'), (2, 'aac')):
            size, links = phone.size(), headset.links
            self.keys('center', *['down'] * 2, 'center', *['down'] * choice, 'center')
            headset.wait(lambda h: h.links > links and h.playing and h.codec == codec, 60)
            after = self.plays(headset, f'{codec} picked')
            assert after >= at, (at, after)
            at = after
            log = phone.log.read_bytes()[size:]
            assert b'audiod: the headset is back after' in log and FAILED not in log, log[-3000:]

        size, links = phone.size(), headset.links
        headset.suspend()
        assert phone.wait(re.compile(FAILED), size, 60), 'the headset went, the music did not pause'
        assert self.state()[0] == 'paused'
        # Without a link the device is below Add device and My device; Connect is its first row.
        self.keys('down', 'down', 'center', 'center')
        headset.wait(lambda h: h.links > links and h.playing, 60)
        emu.phone_sleep(self.name, 3)
        assert self.state()[0] == 'paused', 'the music went on by itself'
        print('bluetooth: switched off and connected again: paused', flush=True)
        self.console('resume')
        self.plays(headset, 'Play')
        headset.stop()
        headset.check()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--board', default='s75')
    ap.add_argument('--name', default='bt-codec-switch')
    ap.add_argument('--no-build', action='store_true')
    args = ap.parse_args()
    fw89 = [sys.executable, ROOT / 'tools/fw89.py']
    if not args.no_build:
        run(fw89 + ['build', '--board', args.board, '--debug'])
    with tempfile.TemporaryDirectory(prefix='fw89-bt-', dir=ROOT / 'build') as tmp:
        tmp = Path(tmp)
        for d in ('data', 'card'):
            (tmp / d).mkdir()
        tone(tmp / 'card/tone.wav', 240)
        run(fw89 + ['flash', '--board', args.board, '--debug', '--base',
                    os.environ[f'FW89_FULLFLASH_{args.board.upper()}'], '--out', tmp / 'flash.bin',
                    '--data-dir', tmp / 'data'])
        with peer(tmp / 'net', expose_socket=True) as (path, sock):
            command(sock, 0x0c24, bytes.fromhex('180404'))
            run(EMU + ['start', args.name, '--device', f'siemens-{args.board}', '--flash',
                       tmp / 'flash.bin', '--serial',
                       '--gsm', 'off', '--bt-socket', path, '--sdcard', tmp / 'card'])
            try:
                Test(args, sock).run()
            except (AssertionError, RuntimeError, TimeoutError) as e:
                print(f'FAIL {e}', flush=True)
                return 1
            finally:
                subprocess.run([*map(str, EMU), 'stop', args.name], check=False)
    shutil.rmtree(ROOT / 'build/run' / args.name, ignore_errors=True)
    print('PASS: a codec change keeps the music playing, a headset that goes away does not', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
