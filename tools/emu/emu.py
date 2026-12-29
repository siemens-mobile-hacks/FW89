#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Based on SE89's tools/emu.py by its owner, relicensed under MIT for FW89 (doc/decisions.md D15).
"""Headless pmb887x-emu driver for FW89.

  emu.py start NAME --device D --flash FILE [--rw] [--otp1 HEX] [--serial [--wait-serial]] [--wav]
                [--sdcard DIR|IMG] [--accessory A] [--startup S] [--gdb] [--trace CH] [--trace-io CH]
                [--trace-log CH] [--trace-time] [--bt-socket PATH|HOST:PORT] [--bt-serial PATH] [--battery MV] [--mic WAV]
                [--camera image:PNG|video:FILE|webcam]
                [--gsm cell|off|trxmux[:HOST:PORT]|osmotrx:HOST:PORT] [--gsm-arfcn N]
                [--gsm-pcs1900] [--gsm-gsmtap HOST] [--sim virtual|none] [--sim-imsi IMSI]
                [--sim-operator MCCMNC] [--sim-ki HEX] [--sim-pin1 PIN] [--sim-storage FILE]
                [-- QEMU ARGS]
  emu.py stop NAME
  emu.py key NAME KEY[:hold_ms] ...
  emu.py shot NAME OUT.png [--compare GOLDEN.png [--mask MASK.png] [--tolerance N] [--diff D.png]]
  emu.py compare ACTUAL.png GOLDEN.png [--mask MASK.png] [--tolerance N] [--diff D.png]
  emu.py serial NAME [--send TEXT] [--expect REGEX] [--timeout S]
  emu.py wait NAME (--seconds S | --serial REGEX [--timeout S])   (S: the phone's seconds)
  emu.py script NAME FILE OUTDIR
  emu.py capture NAME --device D --flash FILE [start options] --script FILE --out DIR [-- QEMU ARGS]
  emu.py mon NAME MONITOR COMMAND...
  emu.py esn BASE --device D [--out FLASH.esn]

Run state lives in build/run/NAME/. The given flash and card image are copied there first, so
they are never modified. See doc/testing.md, "Emulator driver".

A device D+VARIANT is the emulator's board D with other flash chips (FLASH_VARIANTS): a board file
of its own, build/run/NAME/board.toml, extends the emulator's and replaces each flash peripheral's
part. siemens-s75+spansion is an S75 with the Spansion S29WS256N (0001:227E:2230) on CS0 and CS2,
the owner's phone (doc/hw/nor-flash.md); +spansion-dyb the same with every sector's DYB set at
power-up (the part's other ordering option). D+pmic-REV is board D with the emulator's PMIC part
REV (PMIC_REVISIONS): siemens-el71+pmic-aa presents the identification 0x86 (the stock's type 4).
siemens-sl65+slider has the slider that the emulator's SL65 lacks (doc/emu-gaps).
D+mic connects a microphone to the PMIC, which the SGOLD boards of the emulator but the CX75 and M75
lack. D may also be a board file's path (FILE.toml). siemens-sp65 and siemens-c6v (DERIVED), which the
emulator has no board of, are the S65's and C65's hardware with their own hardware ID.

Every phone's battery is BATTERY_MV (--battery; 0 for the emulator's own, 3700 mV, which the S75
reads as 10 %, "Battery low"): board.toml sets its BATTERY peripheral's voltage.

PMB887X_MEMORY_TIMING=1 in the environment starts the emulator with its memory cost model
(--memory-timing).
"""
import argparse
import codecs
import fcntl
import hashlib
import os
import pty
import re
import select
import shutil
import signal
import socket
import struct
import subprocess
import sys
import termios
import threading
import time
import tty
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RUN = ROOT / 'build' / 'run'
ESN_CACHE = ROOT / 'build' / 'cache' / 'esn'
UPSTREAM = Path('/workspace/pmb887x-emu-latest/build')
EMU = os.environ.get('PMB887X_EMU', str(UPSTREAM / 'pmb887x-emu'))
AUDIO_RATE = 48000
START_TIMEOUT = 300
NAME_RE = re.compile(r'^[A-Za-z0-9._-]+$')
# Above every board's low-battery level (boards/<board>.toml), so no "Battery low" covers a test.
BATTERY_MV = 3800


class EmuError(Exception):
    pass


# Flash parts of the emulator's chip table (pmb887x-emu cfi-flash/parts.c) for D+VARIANT devices.
SPANSION_S29WS256N = 'vid = 0x0001, pid = 0x227E, pid2 = 0x2230, pid3 = 0x2200'
FLASH_VARIANTS = {
    'spansion': SPANSION_S29WS256N,
    'spansion-dyb': SPANSION_S29WS256N + ', dyb-protected = true',
}
# The emulator's D1094 parts (its "revision" property) and the identification each presents, with
# the stock's type for it (doc/hw/pmic.md fact 16). The boards' own is ed.
# Phones built like another one: that one's board and the hardware ID straps their stock demands
# (doc/hw/sgold-board-facts.md fact 13).
DERIVED = {
    'siemens-sp65': ('siemens-s65', {'HW_DET_MOB_TYPE1': 1, 'HW_DET_MOB_TYPE2': 1,
                                     'HW_DET_MOB_TYPE3': 0, 'HW_DET_MOB_TYPE4': 0,
                                     'HW_DET_MOB_TYPE5': 0}),
    'siemens-c6v': ('siemens-c65', {}),
}
PMIC_REVISIONS = {'ed': '0x85, type 2', 'ec': '0x94, type 0', 'db': '0xFC, type 0',
                  'bb': '0x9C, type 0', 'aa': '0x86, type 4'}
PMIC_VARIANT_RE = re.compile(r'pmic-([0-9a-f]{2})')
FLASH1_PINS = ('pins = { CE = "EBU_CS2", OE = "EBU_RD", WE = "EBU_WR", '
               '"A[0..23]" = "EBU_A[0..23]", "DQ[0..15]" = "EBU_AD[0..15]" }')
# D+flash-VVVV.DDDD[-VVVV.DDDD]: the emulator's part VVVV:DDDD on CS0 (FLASH0) and, with a second
# ID, another on CS2 (FLASH1); without it the board's own FLASH1 is left out. Only parts of the
# emulator's chip table (parts.c) start (doc/hw/flash-chips.md).
FLASH_SWAP_RE = re.compile(r'flash-([0-9a-f]{4})\.([0-9a-f]{4})(?:-([0-9a-f]{4})\.([0-9a-f]{4}))?')
EMU_FLASH_PIDS = {(0x0001, 0x227E): '0x227E, pid2 = 0x2230, pid3 = 0x2200'}
# A 32 MiB x16 die takes A0..23. PID 8819 alone is ambiguous (doc/hw/flash-chips.md, fact 4).
FLASH_32M = {('0089', '880d'), ('0089', '881c'), ('0089', '8819'), ('0001', '227e')}


def flash_part(vid, pid):
    v, p = int(vid, 16), int(pid, 16)
    return f'vid = 0x{v:04X}, pid = {EMU_FLASH_PIDS.get((v, p), f"0x{p:04X}, pid2 = 0, pid3 = 0")}'


def emulator_boards():
    """The emulator's board files (beside its build: ../hwdb/board)."""
    return Path(EMU).resolve().parent.parent / 'hwdb' / 'board'


def peripherals(path):
    """The peripherals of a board file and the files it extends or mixes in (one or a list). The
    emulator's files are not strict TOML (tomllib refuses them), hence the scan for the headers."""
    names, todo, seen = set(), [path], set()
    while todo and len(seen) < 32:
        path = todo.pop()
        if path in seen or not path.exists():
            continue
        seen.add(path)
        text = path.read_text()
        names |= set(re.findall(r'^\[peripheral\.(\w+)\]', text, re.M))
        for ref in re.findall(r'^(?:extends|mixins)\s*=\s*(\[[^\]]*\]|"[^"]+")', text, re.M):
            todo += [path.parent / f for f in re.findall(r'"([^"]+)"', ref)]
    return sorted(names)


def flash_peripherals(path):
    return [n for n in peripherals(path) if re.fullmatch(r'FLASH\d', n)]


def sd_slot(device):
    """Whether the emulator's board for DEVICE has a card slot (hwdb has none on the S68, D69,
    and QEMU then refuses a card); a board file it doesn't have is taken to have one."""
    base = device.split('+', 1)[0]
    path = emulator_boards() / f'{DERIVED.get(base, (base,))[0]}.toml'
    return not path.exists() or 'SD_SLOT' in peripherals(path)


def narrow_flash0(d):
    """A copy of the emulator's boards in d with no A24 on FLASH0: QEMU refuses a net to a line the
    part lacks, and a board that extends another can't take a pin away."""
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(emulator_boards(), d)
    for path in d.rglob('*.toml'):
        text = path.read_text()
        new = re.sub(r'(?ms)^\[peripheral\.FLASH0\]\n.*?(?=^\[|\Z)',
                     lambda m: m[0].replace('"A[0..24]" = "EBU_A[0..24]"',
                                            '"A[0..23]" = "EBU_A[0..23]"'), text)
        if new != text:
            path.write_text(new)
    return d


def board_file(device, d, battery=0, bt_wake=False):
    """The emulator's --device for DEVICE: itself, or a board file in d for D+VARIANT, a battery at
    BATTERY mV or bt_wake: the wire by which bluemoon_peer.py wakes an SGOLD phone, high while the
    part BT_WAKE isn't "open"."""
    base, _, variant = device.partition('+')
    derived = base in DERIVED
    base, straps = DERIVED.get(base, (base, {}))
    if not variant and not battery and not derived and not bt_wake:
        return device
    intel_pair = device == 'siemens-s68+intel-pair'
    pmic = PMIC_VARIANT_RE.fullmatch(variant)
    swap = FLASH_SWAP_RE.fullmatch(variant)
    mic = variant == 'mic'
    slider = device == 'siemens-sl65+slider'
    if (variant and not mic and not slider and not intel_pair and not swap and variant not in FLASH_VARIANTS and
            not (pmic and pmic.group(1) in PMIC_REVISIONS)):
        raise EmuError(f'unknown variant {variant!r}: {", ".join(FLASH_VARIANTS)}, '
                       + ', '.join(f'pmic-{r}' for r in PMIC_REVISIONS))
    base_file = (Path(base).resolve() if base.endswith('.toml') else
                 emulator_boards() / f'{base}.toml')
    if not base_file.exists():
        raise EmuError(f'no emulator board {base_file}')
    d.mkdir(parents=True, exist_ok=True)
    narrow = intel_pair or (swap and swap.group(1, 2) in FLASH_32M)
    if narrow and base_file.parent == emulator_boards():
        base_file = narrow_flash0(d / 'boards') / base_file.name
    lines = ['[board]', f'extends = "{os.path.relpath(base_file, d)}"']
    if battery and 'BATTERY' in peripherals(base_file):
        lines += ['', '[peripheral.BATTERY]', f'props = {{ voltage = {int(battery)} }}']
    if straps:
        lines += ['', '[gpio.inputs]', *(f'{pin} = {level}' for pin, level in straps.items())]
    if pmic:
        lines += ['', '[peripheral.PMIC]', f'props = {{ revision = 0x{pmic.group(1).upper()} }}']
    if mic:
        lines += ['', '[peripheral.MICROPHONE]', 'type = "microphone"',
                  'pins = { A = "PMIC:MIC1A", B = "PMIC:MIC1B" }', 'props = { gain = 880 }']
    if bt_wake:
        lines += ['', '[peripheral.BT_WAKE]', 'type = "slider-sensor"', 'pins = { OPEN = ["KP_IN6", "CAPCOM1:CC4"] }',
                  'props = { "travel-ms" = 1 }']
    if slider:
        lines += ['', '[peripheral.SLIDER]', 'type = "slider-sensor"',
                  'pins = { OPEN = ["HALL_2", "CAPCOM1:CC4"], CLOSED = ["HALL_1", "SCU:EXTI0"] }']
    if intel_pair:
        # S68 stock v31/v52, doc/hw/board-s68.md. The default S68 has no FLASH1.
        lines += ['', '[peripheral.FLASH0]', 'props = { vid = 0x0089, pid = 0x880D }',
                  '', '[peripheral.FLASH1]', 'type = "cfi-flash"', FLASH1_PINS,
                  'props = { vid = 0x0089, pid = 0x881C }']
    if swap:
        lines += ['', '[peripheral.FLASH0]', f'props = {{ {flash_part(*swap.group(1, 2))} }}']
        if swap.group(3):
            lines += ['', '[peripheral.FLASH1]', 'type = "cfi-flash"', FLASH1_PINS,
                      f'props = {{ {flash_part(*swap.group(3, 4))} }}']
        elif 'FLASH1' in flash_peripherals(base_file):
            raise EmuError(f'{base} has a second flash: give both IDs')
    for name in flash_peripherals(base_file) if variant and not (pmic or intel_pair or swap or mic or slider) else ():
        lines += ['', f'[peripheral.{name}]', f'props = {{ {FLASH_VARIANTS[variant]} }}']
    out = d / 'board.toml'
    out.write_text('\n'.join(lines) + '\n')
    return str(out)


def rundir(name):
    if name in ('.', '..') or not NAME_RE.fullmatch(name):
        raise EmuError(f'bad instance name {name!r}')
    # serial-in.sock is the longest socket name in the directory; AF_UNIX takes 107 bytes.
    longest = RUN / name / 'serial-in.sock'
    if len(os.fsencode(longest)) > 107:
        raise EmuError(f'instance name {name!r} too long: {longest} is over the 107 bytes of a '
                       'socket path')
    return RUN / name


def pid_alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def read_pid(path):
    try:
        return int(path.read_text())
    except (FileNotFoundError, ValueError):
        return None


def last_error(name):
    try:
        lines = (rundir(name) / 'emu.log').read_text(errors='replace').splitlines()
    except FileNotFoundError:
        return ''
    errors = [line for line in lines if 'error' in line.lower() or 'qemu-system' in line]
    return (errors or lines or [''])[-1]


def monitor(name, line, timeout=120.0):
    s = socket.socket(socket.AF_UNIX)
    s.settimeout(timeout)
    try:
        s.connect(str(rundir(name) / 'mon.sock'))
    except (FileNotFoundError, ConnectionRefusedError):
        raise EmuError(f'{name} is not running: {last_error(name)}') from None
    buf = b''
    while not buf.endswith(b'(qemu) '):
        chunk = s.recv(65536)
        if not chunk:
            break
        buf += chunk
    s.sendall((line + '\n').encode())
    buf = b''
    while not buf.endswith(b'(qemu) '):
        chunk = s.recv(65536)
        if not chunk:
            break
        buf += chunk
    s.close()
    return buf.decode(errors='replace')


# --- the phone's time ----------------------------------------------------------------------------
# The emulator's clock runs by the instructions the phone executes (vcpu-timers): a loaded host
# slows the phone and its clock alike, so a limit in the phone's time means the same work whatever
# the load. doc/testing.md, "Emulator tests in check.sh".

STM_TIM0 = 0xF4B00010  # the STM's free-running 1 MHz counter (hal/src/stm/stm.c, the stock's too)
# A limit in the phone's time also ends after this many times its length in the host's.
HOST_SLACK = 10


def phone_us(name):
    """The phone's STM counter in microseconds, or None (not running, no monitor)."""
    try:
        m = re.search(r':\s*0x([0-9a-f]+)', monitor(name, f'xp /1wx {STM_TIM0:#x}'))
    except (EmuError, OSError):
        return None
    return int(m[1], 16) if m else None


class PhoneClock:
    """Seconds of the phone's time since it was made. The phone's clock never runs ahead of the
    host's, so a step longer than the host's since the last reading is a reset or a new instance
    (the counter started again): then the counter's value counts, up to the host's step. While
    the counter can't be read (no instance, the monitor held elsewhere) or doesn't move (the
    emulator paused: gdb, a stopped VM) the host's time counts, as a running phone's always moves."""

    def __init__(self, name):
        self.name, self.spent = name, 0.0
        self.last, self.host = phone_us(name), time.monotonic()

    def elapsed(self):
        now, host = phone_us(self.name), time.monotonic()
        span = host - self.host
        if now is None or self.last is None or now == self.last:
            self.spent += span
        else:
            step = ((now - self.last) & 0xFFFFFFFF) / 1e6
            self.spent += step if step <= span + 1.0 else min(now / 1e6, span + 1.0)
        self.last, self.host = now, host
        return self.spent


class PhoneDeadline:
    """A limit of SECONDS of the phone's time from now. The STM is read when the deadline is made
    and then only once the host's time could have reached the limit, so a wait that ends in time
    costs one monitor command. After HOST_SLACK times SECONDS of the host's it expires anyway."""

    def __init__(self, name, seconds, slack=HOST_SLACK):
        self.seconds = seconds
        self.clock = PhoneClock(name)
        start = self.clock.host
        self.check = start + seconds
        self.cap = start + max(seconds * slack, seconds + 60)

    def expired(self):
        now = time.monotonic()
        if now >= self.cap:
            return True
        if now < self.check:
            return False
        left = self.seconds - self.clock.elapsed()
        if left <= 0:
            return True
        self.check = now + max(left, 0.2)
        return False

    def left(self):
        """Host seconds until the limit can expire at the soonest (for a socket's timeout)."""
        return max(0.0, min(self.check, self.cap) - time.monotonic())


def phone_sleep(name, seconds, slack=HOST_SLACK):
    """Sleeps SECONDS of the phone's time."""
    deadline = PhoneDeadline(name, seconds, slack)
    while not deadline.expired():
        time.sleep(min(deadline.left(), 0.5) or 0.05)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def esn_cache_path(base):
    """Cached .esn sidecar for a base fullflash (keyed by its SHA-256)."""
    return ESN_CACHE / (sha256_file(base) + '.esn')


FICLONE = 0x40049409  # linux/fs.h


def clone(src, dst):
    """Copies a file; on btrfs and XFS the copy takes no room until one of the two changes."""
    with open(src, 'rb') as a, open(dst, 'wb') as b:
        try:
            fcntl.ioctl(b, FICLONE, a.fileno())
            return
        except OSError:
            pass
    shutil.copyfile(src, dst)


def note_source(path):
    """Under check.sh: lists a flash or card this test made itself, not one made before the test
    started, for check.sh to delete once the test has passed."""
    owner = os.environ.get('FW89_CHECK_RUN')
    listing = ROOT / 'build' / f'check-made-{owner}'
    if not owner or not listing.exists() or not path.is_relative_to(ROOT / 'build'):
        return
    started = os.environ.get('FW89_CHECK_START')
    if started and path.stat().st_mtime >= float(started):
        with open(listing, 'a') as f:
            f.write(f'{path}\n')


def find_sidecar(flash):
    """FLASH.esn if it exists, else the cache entry for FLASH, else None."""
    sidecar = Path(str(flash) + '.esn')
    if sidecar.exists():
        return sidecar
    cached = esn_cache_path(flash)
    return cached if cached.exists() else None


def ensure_esn(base, device):
    """Returns the cached sidecar of a stock fullflash, letting the emulator search for the ESN
    first if needed."""
    cached = esn_cache_path(base)
    if not cached.exists():
        name = f'{ROOT.name}-esn-{cached.stem[:12]}'
        start(name, device, base)
        stop(name, quiet=True)
        shutil.rmtree(rundir(name), ignore_errors=True)
        if not cached.exists():
            raise EmuError(f'the emulator found no ESN for {base}')
    return cached


# --- serial bridge -------------------------------------------------------------------------------
# QEMU connects to serial.sock as a client. The bridge logs everything it receives to serial.log
# and forwards whatever clients of serial-in.sock send to the phone. Clients of serial-io.sock
# get the phone's output as well: a socket for tools that set DTR, which a pty refuses (sieobex's
# unix:// ports). serial.pty links to a
# pseudo-terminal that works like a USB-serial adapter: what the phone sends can be read from
# it, and what is written to it goes to the phone. The bsp's boot.sh uses it (-d serial.pty).
# Nobody has to read it: when its buffer is full, unread output is dropped there (serial.log
# keeps everything).

def bridge(name):
    d = rundir(name)
    qemu_path, in_path, pty_link = d / 'serial.sock', d / 'serial-in.sock', d / 'serial.pty'
    io_path = d / 'serial-io.sock'
    for p in (qemu_path, in_path, pty_link, io_path):
        p.unlink(missing_ok=True)
    master, slave = pty.openpty()
    tty.setraw(slave)
    os.set_blocking(master, False)
    pty_link.symlink_to(os.ttyname(slave))
    srv = socket.socket(socket.AF_UNIX)
    srv.bind(str(qemu_path))
    srv.listen(1)
    inp = socket.socket(socket.AF_UNIX)
    inp.bind(str(in_path))
    inp.listen(4)
    io = socket.socket(socket.AF_UNIX)
    io.bind(str(io_path))
    io.listen(4)
    io_clients = []
    conn, _ = srv.accept()
    lock = threading.Lock()

    # Each client gets its own thread and its bytes are forwarded as they arrive, so an
    # interactive console and scripted sends can be connected at the same time.
    def forward_client(c):
        with c:
            while chunk := c.recv(65536):
                with lock:
                    conn.sendall(chunk)

    def accept_inputs(server, listening):
        while True:
            c, _ = server.accept()
            if listening:
                io_clients.append(c)
            threading.Thread(target=forward_client, args=(c,), daemon=True).start()

    def to_io(chunk):
        for c in list(io_clients):
            try:
                c.sendall(chunk)
            except OSError:
                io_clients.remove(c)

    def forward_pty():
        while True:
            select.select([master], [], [])
            try:
                chunk = os.read(master, 65536)
            except BlockingIOError:
                continue
            except OSError:
                time.sleep(0.05)
                continue
            with lock:
                conn.sendall(chunk)

    def to_pty(chunk):
        while chunk:
            try:
                chunk = chunk[os.write(master, chunk):]
            except BlockingIOError:
                termios.tcflush(slave, termios.TCIFLUSH)

    # Serial-port libraries open the pty exclusively (TIOCEXCL); on a pty that outlasts the close,
    # so a second boot.sh would get EBUSY. The bridge holds the slave and clears it.
    def clear_exclusive():
        while True:
            fcntl.ioctl(slave, termios.TIOCNXCL)
            time.sleep(0.5)

    threading.Thread(target=accept_inputs, args=(inp, False), daemon=True).start()
    threading.Thread(target=accept_inputs, args=(io, True), daemon=True).start()
    threading.Thread(target=forward_pty, daemon=True).start()
    threading.Thread(target=clear_exclusive, daemon=True).start()
    with open(d / 'serial.log', 'ab', buffering=0) as log:
        while chunk := conn.recv(65536):
            log.write(chunk)
            to_pty(chunk)
            to_io(chunk)


def start_bridge(name):
    d = rundir(name)
    (d / 'serial.log').write_bytes(b'')
    p = subprocess.Popen([sys.executable, str(Path(__file__).resolve()), '_bridge', name],
        stdout=open(d / 'bridge.log', 'w'), stderr=subprocess.STDOUT,
        stdin=subprocess.DEVNULL, start_new_session=True)
    (d / 'bridge.pid').write_text(str(p.pid))
    # Up to 30 s: a fresh Python process can take several seconds to start on a loaded machine.
    for _ in range(600):
        if (d / 'serial-in.sock').exists():
            return
        if p.poll() is not None:
            break
        time.sleep(0.05)
    raise EmuError(f'serial bridge did not start: see {d}/bridge.log')


def serial_send(name, data):
    s = socket.socket(socket.AF_UNIX)
    s.connect(str(rundir(name) / 'serial-in.sock'))
    s.sendall(data)
    s.close()


def serial_expect(name, regex, timeout, offset=0):
    """Waits until REGEX matches serial.log from OFFSET on, for TIMEOUT seconds of the phone's
    time; returns the end offset of the match."""
    log = rundir(name) / 'serial.log'
    if not log.exists():
        raise EmuError(f'{name} was not started with --serial')
    pattern = re.compile(regex.encode())
    deadline = PhoneDeadline(name, timeout)
    while True:
        m = pattern.search(log.read_bytes(), offset)
        if m:
            print(f'serial: {m.group(0).decode(errors="replace")!r}')
            return m.end()
        if deadline.expired():
            raise EmuError(f'serial: no match for {regex!r} within {timeout} s of the phone\'s '
                           f'time (log: {log})')
        time.sleep(0.2)


# --- start / stop --------------------------------------------------------------------------------

TRXMUX_DEFAULT = '127.0.0.1:5750'


def gsm_args(gsm=None, arfcn=None, pcs1900=False, gsmtap=None):
    """Emulator options for the network: the built-in cell (default), none, or an Osmocom
    network through trxmux (several phones) or a single osmo-bts-trx."""
    mode, _, addr = (gsm or 'cell').partition(':')
    if mode == 'cell':
        if addr:
            raise EmuError('--gsm cell takes no address')
        args = []
        if arfcn is not None:
            args += ['--gsm-arfcn', str(arfcn)]
        if pcs1900:
            args.append('--gsm-pcs1900')
        if gsmtap:
            args += ['--gsm-gsmtap', gsmtap]
        return args
    if arfcn is not None or pcs1900 or gsmtap:
        raise EmuError('--gsm-arfcn, --gsm-pcs1900 and --gsm-gsmtap apply to the built-in cell only')
    if mode == 'off' and not addr:
        return ['--gsm-off']
    if mode == 'trxmux':
        return ['--gsm-trxmux', addr or TRXMUX_DEFAULT]
    if mode == 'osmotrx' and addr:
        return ['--gsm-osmotrx', addr]
    raise EmuError(f'bad --gsm {gsm!r}: cell, off, trxmux[:HOST:PORT] or osmotrx:HOST:PORT')


def sim_args(sim=None, imsi=None, operator=None, ki=None, pin1=None, storage=None):
    """Virtual SIM options. A storage file is used in place: it holds the card's files and PIN
    state between runs and is created when missing."""
    args = []
    for opt, val in (('--sim', sim), ('--sim-imsi', imsi), ('--sim-operator', operator),
                     ('--sim-ki', ki), ('--sim-pin1', pin1)):
        if val:
            args += [opt, val]
    if storage:
        args += ['--sim-storage', str(Path(storage).resolve())]
    return args


def start(name, device, flash, serial=False, wav=False, sdcard=None, accessory=None,
        startup=None, gdb=False, trace=None, trace_io=None, trace_log=None, trace_time=False,
        rw=False, gsm=(), sim=(), qemu=(), wait_serial=False, imei=None, esn=None,
        bt_socket=None, bt_serial=None, battery=BATTERY_MV, otp1=None, mic=None, camera=None, usb_ip=None,
        usb_serial=None, sdcard_type=None):
    d = rundir(name)
    flash = Path(flash).resolve()
    if not flash.is_file() or flash.is_relative_to(d.resolve()):
        raise EmuError(f'flash must be a file outside the run directory: {flash}')
    for what, path in (('card', sdcard), ('microphone', mic), ('camera', (camera or '').partition(':')[2])):
        if path and Path(path).resolve().is_relative_to(d.resolve()):
            raise EmuError(f'{what} must be outside the run directory, which is made afresh: {path}')
    stop(name, quiet=True)
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir(parents=True)
    if owner := os.environ.get('FW89_CHECK_RUN'):
        (d / '.check-run').write_text(owner)
    copy = d / 'flash.bin'
    clone(flash, copy)
    note_source(flash)

    args = [EMU, '--device', board_file(device, d, battery, bool(bt_serial)), '--fullflash', str(copy), '--headless',
            '--qemu-monitor', f'unix:{d / "mon.sock"},server=on,wait=off']
    # The emulator opens the flash read-only unless told otherwise; with --rw it writes what the
    # phone programs back into the copy (after about 1 s, and in full when the VM stops).
    if rw:
        args.append('--rw')

    # A stock fullflash's sidecar saves the emulator the search for its ESN. An FW89 flash needs
    # neither: the emulator gives it its default identity. With imei and esn (a test's own
    # identity, doc/hw/imei.md) the emulator builds the OTP from them alone.
    # otp1 (hex) is the IMEI area's raw bytes instead (FFFFFFFFFFFFFFFF: blank, doc/hw/imei.md):
    # then no --siemens-* option, as either makes the emulator rebuild OTP1 from an IMEI, and the
    # ESN's OTP0 stays blank.
    sidecar = None if imei or esn or otp1 else find_sidecar(flash)
    if otp1:
        args += ['--flash-otp1', otp1]
        esn_note = f'none (OTP0 blank), OTP1 {otp1} given'
    elif imei or esn:
        if imei:
            args += ['--siemens-imei', imei]
        if esn:
            args += ['--siemens-esn', esn]
        esn_note = f'{esn or "default"}, IMEI {imei or "default"} given'
    elif sidecar:
        shutil.copyfile(sidecar, str(copy) + '.esn')
        esn_note = f'from {sidecar}'
    else:
        esn_note = 'none: the emulator searches for it'
    if bt_socket:
        args += ['--bt-socket', bt_socket if ':' in bt_socket else str(Path(bt_socket).resolve())]
    if usb_serial:
        args += ['--serial', f'USB={usb_serial}']
    if usb_ip:
        args += ['--usb-ip', usb_ip, '--no-usb-auto-attach']
    if accessory:
        args += ['--accessory', accessory]
    if startup:
        args += ['--startup', startup]
    if gdb:
        args.append('--gdb')
    for opt, val in (('--trace', trace), ('--trace-io', trace_io), ('--trace-log', trace_log)):
        if val:
            args += [opt, val]
    if trace_time:
        args.append('--trace-time')
    if os.environ.get('PMB887X_MEMORY_TIMING') == '1':
        args.append('--memory-timing')
    args += list(gsm) + list(sim)
    if sdcard and not sd_slot(device):
        print(f'emu.py: {device} has no card slot in the emulator, started without the card',
              file=sys.stderr)
        sdcard = None
    if sdcard:
        sd = Path(sdcard).resolve()
        if not sd.exists():
            raise EmuError(f'no such card: {sd}')
        if sd.is_file():
            clone(sd, d / 'sdcard.img')
            note_source(sd)
            sd = d / 'sdcard.img'
        args += ['--sdcard', str(sd)]
        if sdcard_type:
            args += ['--sdcard-type', sdcard_type]
    if wait_serial and not serial:
        raise EmuError('--wait-serial needs --serial')
    if serial:
        start_bridge(name)
        args += ['--serial', f'unix:{d / "serial.sock"}']
    # Serial-boot mode: a stub waits for the first byte on USART0, then enters the boot ROM, which
    # loads a program over the serial line (the bsp's boot.sh, doc/testing.md).
    if wait_serial:
        args.append('--wait-for-serial')
    # What the camera's lens sees: image:PNG, video:FILE (looped in guest time) or webcam; dark
    # without it.
    if camera:
        kind, _, path = camera.partition(':')
        args += ['--camera', f'{kind}:{Path(path).resolve()}' if path else camera]
    extra = []
    if wav or mic:
        # The microphone reads what is appended to MIC after capture starts (tools/emu/micfeed.py),
        # silence while nothing is.
        audio = f'driver=wav,path={d / "audio.wav"},out.frequency={AUDIO_RATE}'
        if mic:
            audio += f',in-path={Path(mic).resolve()}'
        extra += ['-audio', audio]
    if trace or trace_io or trace_log:
        extra += ['-D', str(d / 'trace.log')]
    # QEMU gives its -serial options to USART0 and USART1 in this order; the emulator's own
    # --serial USART1= takes no socket.
    if bt_serial:
        extra += ([] if serial else ['-serial', 'none']) + ['-serial', f'unix:{Path(bt_serial).resolve()}']
    extra += list(qemu)
    if extra:
        args += ['--', *extra]

    (d / 'cmdline').write_text(' '.join(map(str, args)) + '\n')
    t0 = time.monotonic()
    p = subprocess.Popen(args, stdout=open(d / 'emu.log', 'w'), stderr=subprocess.STDOUT,
        stdin=subprocess.DEVNULL, start_new_session=True)
    (d / 'pid').write_text(str(p.pid))
    while True:
        if p.poll() is not None:
            stop(name, quiet=True)
            raise EmuError(f'emulator exited: {last_error(name)} (see {d}/emu.log)')
        if time.monotonic() - t0 > START_TIMEOUT:
            stop(name, quiet=True)
            raise EmuError(f'emulator did not start within {START_TIMEOUT} s: see {d}/emu.log')
        if (d / 'mon.sock').exists():
            try:
                if 'VM status' in monitor(name, 'info status', timeout=2):
                    break
            except (EmuError, OSError):
                pass
        time.sleep(0.1)
    (d / 'started').write_text(f'{time.time():.3f}\n')

    written = Path(str(copy) + '.esn')
    if imei or esn or otp1:
        pass
    elif not sidecar and written.exists():
        cached = esn_cache_path(flash)
        ESN_CACHE.mkdir(parents=True, exist_ok=True)
        # Other instances may read the cache meanwhile: replace the entry in one step.
        tmp = cached.with_name(f'{cached.name}.{os.getpid()}')
        shutil.copyfile(written, tmp)
        tmp.replace(cached)
        esn_note = f'searched, cached as {cached.relative_to(ROOT)}'
    elif not sidecar:
        esn_note = "the emulator's default"
    print(f'started {name} pid {p.pid} in {time.monotonic() - t0:.1f} s; ESN: {esn_note}')


def kill_group(pgid, marker):
    """SIGKILLs the processes of group PGID whose command line mentions MARKER, so that a PID
    reused by an unrelated process is left alone."""
    for proc in Path('/proc').iterdir():
        if not proc.name.isdigit():
            continue
        try:
            stat = (proc / 'stat').read_text()
            cmdline = (proc / 'cmdline').read_bytes()
        except OSError:
            continue
        if int(stat.rsplit(')', 1)[1].split()[2]) == pgid and marker.encode() in cmdline:
            try:
                os.kill(int(proc.name), signal.SIGKILL)
            except ProcessLookupError:
                pass


def stop(name, quiet=False):
    d = rundir(name)
    pid = read_pid(d / 'pid')
    if pid is not None:
        if pid_alive(pid):
            try:
                monitor(name, 'quit', timeout=3)
            except (EmuError, OSError):
                pass
            for _ in range(50):
                if not pid_alive(pid):
                    break
                time.sleep(0.1)
        kill_group(pid, str(d))
        try:
            os.waitpid(pid, os.WNOHANG)
        except ChildProcessError:
            pass
        (d / 'pid').unlink(missing_ok=True)
        if not quiet:
            print(f'stopped {name}')
    bpid = read_pid(d / 'bridge.pid')
    if bpid is not None:
        # With the emulator gone the bridge ends by itself once it has logged all it was sent; a
        # loaded host may not have read the last lines yet (nor_data's power cuts count them).
        for _ in range(50 if pid is not None else 0):
            if not pid_alive(bpid):
                break
            time.sleep(0.1)
        kill_group(bpid, f'_bridge\0{name}')
        (d / 'bridge.pid').unlink(missing_ok=True)


# --- keys and screenshots ------------------------------------------------------------------------

def key(name, spec):
    k, _, hold = spec.partition(':')
    hold = int(hold or 120)
    monitor(name, f'sendkey {k} {hold}')
    phone_sleep(name, hold / 1000 + 0.5)


def ppm_to_png(src, dst):
    data = Path(src).read_bytes()
    _magic, w, h, _maxval, _rest = data.split(maxsplit=4)
    w, h = int(w), int(h)
    pix = data[len(data) - w * h * 3:]
    raw = b''.join(b'\0' + pix[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))

    png = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
        + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))
    Path(dst).write_bytes(png)


def shot(name, out):
    out = Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    ppm = rundir(name) / 'shot.ppm'
    ppm.unlink(missing_ok=True)
    monitor(name, f'screendump {ppm}')
    size = -1
    for _ in range(100):
        if ppm.exists() and ppm.stat().st_size > 0 and ppm.stat().st_size == size:
            break
        size = ppm.stat().st_size if ppm.exists() else -1
        time.sleep(0.05)
    ppm_to_png(ppm, out)


def compare(actual, golden, mask=None, tolerance=0, diff=None):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import screen
    result = screen.compare_files(actual, golden, mask, tolerance)
    if diff is None:
        diff = Path(actual).with_suffix('.diff.png')
    if result.ok:
        print(f'compare: {actual} matches {golden}')
        return True
    if result.diff is not None:
        screen.save_png(result.diff, diff)
        print(f'compare: {result.message}; diff image {diff}')
    else:
        print(f'compare: {result.message}')
    return False


# --- scripts -------------------------------------------------------------------------------------

def script(name, path, outdir):
    """Lines: 'sleep S', 'key K[:ms] ...', 'shot NAME', 'send TEXT', 'expect REGEX [TIMEOUT]',
    '# comment'.

    'send' writes TEXT (with \\r, \\n, \\xNN escapes) to the serial console. Each expect searches
    the serial log after the previous expect's match or send, whichever is later."""
    offset = 0
    for n, raw in enumerate(Path(path).read_text().splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith('#'):
            continue
        op, _, rest = line.partition(' ')
        rest = rest.strip()
        if op == 'sleep':
            phone_sleep(name, float(rest))
        elif op == 'key':
            for k in rest.split():
                key(name, k)
        elif op == 'shot':
            out = Path(outdir) / (rest + '.png')
            shot(name, out)
            print(f'shot {out}')
        elif op == 'send':
            log = rundir(name) / 'serial.log'
            if not log.exists():
                raise EmuError(f'{name} was not started with --serial')
            offset = log.stat().st_size
            serial_send(name, decode_text(rest))
        elif op == 'expect':
            m = re.match(r'^(.*?)(?:\s+(\d+(?:\.\d+)?))?$', rest)
            offset = serial_expect(name, m.group(1), float(m.group(2) or 30), offset)
        else:
            raise EmuError(f'{path}:{n}: bad line {raw!r}')


# --- command line --------------------------------------------------------------------------------

def add_start_options(p):
    p.add_argument('--device', required=True, help='siemens-el71 or siemens-s75')
    p.add_argument('--flash', required=True, help='fullflash; copied, never modified')
    p.add_argument('--rw', action='store_true',
                   help='keep what the phone writes to flash in build/run/NAME/flash.bin')
    p.add_argument('--siemens-imei', metavar='IMEI',
                   help="the IMEI in the flash's OTP (15 digits), instead of a sidecar's")
    p.add_argument('--otp1', metavar='HEX',
                   help="flash 0's OTP1 (the IMEI area) raw, e.g. FFFFFFFFFFFFFFFF; wins over IMEI")
    p.add_argument('--siemens-esn', metavar='HEX',
                   help="the ESN in the flash's OTP, instead of a sidecar's")
    p.add_argument('--serial', action='store_true', help='USART0 to build/run/NAME/serial.log')
    p.add_argument('--wait-serial', action='store_true',
                   help='serial-boot mode: wait for the first serial byte, then the boot ROM')
    p.add_argument('--wav', action='store_true', help='record audio to build/run/NAME/audio.wav')
    p.add_argument('--mic', metavar='WAV',
                   help='microphone input: the samples appended to this 16-bit PCM WAV while the '
                   'phone records (EL71, E71, S68)')
    p.add_argument('--camera', metavar='image:PNG|video:FILE|webcam',
                   help="what the camera sees (dark without it): the EL71 and the "
                        "E71, S75 and C81")
    p.add_argument('--sdcard', metavar='DIR|IMG', help='memory card (an image is copied first)')
    p.add_argument('--sdcard-type', metavar='TYPE',
                   help='sd (default) or mmc, the kind by the size; or sdsc, sdhc, mmc3, mmc4')
    p.add_argument('--bt-socket', metavar='PATH|HOST:PORT',
                   help='Bluetooth H4 server, e.g. the private bt-server-bredr from bt_peer.py')
    p.add_argument('--bt-serial', metavar='PATH',
                   help='USART1 on the listening UNIX socket PATH: a controller played by a program '
                        '(tools/emu/bluemoon_peer.py), for the boards the emulator has none for')
    p.add_argument('--accessory')
    p.add_argument('--startup', help='ONLINE (default), OFFLINE or PTEST')
    p.add_argument('--gdb', action='store_true', help='gdb server on :1234, CPU halted')
    p.add_argument('--trace', metavar='CH')
    p.add_argument('--trace-io', metavar='CH')
    p.add_argument('--trace-log', metavar='CH')
    p.add_argument('--trace-time', action='store_true')
    p.add_argument('--gsm', metavar='MODE',
                   help='cell (built-in, default), off, trxmux[:HOST:PORT] (Osmocom network, '
                   f'default {TRXMUX_DEFAULT}) or osmotrx:HOST:PORT')
    p.add_argument('--gsm-arfcn', type=int, metavar='N', help='built-in cell channel (512)')
    p.add_argument('--gsm-pcs1900', action='store_true', help='--gsm-arfcn is PCS1900')
    p.add_argument('--gsm-gsmtap', metavar='HOST', help='GSMTAP copy of the built-in cell')
    p.add_argument('--sim', choices=('virtual', 'none'))
    p.add_argument('--sim-imsi', metavar='IMSI')
    p.add_argument('--sim-operator', metavar='MCCMNC')
    p.add_argument('--sim-ki', metavar='HEX')
    p.add_argument('--sim-pin1', metavar='PIN')
    p.add_argument('--sim-storage', metavar='FILE', help='SIM state, kept in place between runs')
    p.add_argument('--battery', metavar='MV', type=int, default=BATTERY_MV,
                   help=f'the battery voltage (default {BATTERY_MV}; 0: the emulator board\'s own)')


def start_kwargs(a, qemu):
    return dict(rw=a.rw, serial=a.serial, wav=a.wav, sdcard=a.sdcard, sdcard_type=a.sdcard_type, accessory=a.accessory,
        startup=a.startup, gdb=a.gdb, trace=a.trace, trace_io=a.trace_io,
        trace_log=a.trace_log, trace_time=a.trace_time,
        gsm=gsm_args(a.gsm, a.gsm_arfcn, a.gsm_pcs1900, a.gsm_gsmtap),
        sim=sim_args(a.sim, a.sim_imsi, a.sim_operator, a.sim_ki, a.sim_pin1, a.sim_storage),
        qemu=qemu, wait_serial=a.wait_serial, imei=a.siemens_imei,
        esn=a.siemens_esn, bt_socket=a.bt_socket, bt_serial=a.bt_serial, battery=a.battery, otp1=a.otp1, mic=a.mic, camera=a.camera)


def decode_text(text):
    """Backslash escapes (\\r, \\xNN) become their bytes; other text is sent as UTF-8."""
    return codecs.escape_decode(text.encode('utf-8'))[0]


def parser():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)

    p = sub.add_parser('start', help='boot a copy of a flash in the background')
    p.add_argument('name')
    add_start_options(p)

    p = sub.add_parser('stop', help='stop an instance (its run directory is kept)')
    p.add_argument('name')

    p = sub.add_parser('key', help='press keys (QEMU key names, KEY:hold_ms)')
    p.add_argument('name')
    p.add_argument('keys', nargs='+')

    for cmd in ('shot', 'compare'):
        p = sub.add_parser(cmd, help='screenshot to PNG' if cmd == 'shot' else 'compare two PNGs')
        if cmd == 'shot':
            p.add_argument('name')
            p.add_argument('out')
            p.add_argument('--compare', metavar='GOLDEN')
        else:
            p.add_argument('out', metavar='actual')
            p.add_argument('compare', metavar='golden')
        p.add_argument('--mask', help='PNG: non-black pixels are not compared')
        p.add_argument('--tolerance', type=int, default=0, help='allowed per-channel difference')
        p.add_argument('--diff', help='diff image (default OUT.diff.png)')

    p = sub.add_parser('serial', help='send to or expect on the serial console')
    p.add_argument('name')
    p.add_argument('--send', metavar='TEXT', help='text with \\r, \\n, \\xNN escapes')
    p.add_argument('--expect', metavar='REGEX', help='with --send: only output after the send')
    p.add_argument('--timeout', type=float, default=30)

    p = sub.add_parser('wait', help='wait for time or serial output')
    p.add_argument('name')
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument('--seconds', type=float)
    g.add_argument('--serial', metavar='REGEX')
    p.add_argument('--timeout', type=float, default=30)

    p = sub.add_parser('script', help='run a key script')
    p.add_argument('name')
    p.add_argument('file')
    p.add_argument('outdir')

    p = sub.add_parser('capture', help='start, run a script, stop')
    p.add_argument('name')
    add_start_options(p)
    p.add_argument('--script', required=True)
    p.add_argument('--out', required=True)

    p = sub.add_parser('mon', help='QEMU monitor command')
    p.add_argument('name')
    p.add_argument('command', nargs=argparse.REMAINDER)

    p = sub.add_parser('esn', help='cache the ESN sidecar of a stock fullflash')
    p.add_argument('base')
    p.add_argument('--device', required=True)
    p.add_argument('--out', help='also copy the sidecar here')

    p = sub.add_parser('_bridge')
    p.add_argument('name')
    return ap


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    qemu = []
    if '--' in argv and argv[0] in ('start', 'capture'):
        i = argv.index('--')
        argv, qemu = argv[:i], argv[i + 1:]
    a = parser().parse_args(argv)
    try:
        if a.cmd == 'start':
            start(a.name, a.device, a.flash, **start_kwargs(a, qemu))
        elif a.cmd == 'stop':
            stop(a.name)
        elif a.cmd == 'key':
            for k in a.keys:
                key(a.name, k)
        elif a.cmd == 'shot':
            shot(a.name, a.out)
            print(f'shot {a.out}')
            if a.compare and not compare(a.out, a.compare, a.mask, a.tolerance, a.diff):
                return 1
        elif a.cmd == 'compare':
            if not compare(a.out, a.compare, a.mask, a.tolerance, a.diff):
                return 1
        elif a.cmd == 'serial':
            if not a.send and not a.expect:
                raise EmuError('serial: give --send, --expect or both')
            offset = 0
            if a.send:
                log = rundir(a.name) / 'serial.log'
                offset = log.stat().st_size if log.exists() else 0
                serial_send(a.name, decode_text(a.send))
            if a.expect:
                serial_expect(a.name, a.expect, a.timeout, offset)
        elif a.cmd == 'wait':
            if a.seconds is not None:
                phone_sleep(a.name, a.seconds)
            else:
                serial_expect(a.name, a.serial, a.timeout)
        elif a.cmd == 'script':
            script(a.name, a.file, a.outdir)
        elif a.cmd == 'capture':
            start(a.name, a.device, a.flash, **start_kwargs(a, qemu))
            try:
                script(a.name, a.script, a.out)
            finally:
                stop(a.name)
        elif a.cmd == 'mon':
            out = monitor(a.name, ' '.join(a.command))
            print('\n'.join(line for line in out.replace('\r', '').split('\n')
                if line and '\x1b' not in line and not line.startswith('(qemu)')))
        elif a.cmd == 'esn':
            cached = ensure_esn(Path(a.base).resolve(), a.device)
            if a.out:
                shutil.copyfile(cached, a.out)
            print(cached)
        elif a.cmd == '_bridge':
            bridge(a.name)
    except (EmuError, OSError) as e:
        print(f'emu.py: {e}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
