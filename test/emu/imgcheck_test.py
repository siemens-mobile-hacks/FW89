#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The RAM-boot image check (doc/ramboot.md, "Image check"): FW89 checks its page CRCs before it
writes anything (check a, at the loader's 26 MHz) and again after the clock switch and the DMA
stop (check b), and on a mismatch reports and stops before its banner.

Cable (default): the debug payload through the bsp's boot.sh in serial-boot mode, as
ramboot_test.py loads it, once per case:

- good: the payload as built; "imgcheck: a ok" and "imgcheck: b ok" with their times, then the
  banner;
- zeros: one page zeroed in the file (a card read that returned zeros); check a reports the page,
  "zeros" with every block bad (mask ffff), and stops; no banner;
- copy: one page replaced by another page of the image (a page move gone wrong); "a copy of page";
- dma: the payload as built, and 512 bytes written into the loaded image at 0xA825B620 (where the
  stock's DMA channel 1 pointed, doc/hw/boot-handover.md fact 28) through the emulator's gdb stub
  when the CPU first reaches hal_boot_clock_208(), between the two checks: check a passes, check b
  reports the page with blocks +600-8ff bad (mask 01c0) as "data", with the words of its first
  bad block, and stops.

The dma report is read back with tools/ramboot/imgcrc.py explain, which must find the first
differing word where the test wrote.

First, from the ELF: hal_boot_early() and every function the check calls lie in the image's first
0xFE00 bytes (the linker script puts them there), so that damage elsewhere can't stop the report.

--card PATCHED: the memory-card boot instead (a stock fullflash with FW89-hw's card-boot patch
applied, as for sdboot_test.py; not in check.sh): the zeros case from the card's fw89.img, and the
good case.

Usage: imgcheck_test.py --board el71|s75|s68|c81 [--case good|zeros|copy|dma ...] [--card PATCHED]
                        [--name PREFIX] [--no-build]
"""
import argparse
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/ramboot'))
import imgcrc  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
BOOT_SH = ROOT / 'third_party/bsp/boot.sh'
SPEED = 1625000  # as ramboot_test.SPEED['fw89']
SDRAM = 0xA8000000
DMA_AT, DMA_LEN = 0xA825B620, 512
OK = r'imgcheck: {c} ok, (\d+) pages \((\d+) bytes\) in (\d+) us at (\d+) MHz'
STOPPED = r'imgcheck: {c} stopped: '
BANNER = r'FW89 [0-9a-f]{8}(-dirty)? board='
TIMEOUT_S = 300
CARD_DEVICES = {'el71': 'siemens-el71', 's75': 'siemens-s75'}


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def wait_for(path, pattern, timeout, proc=None):
    """The text of `path` once `pattern` is in it (or at the timeout, or when proc ended)."""
    deadline = PhoneDeadline(path.parent.name, timeout)
    text = ''
    while not deadline.expired():
        text = path.read_text(errors='replace') if path.exists() else ''
        if re.search(pattern, text):
            break
        if proc is not None and proc.poll() is not None:
            break
        time.sleep(0.5)
    return text


def damaged(payload, case, out):
    """A copy of the payload with one page damaged; returns (file, page offset, first word)."""
    data = bytearray(payload.read_bytes())
    covered = imgcrc.read_table(bytes(data))[0]
    page = (covered // 2) & ~(imgcrc.PAGE - 1)
    if case == 'zeros':
        data[page:page + imgcrc.PAGE] = bytes(imgcrc.PAGE)
    else:
        src = page - 0x40 * imgcrc.PAGE
        data[page:page + imgcrc.PAGE] = data[src:src + imgcrc.PAGE]
    first = next(i for i in range(page, page + imgcrc.PAGE, 4)
                 if data[i:i + 4] != payload.read_bytes()[i:i + 4])
    out.write_bytes(bytes(data))
    return out, page, first


class Gdb(threading.Thread):
    """Writes DMA_LEN bytes at DMA_AT when the CPU first reaches hal_boot_clock_208(), through the
    emulator's gdb stub (the remote protocol directly: gdb 17 in batch mode loses the target on
    the first resume, FW89-hw vkp/NOTES.md "Hook timing")."""

    def __init__(self, elf, port):
        super().__init__(daemon=True)
        nm = subprocess.run(['arm-none-eabi-nm', str(elf)], check=True, capture_output=True,
                            text=True).stdout
        self.bp = next(int(line.split()[0], 16) for line in nm.splitlines()
                       if line.endswith(' hal_boot_clock_208'))
        self.sock = socket.create_connection(('127.0.0.1', port), timeout=TIMEOUT_S)
        self.buf = b''
        self.done = False
        self.error = None
        self.packet('?')
        self.packet(f'Z1,{self.bp:x},4')

    def send(self, data):
        self.sock.sendall(b'$%s#%02x' % (data.encode(), sum(data.encode()) & 0xFF))

    def reply(self):
        while True:
            m = re.search(rb'\$([^#]*)#[0-9a-fA-F]{2}', self.buf)
            if m:
                self.buf = self.buf[m.end():]
                self.sock.sendall(b'+')
                return m.group(1).decode()
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError('gdb stub closed the connection')
            self.buf += chunk

    def packet(self, data):
        self.send(data)
        return self.reply()

    def run(self):
        try:
            self.send('c')
            stop = self.reply()
            if not stop.startswith(('T05', 'S05')):
                raise RuntimeError(f'stopped with {stop!r}')
            words = b''.join((0xD3A00000 | i).to_bytes(4, 'little') for i in range(DMA_LEN // 4))
            if self.packet(f'M{DMA_AT:x},{DMA_LEN:x}:{words.hex()}') != 'OK':
                raise RuntimeError('memory write refused')
            self.packet(f'z1,{self.bp:x},4')
            self.send('D')
            self.done = True
        except Exception as e:  # noqa: BLE001 (reported as a test failure)
            self.error = e
        finally:
            self.sock.close()


def check_report(text, case, payload, page, first, failures):
    which = 'b' if case == 'dma' else 'a'
    if case in ('zeros', 'copy') and not re.search(
            r'imgcheck: a FAIL: 1 of \d+ pages \(\d+ bytes\) in \d+ us at 26 MHz differ', text):
        failures.append(f'{case}: no "imgcheck: a FAIL: 1 of N pages" line')
    if case == 'dma':
        if not re.search(OK.format(c='a'), text):
            failures.append('dma: check a did not pass')
        if not re.search(r'imgcheck: b FAIL: 1 of \d+ pages', text):
            failures.append('dma: no "imgcheck: b FAIL: 1 of N pages" line')
    kind = {'zeros': r'blocks ffff zeros',
            'copy': rf'blocks ffff a copy of page \+{page - 0x40 * imgcrc.PAGE:08x}',
            'dma': r'blocks 01c0 data '}[case]
    if not re.search(rf'imgcheck: {which} page \+{page:08x} crc [0-9a-f]{{8}} want '
                     rf'[0-9a-f]{{8}}(?: from [0-9a-f]{{8}})?: {kind}', text):
        failures.append(f'{case}: no report line for page +{page:08x} ({kind})')
    if not re.search(STOPPED.format(c=which), text):
        failures.append(f'{case}: no "imgcheck: {which} stopped" line')
    if re.search(BANNER, text):
        failures.append(f'{case}: FW89 went on to its banner')
    if case != 'dma':
        return
    words = [line for line in imgcrc.explain(payload, text) if 'first differing word' in line]
    if not words or f'at {first:#010x}' not in words[0]:
        failures.append(f'{case}: imgcrc.py explain: {words or "nothing"}, expected {first:#010x}')
    else:
        print(f'{case}: {words[0]}', flush=True)


def check_good(text, failures, label):
    times = {}
    for c in 'ab':
        m = re.search(OK.format(c=c), text)
        if not m:
            failures.append(f'{label}: no "imgcheck: {c} ok" line')
            continue
        times[c] = m
        print(f'{label}: check {c}: {m.group(1)} pages, {m.group(2)} bytes in {m.group(3)} us at '
              f'{m.group(4)} MHz', flush=True)
    if not re.search(BANNER, text):
        failures.append(f'{label}: no FW89 banner after the checks')
    if 'a' in times and times['a'].group(4) != '26':
        failures.append(f'{label}: check a at {times["a"].group(4)} MHz, not the loader\'s 26')


def cable_case(a, case, payload, elf, failures):
    name = f'{a.name}{case[0]}'
    rundir = ROOT / 'build/run' / name
    if rundir.exists():
        shutil.rmtree(rundir)
    rundir.mkdir(parents=True)
    page = first = None
    load = payload
    if case in ('zeros', 'copy'):
        load, page, first = damaged(payload, case, rundir.with_name(f'{name}-payload.bin'))
    gdb_args, port = [], None
    if case == 'dma':
        port = free_port()
        gdb_args = ['--', '-gdb', f'tcp:127.0.0.1:{port}']
        page = (DMA_AT - SDRAM) & ~(imgcrc.PAGE - 1)
        first = DMA_AT - SDRAM
    print(f'== {a.board} {case}: {load.relative_to(ROOT)}', flush=True)
    rundir.mkdir(parents=True, exist_ok=True)
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', a.base, '--serial',
               '--wait-serial'] + gdb_args)
    gdb = None
    log = rundir / 'boot-sh.log'
    try:
        if port:
            gdb = Gdb(elf, port)
            gdb.start()
        until = rf'{STOPPED.format(c="[ab]")}|fw89_main: ui|{BANNER}' if case != 'good' \
            else r'fw89_main: ui'
        with open(log, 'wb') as out:
            proc = subprocess.Popen([BOOT_SH, '-d', rundir / 'serial.pty', '--speed', str(SPEED),
                                     load], cwd=ROOT, stdout=out, stderr=subprocess.STDOUT)
            try:
                text = wait_for(log, until, TIMEOUT_S, proc)
                if case != 'good':
                    phone_sleep(name, 1)
            finally:
                proc.terminate()
                proc.wait()
    finally:
        if gdb:
            gdb.join(5)
            if not gdb.done:
                failures.append(f'dma: the image was not written through the gdb stub '
                                f'({gdb.error or "no breakpoint hit"})')
        emu('stop', name)
    text = log.read_text(errors='replace')
    if case == 'good':
        check_good(text, failures, f'{a.board} cable')
    else:
        check_report(text, case, payload.read_bytes(), page, first, failures)


def card_case(a, case, payload, failures):
    name = f'{a.name}{case[0]}'
    rundir = ROOT / 'build/run' / name
    card = ROOT / 'build/run' / f'{name}-card'
    for d in (rundir, card):
        if d.exists():
            shutil.rmtree(d)
    card.mkdir(parents=True)
    rundir.mkdir(parents=True)
    page = first = None
    if case == 'zeros':
        _, page, first = damaged(payload, case, card / 'fw89.img')
    else:
        shutil.copyfile(payload, card / 'fw89.img')
    print(f'== {a.board} card {case}', flush=True)
    run(EMU + ['start', name, '--device', CARD_DEVICES[a.board], '--flash', a.card, '--serial',
               '--sdcard', card])
    try:
        until = 'fw89_main: ui' if case == 'good' else STOPPED.format(c='[ab]')
        text = wait_for(rundir / 'serial.log', until, TIMEOUT_S)
        phone_sleep(name, 1)
    finally:
        emu('stop', name)
    text = (rundir / 'serial.log').read_text(errors='replace')
    if case == 'good':
        check_good(text, failures, f'{a.board} card')
    else:
        check_report(text, case, payload.read_bytes(), page, first, failures)


def check_placement(elf, failures):
    """hal_boot_early() and everything the check calls lie before +0xFE00 (the linker script)."""
    dis = subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', str(elf)],
                         check=True, capture_output=True, text=True).stdout
    names, calls, cur = {}, {}, None
    for line in dis.splitlines():
        m = re.match(r'^([0-9a-f]{8}) <(.+)>:', line)
        if m:
            cur = int(m.group(1), 16)
            names[cur], calls[cur] = m.group(2), set()
        elif cur is not None and (m := re.search(r'\tbl?x?(?:[a-z]{2})?\s+([0-9a-f]+) <', line)):
            calls[cur].add(int(m.group(1), 16))
    starts = sorted(names)
    by_name = {v: k for k, v in names.items()}

    def start_of(addr):
        lo, hi = 0, len(starts)
        while hi - lo > 1:
            mid = (lo + hi) // 2
            lo, hi = (mid, hi) if starts[mid] <= addr else (lo, mid)
        return starts[lo]

    todo, seen = [by_name['hal_boot_image_check']], set()
    while todo:
        f = todo.pop()
        if f not in seen:
            seen.add(f)
            todo += [start_of(t) for t in calls[f]]
    seen.add(by_name['hal_boot_early'])
    late = sorted(names[f] for f in seen if f - SDRAM >= 0xFE00)
    if late:
        failures.append(f'placement: past +0xFE00: {" ".join(late)}')
    print(f'placement: {len(seen)} functions, the last at '
          f'+{max(seen) - SDRAM:x}', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--case', '--part', dest='case', choices=('good', 'zeros', 'copy', 'dma'),
                   action='append', help='repeatable (default: all); --part as check.sh runs '
                   'each case as a job of its own')
    p.add_argument('--card', help='a stock fullflash with the card-boot patch: boot from the card')
    p.add_argument('--base', help='fullflash for the cable cases (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name prefix (default: ck-<board>-ic)')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    a.name = a.name or f'ck-{a.board}-ic'
    payload = ROOT / f'build/{a.board}-ram-debug/fw89-{a.board}.bin'
    elf = payload.with_suffix('.elf')
    if not a.no_build:
        run([sys.executable, 'tools/fw89.py', 'build', '--board', a.board, '--ram', '--debug'])
    if not payload.exists():
        sys.exit(f'{payload.relative_to(ROOT)} does not exist (build it, or drop --no-build)')
    failures = []
    check_placement(elf, failures)
    if a.card:
        if a.board not in CARD_DEVICES:
            sys.exit(f'no card boot for {a.board}')
        a.card = str(Path(a.card).resolve())
        for case in a.case or ['good', 'zeros']:
            if case not in ('good', 'zeros'):
                sys.exit(f'--card runs good and zeros only, not {case}')
            card_case(a, case, payload, failures)
    else:
        a.base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
        if not a.base:
            sys.exit(f'set FW89_FULLFLASH_{a.board.upper()} or pass --base')
        a.base = str(Path(a.base).resolve())
        for case in a.case or ['good', 'zeros', 'copy', 'dma']:
            cable_case(a, case, payload, elf, failures)
    for f in failures:
        print(f'FAIL {f}', flush=True)
    print('PASS' if not failures else f'FAIL ({len(failures)})', flush=True)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
