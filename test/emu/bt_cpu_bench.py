#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What sound costs the ARM, wired and on a Bluetooth headset (doc/hw/bluetooth.md, "CPU time").

  test/emu/bt_cpu_bench.py --music FILE [--board el71] [--cases wired,sbc,aac] [--kinds mp3,...]
                           [--seconds 24] [--profile] [--no-build] [--no-memory-timing]

FILE (at least 60 s of stereo music) is converted once to each kind. Every case plays each kind with
the memory cost model on and prints the phone's own lines: the threads' share of the time, how much
of it was played, and the Bluetooth thread's steps. --profile samples the guest's PC through the
monitor and names the hottest functions, also those of the package libraries. Not a test: nothing
is judged, and the emulator's radio has no air time.
"""
import argparse
import bisect
import collections
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from uidemo import EMU, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(ROOT / 'tools/sdk'))
from bluetooth_test import check_screen  # noqa: E402
from bt_headset import Headset  # noqa: E402
from bt_peer import command, peer  # noqa: E402
from sgold_menu_bench import Monitor  # noqa: E402
import elf32  # noqa: E402
import emu  # noqa: E402

KINDS = {
    'mp3': ('a.mp3', ['-ar', '44100', '-b:a', '192k']),
    'aac': ('b.m4a', ['-ar', '44100', '-c:a', 'aac', '-b:a', '128k']),
    'flac': ('c.flac', ['-ar', '44100', '-c:a', 'flac', '-sample_fmt', 's16']),
    'mp3-48': ('d.mp3', ['-ar', '48000', '-b:a', '192k']),
    'wav': ('e.wav', ['-ar', '44100']),
}
CODEC_ROW = {'sbc': 1, 'aac': 2}
LINES = re.compile(rb'(?:audiod: (?:bluetooth ms|threads|direct output|AAC)|bluetooth: (?:audio |AAC pass|SBC )|'
                   rb'cpu-info: threads)[^\r\n]*')
LIBRARY = re.compile(rb'store: library (\S+) opened at ([0-9a-f]{8}), code (\d+) bytes, in RAM ([0-9a-f]{8}) (\d+)')


class Symbols:
    """Functions by run address: the image's, and the package libraries' the log names."""
    def __init__(self, build):
        self.build, self.parts, self.marks = build, [], []
        for path in sorted(build.glob('fw89-*.elf')):
            self.add(path, None, None)
        self.known = set()

    def add(self, path, code, hot):
        elf = elf32.Elf(path.read_bytes())
        for s in elf.symbols:
            if s.type == elf32.STT_FUNC and s.defined and s.size:
                start = s.value & ~1
                if code is not None:
                    name = elf.sections[s.shndx].name
                    sec = elf.sections[s.shndx].addr
                    base = hot if name.startswith('.fw89.hot') else code
                    start = start - sec + base
                self.parts.append((start, start + s.size, s.name))
            elif s.defined and s.name and code is None and not s.name.startswith('$'):
                self.marks.append((s.value & ~1, s.name))  # without a size: assembler, the linker's jumps
        self.parts.sort()
        self.marks.sort()

    def libraries(self, log):
        for name, code, _, hot, _ in LIBRARY.findall(log):
            key = (name, code, hot)
            if key not in self.known:
                self.known.add(key)
                paths = list(self.build.rglob(f'{name.decode()}.so'))
                if paths:
                    self.add(paths[0], int(code, 16), int(hot, 16))

    def name(self, pc):
        i = bisect.bisect_right(self.parts, (pc, 1 << 32, '')) - 1
        if i >= 0 and self.parts[i][0] <= pc < self.parts[i][1]:
            return self.parts[i][2]
        i = bisect.bisect_right(self.marks, (pc, '\uffff')) - 1
        if i >= 0 and pc - self.marks[i][0] < 256:
            return self.marks[i][1]
        return f'<{pc >> 16:04x}xxxx>'


def sample(name, seconds):
    """The guest's PC over SECONDS of the phone's time. The monitor takes one client, so the clock is
    read through the same connection."""
    mon, pcs = Monitor(name), collections.Counter()

    def clock():
        return int(re.search(r':\s*0x([0-9a-f]+)', mon.cmd(f'xp /1wx {emu.STM_TIM0:#x}'))[1], 16)
    try:
        start = clock()
        while (clock() - start) % (1 << 32) < seconds * 1e6:
            for _ in range(20):
                pc = mon.pc()
                if pc is not None:
                    pcs[pc] += 1
                time.sleep(.004)
    finally:
        mon.close()
    return pcs


def report(pcs, symbols, top):
    by = collections.Counter()
    for pc, n in pcs.items():
        by[symbols.name(pc)] += n
    total = sum(by.values())
    print(f'  prof: {total} samples')
    for name, n in by.most_common(top):
        print(f'  prof: {100 * n / total:5.1f}% {name}')


def play(phone, kind, args, symbols, label):
    console(phone, 'stop')
    emu.phone_sleep(phone.name, 1)
    size = phone.size()
    console(phone, 'play', f'/card/{KINDS[kind][0]}')
    emu.phone_sleep(phone.name, 4)  # the first fill
    assert emu_ok('serial', phone.name, '--send', r'fw89 cpu-info threads\r', '--expect', 'cpu-info: threads')
    if args.profile:
        pcs = sample(phone.name, args.seconds)
    else:
        pcs = None
        emu.phone_sleep(phone.name, args.seconds)
    assert emu_ok('serial', phone.name, '--send', r'fw89 cpu-info threads\r', '--expect', 'cpu-info: threads')
    assert emu_ok('serial', phone.name, '--send', r'fw89 audio status\r', '--expect', 'audio: status 0')
    log = phone.log.read_bytes()
    status = re.findall(rb'audio: status state=[^\r\n]*', log[size:])[-1].decode()
    print(f'== {label} {kind}: {status[14:]}')
    for line in LINES.findall(log[size:])[1:]:
        print('  ' + line.decode())
    if pcs:
        symbols.libraries(log)
        report(pcs, symbols, args.top)
    sys.stdout.flush()


def console(phone, *what):
    if err := phone.console(('audio', *what)):
        raise RuntimeError(err)


def keys(phone, *seq):
    for k in seq:
        if err := phone.key(k):
            raise RuntimeError(err)


def bench(args, sock, symbols):
    phone = Phone(args.name, args.board)
    assert phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 180)
    if b'input: END held at start' in phone.log.read_bytes():
        assert phone.wait(re.compile(rb'input: END released'), 0, 60)
    if err := phone.command('test-cfg trace=1 hold=1 noanim=1 lang=en theme=dark'):
        raise RuntimeError(err)
    if args.mhz:
        assert emu_ok('serial', phone.name, '--send', rf'fw89 cpu max {args.mhz}\r', '--expect', f'cpu: max={args.mhz}')
    if args.eq:
        console(phone, 'eq', args.eq)
    cases = args.cases.split(',')
    if 'wired' in cases:
        for kind in args.kinds.split(','):
            play(phone, kind, args, symbols, 'wired')
    console(phone, 'stop')
    if not set(cases) & set(CODEC_ROW):
        return
    keys(phone, 'center', 'hash', 'up', 'center', 'center')
    assert phone.wait(re.compile(rb'controller ready '), 0, 60)
    check_screen(phone, 'on')
    headset = Headset(sock).start()
    keys(phone, 'down', 'center')
    check_screen(phone, 'found')
    keys(phone, 'down', 'center', 'soft_right', 'center', 'soft_left')
    assert phone.wait(re.compile(rb'ui: shown bt-incoming'), 0, 60)
    keys(phone, *'1234', 'center')
    headset.wait(lambda h: h.playing, 60)
    for codec in cases:
        if codec not in CODEC_ROW:
            continue
        links = headset.links
        keys(phone, 'center', *['down'] * 4, 'center', *['down'] * CODEC_ROW[codec], 'center')
        headset.wait(lambda h: h.links > links and h.playing and h.codec == codec, 60)
        # The device's page may have closed when the link came back.
        while phone.path != 'settings/settings':
            keys(phone, 'soft_right')
        keys(phone, 'center', 'down')
        for kind in args.kinds.split(','):
            play(phone, kind, args, symbols, codec)
    headset.stop()
    headset.check()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--board', default='el71')
    ap.add_argument('--name', default='bt-cpu-bench')
    ap.add_argument('--no-build', action='store_true')
    ap.add_argument('--music', type=Path, required=True)
    ap.add_argument('--cases', default='wired,sbc,aac')
    ap.add_argument('--kinds', default='mp3,aac')
    ap.add_argument('--seconds', type=int, default=24)
    ap.add_argument('--profile', action='store_true')
    ap.add_argument('--top', type=int, default=30)
    ap.add_argument('--eq', help='an equalizer preset')
    ap.add_argument('--mhz', type=int, choices=(104, 208))
    ap.add_argument('--cfg', default='', help='lines of fw89-test.cfg, separated by ";"')
    ap.add_argument('--no-memory-timing', action='store_true')
    args = ap.parse_args()
    if not args.no_memory_timing:
        os.environ['PMB887X_MEMORY_TIMING'] = '1'
    fw89 = [sys.executable, ROOT / 'tools/fw89.py']
    if not args.no_build:
        run(fw89 + ['build', '--board', args.board, '--debug'])
    with tempfile.TemporaryDirectory(prefix='fw89-bt-', dir=ROOT / 'build') as tmp:
        tmp = Path(tmp)
        for d in ('data', 'card'):
            (tmp / d).mkdir()
        (tmp / 'card/fw89-test.cfg').write_text(args.cfg.replace(';', '\n') + '\n')
        for kind in args.kinds.split(','):
            name, options = KINDS[kind]
            subprocess.run(['ffmpeg', '-v', 'error', '-t', '60', '-i', args.music, '-map', '0:a', '-ac', '2',
                            '-map_metadata', '-1', *options, tmp / 'card' / name], check=True)
        run(fw89 + ['flash', '--board', args.board, '--debug', '--base',
                    os.environ[f'FW89_FULLFLASH_{args.board.upper()}'], '--out', tmp / 'flash.bin',
                    '--data-dir', tmp / 'data'])
        symbols = Symbols(next(p for p in (ROOT / 'build').glob('*-debug')
                               if (p / 'fw89-el71.elf').exists() or list(p.glob('fw89-*.elf'))))
        with peer(tmp / 'net', expose_socket=True) as (path, sock):
            command(sock, 0x0c24, bytes.fromhex('180404'))
            run(EMU + ['start', args.name, '--device', f'siemens-{args.board}', '--flash', tmp / 'flash.bin',
                       '--serial', '--gsm', 'off', '--bt-socket', path, '--sdcard', tmp / 'card'])
            try:
                bench(args, sock, symbols)
            finally:
                emu_ok('stop', args.name)
    print('bench: done')


if __name__ == '__main__':
    main()
