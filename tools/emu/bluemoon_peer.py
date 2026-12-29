#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Plays the SGOLD phones' Bluetooth controller, the PMB8761 BlueMoon, for a phone in the emulator,
which has no model of it (doc/emu-gaps/2026-12-19-bluemoon-controller.md).

    from bluemoon_peer import BlueMoon
    with BlueMoon(socket_path, trace_log) as chip:
        emu.py start ... --bt-serial SOCKET --trace-io PMIC,USART1,GPIO,CGU --trace-time
        chip.wake_phone = lambda high: ...   the wire to GPIO 6 (phone_wire(NAME)), for its sleep

It answers what the stocks expect of the chip at its start (doc/hw/bluetooth-stock.md, "BlueMoon
start") and a few plain HCI commands after that; nobody answers a page. With radio, btvirt's H4 socket (tools/emu/bt_peer.py),
everything but the vendor's commands goes there, so that the phone has a network of virtual devices. It
learns of the reset from the traced PMIC writes to register 58 and of its wake line from those to
GPIO 41. After FC0B it sleeps until that line rises, and pulls GPIO 6 when it has something for the
phone. Every packet it gets is in chip.packets. The chip's answers here come from the stocks' own
checks, not from a chip: this shows what a phone sends and when, not how a real one answers.
"""
import re
import socket
import subprocess
import sys
import threading
import time
from collections import deque
from contextlib import contextmanager
from pathlib import Path

RESET = re.compile(r'\[PMIC\] WRITE\[\d+\] 58: ([0-9A-F]{2})')
WAKE = re.compile(r'WRITE\[\d\] F43000C4: (\w+)')
RATE = re.compile(r'WRITE\[\d\] F1800018: (\w+)')
BG = re.compile(r'WRITE\[\d\] F1800014: (\w+)')
FIRST_FDV = 0x16b  # USART1's divider at 115200, as after the reset
RATE_S = .5  # below the 555 ms that the phones wait for the event
WAKE_S = .003  # how long it takes to wake: the emulator's phone can't tell
ADDRESS = bytes.fromhex('665544332211')  # what it says if it was never configured


RADIO_BYTES = 192  # btvirt's buffer
BUFFER_BYTES, BUFFERS = 339, 8


def event(code, *data):
    return bytes((4, code, len(data), *data))


def phone_wire(name):
    """The controller's WAKEUP_HOST: GPIO 6 of the phone that runs as name (emu.py's part BT_WAKE)."""
    import emu

    def drive(high):
        emu.monitor(name, f'qom-set /machine/peripheral/BT_WAKE open {"false" if high else "true"}')
    return drive


ROOT = Path(__file__).resolve().parents[2]
SGOLD = ('s66', 's65', 'sp65', 'cx75', 'm75', 'sk65')


def make_flash(board, fullflash, out, data=None, apps=(), disk=False):
    """A flash with board's image on its fullflash. data: a folder for the SGOLD2 phones' /data; an
    SGOLD phone keeps its stock's volumes and gets the files once it runs (put_files()), or with disk has
    FW89's own disk with them. apps: names of packages for an S66's apps area; an SGOLD2 phone has all
    its default ones."""
    if board in ('el71', 'e71', 's75', 's68', 'c81'):
        subprocess.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', board, '--base', fullflash,
                        '--out', out, *(['--data-dir', data] if data else [])], check=True)
        return
    sys.path.insert(0, str(ROOT))
    from tools.sgold.full import package
    image = ROOT / 'build/sgold/fw89-sgold.img'
    package(board, Path(fullflash).read_bytes(), image.read_bytes(), Path(out))
    if apps:
        sys.path.insert(0, str(ROOT / 'tools'))
        import fw89
        with open(out, 'r+b') as f:
            f.seek(fw89.SGOLD_APPS_START & 0x1ffffff)
            f.write(fw89.sgold_apps(image, [image.parent / 'packages' / a for a in apps]))
    if disk:
        sys.path.insert(0, str(ROOT / 'test/emu'))
        from phone_smoke import make_disk
        make_disk(board, Path(out), data)


def put_files(name, data):
    """Writes the small text files below data to the /data of the running SGOLD phone, over its console."""
    lines = []
    for path in sorted(p for p in Path(data).rglob('*') if p.is_file()):
        out = Path('/data') / path.relative_to(data)
        lines += [f'mkdir {d}' for d in reversed(out.parents) if len(d.parts) > 2]
        text = path.read_text().strip('\n')
        for start in range(0, len(text), 60):
            lines.append(f"echo -n '{text[start:start + 60]}' {'>>' if start else '>'} {out}")
        lines.append(f'cat {out}')
    for i, line in enumerate(lines):
        subprocess.run([sys.executable, ROOT / 'tools/emu/emu.py', 'serial', name,
                        '--send', f'nsh {line}\\rnsh echo put-{i}\\r', '--expect', f'(?<!echo )put-{i}\\r',
                        '--timeout', '30'], check=True, stdout=subprocess.DEVNULL)


@contextmanager
def start_args(board, name, radio, directory):
    """emu.py start's options that put board's own controller on radio, btvirt's socket."""
    if board not in SGOLD:
        yield ['--bt-socket', radio]
        return
    trace = ROOT / 'build/run' / name / 'trace.log'
    with BlueMoon(Path(directory) / 'usart1', trace, radio=radio) as chip:
        chip.wake_phone = phone_wire(name)
        yield ['--trace-io', 'PMIC,GPIO', '--trace-time', '--bt-serial', chip.path, '--rw', '--sim', 'none']


class BlueMoon:
    """version: the ROM's (FC8D registers 80EB, 80EC); subversion: Read Local Version's; mute: a
    controller that never answers; drop: opcodes it doesn't answer; refuse: opcode -> HCI status;
    quiet: opcodes whose completion event never comes; delay: seconds before an answer; radio: btvirt's
    socket."""

    def __init__(self, path, trace, version=0x739, subversion=0x739, mute=False, drop=(), refuse=None,
                 quiet=(), delay=.005, radio=None):
        self.path, self.trace = Path(path), Path(trace)
        self.version, self.subversion, self.mute = version, subversion, mute
        self.drop, self.refuse, self.quiet, self.delay = set(drop), dict(refuse or {}), set(quiet), delay
        self.packets, self.resets, self.address = [], 0, ADDRESS
        self.radio, self.air = radio, None
        self.queue, self.credits, self.queued = deque(), 1, threading.Lock()  # one link at a time
        self.running, self.connection, self.lock = False, None, threading.Lock()
        # asleep: since FC0B; line: its wake line; held: what waits for the phone; sleeps, calls: how
        # often it slept and called the phone; early: packets that came while it slept.
        self.wake_phone = lambda high: None
        self.asleep, self.line, self.held, self.awake = False, False, [], threading.Lock()
        self.sleeps, self.calls, self.early = 0, 0, []
        self.traced, self.rate = False, threading.Event()  # USART1 is in the trace; the phone's own rate is set

    def __enter__(self):
        self.path.unlink(missing_ok=True)
        self.trace.unlink(missing_ok=True)  # an earlier run's
        self.server = socket.socket(socket.AF_UNIX)
        self.server.bind(str(self.path))
        self.server.listen(1)
        self.stop = threading.Event()
        self.threads = [threading.Thread(target=t, daemon=True) for t in (self._serve, self._watch)]
        for t in self.threads:
            t.start()
        return self

    def __exit__(self, *_):
        self.stop.set()
        self.server.close()
        self.path.unlink(missing_ok=True)

    def _watch(self):
        """The reset line: low holds the chip, the release makes it greet."""
        offset, rest = 0, ''
        while not self.stop.is_set():
            try:
                with open(self.trace, errors='replace') as f:
                    f.seek(offset)
                    text = f.read()
                    offset = f.tell()
            except FileNotFoundError:
                text = ''
            lines = (rest + text).split('\n')
            rest = lines.pop()
            for line in lines:
                if m := RATE.search(line):
                    self.traced = True
                    if int(m[1], 16) not in (0, FIRST_FDV):
                        self.rate.set()
                elif (m := BG.search(line)) and int(m[1], 16) == 4:
                    self.rate.set()  # 230400 shares 115200's FDV
                elif m := RESET.search(line):
                    run = bool(int(m[1], 16) & 4)
                    if not run:
                        self._land()
                        with self.awake:
                            self.asleep, self.held = False, []
                    if run and not self.running:
                        self.resets += 1
                        self.rate.clear()
                        self.send(event(0xff, 5, 0))
                    self.running = run
                elif m := WAKE.search(line):
                    line = bool(int(m[1], 16) & 0x200)
                    if line and not self.line and self.running:
                        self._wake()
                    self.line = line
            time.sleep(.002)

    def _wake(self):
        """The phone's line went high: out of the sleep, with an event that says so. The stocks wait for
        one after every rise, also after an FC0C that found the chip awake."""
        time.sleep(WAKE_S)
        with self.awake:
            self.asleep, held, self.held = False, self.held, []
            if held:
                self.wake_phone(False)
            self._put(event(0xff, 0x0d, 1))  # the CX75 and M75 don't take a 0
            for data in held:
                self._put(data)

    def send(self, data):
        """For the phone: at once, or once the phone has woken this chip after its call."""
        with self.awake:
            if self.asleep:
                if not self.held:
                    self.calls += 1
                    self.wake_phone(True)
                self.held.append(data)
                return
            self._put(data)

    def _put(self, data):
        with self.lock:
            if self.connection and not self.mute:
                try:
                    self.connection.sendall(data)
                except OSError:
                    pass

    def _land(self):
        air, self.air = self.air, None
        with self.queued:
            self.queue.clear()
            self.credits = 1
        if air:
            # close alone keeps a blocked recv alive, leaving a second
            # discoverable controller after a UART trial resets the chip.
            try:
                air.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            air.close()

    def _fly(self):
        """The virtual radio's packets, whole: the phone gets ours between them."""
        air = self.air = socket.socket(socket.AF_UNIX)
        air.connect(str(self.radio))

        def relay():
            buffer = b''
            try:
                while data := air.recv(4096):
                    buffer += data
                    while len(buffer) >= (3 if buffer[:1] == b'\4' else 5):
                        size = 3 + buffer[2] if buffer[0] == 4 else 5 + int.from_bytes(buffer[3:5], 'little')
                        if len(buffer) < size:
                            break
                        self._receive(buffer[:size])
                        buffer = buffer[size:]
            except OSError:
                pass
        threading.Thread(target=relay, daemon=True).start()

    def _receive(self, packet):
        """The radio's packet for the phone. Its one buffer of 192 bytes would hold every packet of the
        phone up for this process's reaction time: the chip has buffers of its own."""
        if packet[:2] == b'\4\x0e' and packet[4:6] == b'\5\x10':
            packet = event(0x0e, packet[3], 5, 0x10, 0, *BUFFER_BYTES.to_bytes(2, 'little'), 0, BUFFERS, 0, 0, 0)
        elif packet[:2] == b'\4\x13':
            for i in range(packet[3]):
                done = int.from_bytes(packet[6 + 4 * i:8 + 4 * i], 'little')
                with self.queued:
                    self.credits += done
            self._transmit()
            return
        elif packet[:2] in (b'\4\3', b'\4\5'):
            # A link's start or end. The radio never answers for what the phone sent after the end.
            with self.queued:
                self.queue.clear()
                self.credits = 1
        self.send(packet)
        if packet[:2] == b'\4\x0e' and packet[4:6] == b'\3\x0c' and 0x0c03 not in self.quiet:
            self.send(event(0xff, 5, 0))

    def _transmit(self, packet=None):
        """One of the phone's ACL packets into the chip's buffers, and on to the radio what it has room for.
        The phone hears of a packet once its last piece is on its way."""
        done = []
        with self.queued:
            if packet:
                head, data = int.from_bytes(packet[1:3], 'little'), packet[5:]
                pieces = [data[i:i + RADIO_BYTES] for i in range(0, len(data), RADIO_BYTES)] or [b'']
                for i, piece in enumerate(pieces):
                    flags = head & ~0x3000 | 0x1000 if i else head
                    self.queue.append((head & 0xfff, i == len(pieces) - 1,
                                       b'\2' + flags.to_bytes(2, 'little') + len(piece).to_bytes(2, 'little') + piece))
            while self.credits and self.queue and self.air:
                handle, last, piece = self.queue.popleft()
                self.credits -= 1
                self.air.sendall(piece)
                if last:
                    done.append(handle)
        for handle in done:
            self.send(event(0x13, 1, *handle.to_bytes(2, 'little'), 1, 0))

    def _serve(self):
        while not self.stop.is_set():
            try:
                self.connection, _ = self.server.accept()
            except OSError:
                return
            buffer = b''
            while True:
                try:
                    data = self.connection.recv(4096)
                except OSError:
                    data = b''
                if not data:
                    break
                buffer += data
                while len(buffer) >= 4:
                    size = 4 + buffer[3] if buffer[0] == 1 else 5 + int.from_bytes(buffer[3:5], 'little')
                    if len(buffer) < size:
                        break
                    packet, buffer = buffer[:size], buffer[size:]
                    self.packets.append((time.monotonic(), packet))
                    op = packet[1] | packet[2] << 8 if packet[0] == 1 else 0
                    if self.asleep and op != 0xfc0c:
                        self.early.append(packet)
                    if self.radio and op >> 10 != 0x3f:
                        if not self.air:
                            self._fly()
                        if packet[0] == 2:
                            self._transmit(packet)
                        else:
                            self.air.sendall(packet)
                    elif op:
                        self._command(op, packet[4:])

    def _command(self, op, p):
        if op in self.drop:
            return
        time.sleep(self.delay)
        head = (1, op & 255, op >> 8)
        if status := self.refuse.get(op, 0):
            self.send(event(0x0f, status, *head) if op in (0xfc1e, 0xfc1f) else event(0x0e, *head, status))
        elif op in (0xfc1e, 0xfc1f):
            if op == 0xfc1f:
                self.address = p[:6]
            self.send(event(0x0f, 0, *head))
            # Sent at the new rate, which the phone sets once it has read the status. On a loaded host
            # that takes it longer than any fixed pause.
            if op == 0xfc1e and self.traced and p[10] != 0x70:
                self.rate.wait(RATE_S)
            time.sleep(.02)
            if op not in self.quiet:
                self.send(event(0xff, 0x12 if op == 0xfc1e else 0x19, 0))
        elif op == 0xfc8d and p[0] == 0x42:
            value = self.version >> 8 if p[1] == 0xeb else self.version & 255
            self.send(event(0x0e, *head, 0, *p[:3], value))
        elif op == 0xfc11 and p[1:2] == b'\1':
            self.send(event(0x0e, *head, 0))
            time.sleep(.02)
            if op not in self.quiet:
                self.send(event(0xff, 0))
        elif op == 0xfc0b:
            with self.awake:
                self.sleeps += 1
                self._put(event(0x0e, *head, 0))
                self.asleep = True
        elif op == 0xfc0c:  # the answer can't wait for the line, which only follows it
            self._put(event(0x0e, *head, 0))
        elif op == 0x0c03:
            self.send(event(0x0e, *head, 0))
            time.sleep(.02)
            if op not in self.quiet:
                self.send(event(0xff, 5, 0))
        elif op == 0x1001:
            self.send(event(0x0e, *head, 0, 2, 0, 0, 2, 9, 0, self.subversion & 255, self.subversion >> 8))
        elif op == 0x1005:
            self.send(event(0x0e, *head, 0, 0x53, 1, 64, 8, 0, 8, 0))
        elif op == 0x1003:
            self.send(event(0x0e, *head, 0, 0xff, 0xff, 0x8f, 0x7e, 0x98, 0x19, 0, 0x80))
        elif op == 0x1009:
            self.send(event(0x0e, *head, 0, *self.address))
        elif op == 0x0405:  # nobody is there: page timeout
            self.send(event(0x0f, 0, *head))
            time.sleep(1)
            self.send(event(3, 4, 0, 0, *p[:6], 1, 0))
        elif op == 0x0c12:
            self.send(event(0x0e, *head, 0, 0, 0))
        else:
            self.send(event(0x0e, *head, 0))
