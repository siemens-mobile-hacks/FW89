#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Plays the SGOLD phones' Bluetooth controller, the PMB8761 BlueMoon, for a phone in the emulator,
which has no model of it (doc/emu-gaps/2026-12-19-bluemoon-controller.md).

    from bluemoon_peer import BlueMoon
    with BlueMoon(socket_path, trace_log) as chip:
        emu.py start ... --bt-serial SOCKET --trace-io PMIC,USART1,GPIO,CGU --trace-time

It answers what the stocks expect of the chip at its start (doc/hw/bluetooth-stock.md, "BlueMoon
start") and a few plain HCI commands after that. With radio, btvirt's H4 socket (tools/emu/bt_peer.py),
everything but the vendor's commands goes there, so that the phone has a network of virtual devices. It learns of the reset from the traced PMIC writes to
register 58. Every packet it gets is in chip.packets. The chip's answers here come from the stocks'
own checks, not from a chip: this shows what a phone sends and when, not how a real one answers.
"""
import re
import socket
import subprocess
import sys
import threading
import time
from contextlib import contextmanager
from pathlib import Path

RESET = re.compile(r'\[PMIC\] WRITE\[\d+\] 58: ([0-9A-F]{2})')
ADDRESS = bytes.fromhex('665544332211')  # what it says if it was never configured


def event(code, *data):
    return bytes((4, code, len(data), *data))


ROOT = Path(__file__).resolve().parents[2]
SGOLD = ('s66', 's65', 'sp65', 'cx75', 'm75', 'sk65')


def make_flash(board, fullflash, out, data=None, apps=()):
    """A flash with board's debug image on its fullflash. data: a folder for the SGOLD2 phones' /data; an
    SGOLD phone keeps its stock's volumes and gets the files once it runs (put_files()). apps: names of
    packages for an S66's apps area; an SGOLD2 phone has all its default ones."""
    if board not in SGOLD:
        subprocess.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', board, '--debug', '--base', fullflash,
                        '--out', out, *(['--data-dir', data] if data else [])], check=True)
        return
    sys.path.insert(0, str(ROOT))
    from tools.sgold.full import package
    image = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
    package(board, Path(fullflash).read_bytes(), image.read_bytes(), Path(out))
    if apps:
        sys.path.insert(0, str(ROOT / 'tools'))
        import fw89
        with open(out, 'r+b') as f:
            f.seek(fw89.SGOLD_APPS_START & 0x1ffffff)
            f.write(fw89.sgold_apps(image, [image.parent / 'packages' / a for a in apps]))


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
        yield ['--trace-io', 'PMIC', '--trace-time', '--bt-serial', chip.path, '--rw', '--sim', 'none']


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
        self.running, self.connection, self.lock = False, None, threading.Lock()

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
                if m := RESET.search(line):
                    run = bool(int(m[1], 16) & 4)
                    if not run:
                        self._land()
                    if run and not self.running:
                        self.resets += 1
                        self.send(event(0xff, 5, 0))
                    self.running = run
            time.sleep(.002)

    def send(self, data):
        with self.lock:
            if self.connection and not self.mute:
                try:
                    self.connection.sendall(data)
                except OSError:
                    pass

    def _land(self):
        air, self.air = self.air, None
        if air:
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
                        self.send(buffer[:size])
                        buffer = buffer[size:]
            except OSError:
                pass
        threading.Thread(target=relay, daemon=True).start()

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
                    if self.radio and op >> 10 != 0x3f:
                        if not self.air:
                            self._fly()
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
        elif op == 0x1001:
            self.send(event(0x0e, *head, 0, 2, 0, 0, 2, 9, 0, self.subversion & 255, self.subversion >> 8))
        elif op == 0x1005:
            self.send(event(0x0e, *head, 0, 0x53, 1, 64, 8, 0, 8, 0))
        elif op == 0x1003:
            self.send(event(0x0e, *head, 0, 0xff, 0xff, 0x8f, 0x7e, 0x98, 0x19, 0, 0x80))
        elif op == 0x1009:
            self.send(event(0x0e, *head, 0, *self.address))
        elif op == 0x0c12:
            self.send(event(0x0e, *head, 0, 0, 0))
        else:
            self.send(event(0x0e, *head, 0))
