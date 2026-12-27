#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Files that a Bluetooth device sends to the phone, and what the user sees of it (doc/bluetooth.md,
"Receive files"): the progress that comes up by itself, Hide and the way back, Cancel, several files
in a row, a sender that gives up, the card pulled, the keypad locked, and the notices at the end.
--measure times files alone, while the phone plays music, and while the music goes to the sender.

  test/emu/bt_receive_test.py --no-build [--board s75] [--name N] [--lang ru] [--measure]
"""
import argparse
import collections
import os
import queue
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zipfile
from pathlib import Path

from PIL import Image

from uidemo import EMU, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
from bluetooth_files_test import PC, frame, hdr, name, phone_address, words  # noqa: E402
from bluetooth_test import check_screen  # noqa: E402
from bt_codec_switch_test import tone  # noqa: E402
from bt_peer import peer  # noqa: E402
from files_test import SLOT, mtools  # noqa: E402
import emu  # noqa: E402
import gen  # noqa: E402

AVDTP, MEDIA, FILES = 65, 66, 68  # this side's L2CAP channels
PUT, FINAL, ABORT = 2, 0x80, 0xff
CONTINUE, SUCCESS, FORBIDDEN = 0x90, 0xa0, 0xc3
STEP = 4000
APP = 'btreceive/btreceive'


class Sender(PC):
    """A thread reads what the phone sends, so that push() can stop at `limit` bytes of a file, until
    it is raised, while the phone is looked at. With `audio` the phone's music goes to it as well."""

    def __init__(self, sock, phone, page):
        super().__init__(sock, bytes.fromhex('42000001aa00'), '1234')
        self.phone, self.page = phone, page
        self.disconnecting = True  # an end of the link is no error
        self.got = collections.defaultdict(queue.Queue)
        self.packets = 0
        self.streaming = self.stopping = False
        self.failure = None
        self.lock = threading.RLock()
        self.limit = None
        self.go = threading.Condition()
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def serve(self):
        try:
            while not self.stopping:
                if not select.select([self.sock], [], [], .1)[0]:
                    continue
                self.sock.settimeout(20)
                packet = super().pump()
                if packet and packet[0] == MEDIA:
                    self.packets += 1
                elif packet and packet[0] == AVDTP and self.streaming:
                    self.send(self.av, bytes([packet[1][0] | 2, packet[1][1]]))
                elif packet:
                    self.got[packet[0]].put(packet[1])
        except Exception as e:  # noqa: BLE001 - told to the test by check()
            self.failure = e

    def check(self):
        if self.failure:
            raise RuntimeError(f'peer: {self.failure!r}')

    def pump(self):
        """What the base class waits in: the thread does the reading."""
        self.check()
        time.sleep(.02)

    def recv(self, cid):
        for _ in range(600):
            self.check()
            try:
                return self.got[cid].get(timeout=.1)
            except queue.Empty:
                pass
        raise TimeoutError(f'nothing on channel {cid}')

    def send(self, cid, payload):
        with self.lock:
            super().send(cid, payload)

    def wait(self, what, seconds=60):
        end = time.monotonic() + seconds
        while not what():
            if time.monotonic() > end:
                raise TimeoutError('the phone did not come so far')
            self.pump()

    def pair(self, keys):
        """The phone is asked, and then lets this side in for music, which allows files too."""
        for paired in (False, True):
            start = self.phone.size()
            self.command(0x0405, self.page)
            self.wait(lambda: self.handle is not None)
            assert self.phone.wait(re.compile(rb'ui: shown bt-incoming(?:\+toast)? keys '), start, 60)
            if paired:
                keys('left', 'center')
                self.wait(lambda: self.encrypted)
                self.drop()
                return
            self.defer_pin = True
            self.command(0x0411, words(self.handle))
            self.wait(lambda: self.pin_request is not None)
            self.defer_pin = False
            self.event(0x16, self.pin_request)
            self.pin_request = None
            keys('center', *'1234', 'center')
            self.profiles(bytes.fromhex('3514 3508 090001 3503191116 3508 090001 3503191105'))
            self.wait(lambda: self.handle is None)
            assert self.key and self.phone.wait(re.compile(rb'ui: shown bt-paired'), start, 60)
            self.reuse = True
            keys('soft_right')

    def drop(self):
        self.command(0x0406, words(self.handle) + b'\x13')
        self.wait(lambda: self.handle is None)
        self.streaming = False
        self.got.clear()

    def open(self, audio=False):
        if audio:
            self.connect(self.page[:6], audio='sbc')
            self.streaming = True
        else:
            self.command(0x0405, self.page)
            self.wait(lambda: self.encrypted)
        self.addr = (14 << 2) | 3
        self.rf = self.channel(3, FILES)
        self.send(self.rf, frame(3, 0x3f))
        assert self.recv(FILES) == frame(3, 0x73)
        self.send(self.rf, frame(3, 0xef, bytes([0x83, 17, 14]) + bytes.fromhex('f00700bc020007')))
        self.credit = self.recv(FILES)[-2]
        self.send(self.rf, frame(self.addr, 0x3f))
        assert self.recv(FILES) == frame(self.addr, 0x73)
        assert self.recv(FILES)[3] == 0xe3
        self.send(self.rf, frame(3, 0xef, bytes([0xe1, 5, self.addr, 0x8d])))
        assert self.obex(0x80, b'\x10\x00\x10\x00')[0] == SUCCESS

    def close(self):
        assert self.obex(0x81)[0] == SUCCESS
        self.drop()

    def receive_rf(self):
        packet = self.recv(FILES)
        assert packet[0] == self.addr - 2 and packet[1] in (0xef, 0xff), packet
        pos = 3 if packet[2] & 1 else 4
        if packet[1] == 0xff:
            self.credit += packet[pos]
            pos += 1
        return packet[pos:-1]

    def hold(self, limit):
        with self.go:
            self.limit = limit
            self.go.notify_all()

    def push(self, filename, data, length=True, abort_at=None):
        """The last answer: CONTINUE for a file that this side aborted."""
        for i in range(0, max(len(data), 1), STEP):
            with self.go:
                assert self.go.wait_for(lambda at=i: self.limit is None or at < self.limit, 300)
            if abort_at is not None and i >= abort_at:
                assert self.obex(ABORT)[0] == SUCCESS
                return CONTINUE
            final = i + STEP >= len(data)
            head = b''
            if not i:
                head = name(filename) + (b'\xc3' + struct.pack('>I', len(data)) if length else b'')
            body = hdr(0x49 if final else 0x48, data[i:i + STEP])
            answer = self.obex(PUT | FINAL if final else PUT, head + body)[0]
            if answer != (SUCCESS if final else CONTINUE):
                return answer
        return answer


class Task:
    """A call on another thread; result() raises what it raised."""

    def __init__(self, call):
        self.answer, self.error = None, None

        def body():
            try:
                self.answer = call()
            except Exception as e:  # noqa: BLE001 - raised again by result()
                self.error = e
        self.thread = threading.Thread(target=body, daemon=True)
        self.thread.start()

    def result(self, seconds=300):
        self.thread.join(seconds)
        assert not self.thread.is_alive(), 'the sender still waits'
        if self.error:
            raise self.error
        return self.answer

    def failed(self, seconds=300):
        self.thread.join(seconds)
        assert self.error, 'the file went on without a link'


def make_card(img, files):
    size = 256 << 20
    with open(img, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    subprocess.run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '4', '-n', gen.LABEL,
                    '--offset', str(gen.PART_START), str(img),
                    str((size - gen.PART_START * gen.SECTOR) // 1024)],
                   check=True, stdout=subprocess.DEVNULL)
    mtools(['mcopy', '-i', gen.part_spec(img), *map(str, files), '::'])


class Test:
    def __init__(self, args, sock):
        self.args, self.name, self.phone = args, args.name, Phone(args.name, args.board)
        self.sock = sock
        self.shots = ROOT / 'tmp/bt-receive-shots'
        self.shots.mkdir(parents=True, exist_ok=True)

    def keys(self, *seq):
        for k in seq:
            if err := self.phone.key(k):
                raise RuntimeError(err)

    def shot(self, what):
        lang = '' if self.args.lang == 'en' else f'-{self.args.lang}'
        assert emu_ok('shot', self.name, self.shots / f'{self.args.board}-{what}{lang}.png')

    def shown(self, path, start, seconds=30):
        """Waits until PATH, with any toast, is in front."""
        found = self.phone.wait(re.compile(rb'ui: shown %s(\+toast)? keys ' % re.escape(path.encode())),
                                start, seconds)
        assert found, f'{path} did not come: ' + repr(self.screens(start))
        self.phone.path = path

    def screens(self, start):
        return [s.decode() for s in re.findall(rb'ui: shown (\S+) keys', self.phone.log.read_bytes()[start:])]

    def serial(self, line, answer, seconds=30):
        start = self.phone.size()
        assert emu_ok('serial', self.name, '--send', line + r'\r', '--expect', answer, '--timeout', seconds)
        return self.phone.log.read_bytes()[start:].decode('utf-8', 'replace')

    def listing(self, folder='/card/Bluetooth'):
        return self.serial(f'fw89 fs ls {folder}', 'fs: ls ')

    def state(self):
        return re.search(r'ui-state: (\S+) keys', self.serial('fw89 ui-state', r'ui-state: \S+ keys \d+'))[1]

    def start(self):
        phone = self.phone
        assert phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 180)
        if b'input: END held at start' in phone.log.read_bytes():
            assert phone.wait(re.compile(rb'input: END released'), 0, 60)
        if err := phone.command(f'test-cfg trace=1 hold=1 noanim=1 lang={self.args.lang} theme=dark'):
            raise RuntimeError(err)
        self.keys('center', 'hash', 'up', 'center', 'center')
        assert phone.wait(re.compile(rb'controller ready '), 0, 60)
        self.keys('end')
        page = phone_address(self.sock.getpeername()) + bytes.fromhex('18cc0100000001')
        self.pc = Sender(self.sock, phone, page)
        self.pc.pair(self.keys)
        assert self.state() == 'home', self.state()

    # --- The cases ----------------------------------------------------------------------------

    def small(self):
        """Over before a progress would be of use: only the notice, which opens the file."""
        start = self.phone.size()
        self.pc.open()
        assert self.pc.push('note.txt', b'From the PC\n' * 40) == SUCCESS
        self.pc.close()
        self.shown('home+error', start)
        assert not any(APP in s for s in self.screens(start)), self.screens(start)
        self.shot('one-file')
        self.keys('soft_left')
        assert self.phone.path.startswith('viewer/'), self.phone.path
        self.shot('opened')
        self.keys('end')
        print('PASS a small file: a notice without a progress, and it opens the file', flush=True)

    def program(self):
        """Received programs are shown in Files, never run."""
        start = self.phone.size()
        self.pc.open()
        assert self.pc.push('Game.jar', self.args.jar) == SUCCESS
        self.pc.close()
        self.shown('home+error', start)
        self.keys('soft_left')
        assert self.phone.path == 'files/folder', self.phone.path
        self.shot('program')
        log = self.phone.log.read_bytes()[start:]
        assert b'ui: shown j2me' not in log and b'java: ' not in log
        self.keys('end')
        print('PASS a Java program: shown in Files, not started', flush=True)

    def hide(self):
        """The progress over an app, Hide, back through the switcher, the end while it is hidden."""
        self.keys('center', '0')
        before = self.phone.path
        start = self.phone.size()
        self.pc.open()
        self.pc.hold(len(self.args.picture) * 2 // 5)
        push = Task(lambda: self.pc.push('Holiday in the mountains 2026.png', self.args.picture))
        self.shown(APP, start)
        emu.phone_sleep(self.name, 2)
        self.shot('progress')
        self.keys('soft_left')
        assert self.phone.path == before, (self.phone.path, before)
        self.keys('app_switcher')
        emu.phone_sleep(self.name, 1)
        self.shot('switcher')
        self.keys('hash')  # it goes on: the switcher doesn't close it
        self.keys('center')
        assert self.phone.path == APP, self.phone.path
        self.keys('end')
        assert self.phone.path == 'home', self.phone.path
        start = self.phone.size()
        self.pc.hold(None)
        assert push.result() == SUCCESS
        self.pc.close()
        self.shown('home+error', start)
        assert not any(APP in s for s in self.screens(start)), self.screens(start)
        self.shot('picture-notice')
        self.keys('soft_left')
        assert self.phone.path.startswith('pictures/'), self.phone.path
        self.keys('end')
        print('PASS Hide, back through the switcher, END, and the notice opens the picture', flush=True)

    def cancel(self):
        start = self.phone.size()
        self.pc.open()
        self.pc.hold(len(self.args.picture) // 2)
        push = Task(lambda: self.pc.push('Unwanted.png', self.args.picture))
        self.shown(APP, start)
        self.keys('soft_right')
        emu.phone_sleep(self.name, 1)
        assert self.state() == 'home', self.state()
        # Gone at once, though the sender hasn't asked yet.
        assert 'receiving.part' not in self.listing()
        self.pc.hold(None)
        assert push.result() == FORBIDDEN
        assert self.pc.push('Next.txt', b'x') == FORBIDDEN, 'the rest of the batch'
        self.pc.close()
        emu.phone_sleep(self.name, 3)
        assert self.state() == 'home', self.state()
        listing = self.listing()
        assert not any(n in listing for n in ('Unwanted', 'Next', 'receiving')), listing
        print('PASS Cancel: the sender is refused, its next file too, and nothing stays', flush=True)

    def several(self):
        start = self.phone.size()
        self.pc.open()
        for i in range(3):
            assert self.pc.push(f'Photo {i + 1}.png', self.args.picture, length=i != 1) == SUCCESS
            if i == 1:
                self.shown(APP, start)
                self.shot('several-progress')
        self.pc.close()
        self.shown('home+error', start)
        fronts = [s.split('+')[0] for s in self.screens(start)]
        changes = [s for i, s in enumerate(fronts) if not i or s != fronts[i - 1]]
        assert changes.count(APP) == 1, changes
        self.shot('several-notice')
        self.keys('soft_left')
        assert self.phone.path == 'files/folder', self.phone.path
        self.shot('several-folder')
        self.keys('end')
        print('PASS three files: one progress, one notice, which opens the folder', flush=True)

    def aborted(self):
        start = self.phone.size()
        self.pc.open()
        push = Task(lambda: self.pc.push('Changed my mind.png', self.args.picture,
                                         abort_at=len(self.args.picture) // 2))
        assert push.result() == CONTINUE
        self.pc.close()
        self.shown('home+error', start)
        self.shot('aborted')
        self.keys('center')
        assert self.phone.path == 'home', self.phone.path
        listing = self.listing()
        assert 'Changed' not in listing and 'receiving.part' not in listing, listing
        start = self.phone.size()
        self.pc.open()
        self.pc.hold(len(self.args.picture) // 2)
        push = Task(lambda: self.pc.push('Out of range.png', self.args.picture))
        self.shown(APP, start)
        self.pc.drop()
        self.shown('home+error', start)
        self.shot('link-lost')
        self.keys('center')
        self.pc.hold(None)
        push.failed()
        assert 'receiving.part' not in self.listing()
        print('PASS the sender aborts, or its link ends: told, and nothing stays', flush=True)

    def locked(self):
        """It starts hidden with the keypad locked, and the notice waits behind the lock."""
        self.keys('hash:long')
        start = self.phone.size()
        self.pc.open()
        self.pc.hold(len(self.args.picture) // 2)
        push = Task(lambda: self.pc.push('While locked.png', self.args.picture))
        emu.phone_sleep(self.name, 4)
        assert not any(APP in s for s in self.screens(start)), self.screens(start)
        self.shot('locked')
        self.keys('hash:long', 'app_switcher')
        self.keys('center')
        assert self.phone.path.split('+')[0] == APP, self.phone.path
        self.keys('end')
        self.keys('hash:long')
        start = self.phone.size()
        self.pc.hold(None)
        assert push.result() == SUCCESS
        self.pc.close()
        self.shown('home+error', start)
        self.shot('locked-notice')
        self.keys('hash:long', 'center')
        print('PASS keypad locked: hidden from the start, and reached through the switcher', flush=True)

    def pulled(self):
        start = self.phone.size()
        self.pc.open()
        self.pc.hold(len(self.args.picture) // 2)
        push = Task(lambda: self.pc.push('Card gone.png', self.args.picture))
        self.shown(APP, start)
        assert emu_ok('mon', self.name, 'qom-set', SLOT, 'inserted', 'false')
        assert self.phone.wait(re.compile(rb'storaged: no card'), start, 60)
        self.pc.hold(None)
        assert push.result() not in (SUCCESS, CONTINUE)
        self.pc.close()
        self.shown('home+error', start)
        self.shot('card-pulled')
        self.keys('center')
        start = self.phone.size()
        assert emu_ok('mon', self.name, 'qom-set', SLOT, 'inserted', 'true')
        assert self.phone.wait(re.compile(rb'storaged: mounted /card'), start, 60)
        start = self.phone.size()
        self.pc.open()
        assert self.pc.push('After.txt', b'again') == SUCCESS
        self.pc.close()
        self.shown('home+error', start)
        self.keys('center')
        listing = self.listing()
        assert 'After.txt' in listing and 'receiving.part' not in listing, listing
        print('PASS the card pulled: told, and the next file arrives', flush=True)

    # --- The speed ----------------------------------------------------------------------------

    def underruns(self):
        return int(re.search(r'underruns=(\d+)', self.serial('fw89 audio stats', 'audio: stats 0'))[1])

    def measure(self):
        """The time a file takes, with the progress in front as it comes, or hidden (--hidden). Prints
        numbers only: they depend on the host's load."""
        data = os.urandom(self.args.kib << 10)
        for what in self.args.measure.split(','):
            for turn in range(self.args.turns):
                self.pc.open(audio='sender' in what)
                # Again each time: the music pauses when the one it goes to leaves.
                if 'music' in what and (err := self.phone.console(('audio', 'play', '/card/tone.wav'))):
                    raise RuntimeError(err)
                if 'sender' in what:
                    self.pc.wait(lambda: self.pc.packets > 100)
                gaps = self.underruns()
                packets, clock = self.pc.packets, emu.PhoneClock(self.name)
                start = self.phone.size()
                push = Task(lambda n=f'{what} {turn}.bin': self.pc.push(n, data))
                if self.args.hidden:
                    self.shown(APP, start)
                    self.keys('soft_right')
                assert push.result() == SUCCESS
                took = clock.elapsed()
                played = self.pc.packets - packets
                gaps = self.underruns() - gaps
                self.pc.close()
                emu.phone_sleep(self.name, 4)
                print(f'bluetooth: {what}: {self.args.kib} KiB in {took:.2f} s, '
                      f'{self.args.kib / took:.1f} KiB/s, {played / took:.1f} audio packets/s, {gaps} underruns', flush=True)
                if '+error' in self.state():
                    self.keys('center')
                self.pc.packets = 0

    def run(self):
        self.start()
        if self.args.measure:
            self.measure()
        else:
            for case in self.args.cases.split(','):
                getattr(self, case)()
        self.pc.check()
        self.pc.stopping = True


CASES = 'small,program,hide,cancel,several,aborted,locked,pulled'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--board', default='el71')
    ap.add_argument('--name', default='bt-receive')
    ap.add_argument('--no-build', action='store_true')
    ap.add_argument('--lang', default='en', choices=['en', 'ru'])
    ap.add_argument('--cases', default=CASES, help='some of ' + CASES)
    ap.add_argument('--measure', nargs='?', const='alone,music on the phone,music to the sender',
                    metavar='KIND,...', help='the speed instead, of these kinds: %(const)s')
    ap.add_argument('--hidden', action='store_true', help='--measure: Hide the progress at once')
    ap.add_argument('--kib', type=int, default=512, help="--measure: the file's size")
    ap.add_argument('--turns', type=int, default=3, help='--measure: files of each kind')
    ap.add_argument('--flash', type=Path, help='another image than the one built (to compare)')
    args = ap.parse_args()
    fw89 = [sys.executable, ROOT / 'tools/fw89.py']
    if not args.no_build:
        run(fw89 + ['build', '--board', args.board, '--debug'])
    with tempfile.TemporaryDirectory(prefix='fw89-bt-', dir=ROOT / 'build') as tmp:
        tmp = Path(tmp)
        for d in ('data', 'card'):
            (tmp / d).mkdir()
        (tmp / 'card/readme.txt').write_text('card')
        if args.measure:
            tone(tmp / 'card/tone.wav', 600)
        make_card(tmp / 'card.img', sorted((tmp / 'card').iterdir()))
        # Noise doesn't pack: about 390 KiB, seconds over the air.
        Image.frombytes('RGB', (400, 330), os.urandom(400 * 330 * 3)).save(tmp / 'noise.png')
        args.picture = (tmp / 'noise.png').read_bytes()
        with zipfile.ZipFile(tmp / 'game.jar', 'w') as z:
            z.writestr('META-INF/MANIFEST.MF', 'MIDlet-1: Game,,Game\nMIDlet-Name: Game\n')
        args.jar = (tmp / 'game.jar').read_bytes()
        flash = tmp / 'flash.bin'
        if args.flash:
            shutil.copyfile(args.flash, flash)
        else:
            run(fw89 + ['flash', '--board', args.board, '--debug', '--base',
                        os.environ[f'FW89_FULLFLASH_{args.board.upper()}'], '--out', flash,
                        '--data-dir', tmp / 'data'])
        with peer(tmp / 'net', expose_socket=True) as (path, sock):
            run(EMU + ['start', args.name, '--device', f'siemens-{args.board}', '--flash', flash,
                       '--serial', '--gsm', 'off', '--bt-socket', path, '--sdcard', tmp / 'card.img'])
            try:
                Test(args, sock).run()
            except (AssertionError, RuntimeError, TimeoutError, queue.Empty) as e:
                emu_ok('shot', args.name, ROOT / f'tmp/bt-receive-shots/{args.board}-failed.png')
                shutil.copyfile(ROOT / 'build/run' / args.name / 'serial.log',
                                ROOT / f'tmp/bt-receive-shots/{args.board}-failed.log')
                print(f'FAIL {type(e).__name__}: {e}', flush=True)
                return 1
            finally:
                subprocess.run([*map(str, EMU), 'stop', args.name], check=False)
    shutil.rmtree(ROOT / 'build/run' / args.name, ignore_errors=True)
    print('PASS', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
