#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""RAM-boot acceptance in the emulator's serial-boot mode (doc/tasks/T7.5-ram-boot.md,
doc/ramboot.md).

For one board, each payload on a fresh copy of the user's fullflash that the emulator opens
read-write (emu.py start --rw --serial --wait-serial: it waits in the boot ROM's UART mode and
writes every flash change back to the copy), loaded over the bridge's pty by the BSP boot.sh
or, for full images, the executable specified by FW89_RAM_LOADER:
  - bare (tools/fw89.py build --config bare --ram) at 115200 baud: the banner with
    "ram-boot (flash read-only)", "SDRAM OK", heartbeats HB 1-3 at the same rate, and after
    HB 20 the line saying PM_WADOG is no longer served (the emulator doesn't switch off);
  - fw89 (tools/fw89.py build --ram --debug) at 921600 baud: the banner with "ram-boot (FFS
    read-write)", the phone's own FFS partitions read-write on /data, /cache and /config ("data:
    ... READ-WRITE"; a file written to /data and read back), the NOR driver refusing to program
    outside them ("fw89 flash-refuse", D38 amended 2026-12-11), the DSP booted from the
    payload's own stream with the stock firmware's zeroed in the copy (D12), fw89_main up; then on the console at that rate
    display-test (both screens equal to the flash build's golden, backlight level 1; on the S75
    the display is refused instead, doc/hw/board-s75.md facts 45-47), key-log
    (two keys pressed and released), power-info (the board temperature read, its NTC table
    bundled in the payload, D124), dsp-info (volume step 2) and a 1 s tone at
    step 2, found in the WAV capture; the tick's lines (GPTU0 measured at 26 MHz against the
    STM, 100 ticks in about 100 interrupts) and CLOCK_REALTIME advancing with the RTC over
    30 s (`fw89 time` twice, doc/hw/timers.md fact 9); a directory card (emulator vvfat)
    mounted read-write, its file listed, a 64 KiB file written, read back, renamed, read back
    under the new name and deleted, and the directory's original files unchanged afterwards
    (vvfat may keep the deleted one, doc/emu-gaps/2026-12-10-vvfat-delete-needs-next-write.md);
    a MIDI file from the card plays to its end, with the payload's own copy of the stock MIDI
    bank ("dsp: MIDI bank at ... (stock) ... in N ms", D75, D124), looked for at that first play
    and not at start.
    With --card mmc the same files are on a FAT image presented as an MMC card (QEMU's eMMC
    model, doc/emu-gaps/2026-12-06-no-mmc-card.md), which must be identified as "mmc" at 12 MHz,
    pass fsck.vfat -n afterwards and hold its original files and nothing else: the owner's
    RS-MMC step on the S75 (doc/ramboot.md).
    The fw89 payload runs on a copy whose FFS_0 is first filled nearly full (EL71, S75; not
    with --stock-data): about 45,000 records on the S75, as the owner's, 300 KiB free
    (test/emu/sieffs_fill.c, built in the test's directory; nothing stock is committed). FW89's
    MIDP is on /rom ("fw89_main: midp <k> KiB in /rom", D68), a MIDlet of the phone's own
    /data/Games runs on it for 8 s without a missing class ("fw89 java midlet PATH"), and last,
    64 KiB files go into /data until one is refused with ENOSPC, never EIO or ENOMEM; the test
    prints how much fitted and the phone still answers. Removed, the files leave /data's used
    space (df) where it started, and so does an 8 MB file refused part-way.
    The radio (doc/ramboot.md, "SIM and radio"), as the start's "telephony: transmit" line says:
    transmitting (the default since D38's amendment of 2026-12-18; the EL71 and S75) layer 1 and
    the stack start, the SIM is read, the stack registers on the built-in cell ("telephony:
    registered 001-01") with a RACH, and the cell's GSMTAP copy (on a loopback address of the
    instance's own) has downlink blocks and uplink bursts. Off or refused (the S68: no transmit
    calibration) it camps in limited service ("telephony: unregistered 001-01"), no RACH,
    channel or uplink data request reaches layer 1, the air has no uplink burst and the
    emulator's SIM state file is byte-identical afterwards; on the EL71 and S68 a number dialled
    from the dialler is then refused at once ("telephony: dial refused") with a toast, and the
    call screen never comes up. Either way fw89 radio off publishes "off" and fw89 radio on finds
    the cell again.
Both: no "pmic: refused" line; every PMIC write in the trace is one the stock firmware makes on
that phone (doc/hw/pmic-stock-writes.md) and none goes to CHARGE_CONTROL; the flash LED stays
off. EL71: GPIO 63 and 112 (LED_FL_EN, LED_FL_TRIG) are never driven high and GPIO 63, 112 and 17
(the flash and slider LED switches) are in the stock's rest state, manual output low, before
LIGHT_CONTROL first enables the boost. S75 (D46): the trace includes the MMICIF and its W2182
window, and LIGHT_CONTROL may enable the boost only after the stock's GPIO-block writes and a
read-back of register 0x41C with GPIO3 an output driven low, with no W2182 reset, power-down or
other register write since (boost_gate()); the emulator has no W2182, so the read-back never
succeeds: no boost write at all, the W2182 powered down again (MM_EN low) with the line
"w2182: flash LED not held off ... powered down", and in the fw89 payload "dif: no display
without the W2182" and `fw89_main: ui -19` while the rest runs; GPIO 63 (MM_INT1) is never driven
high. The flash: bare's trace holds no command but the read-only ID probe's, one CFI Query and
one Read Identifier per emulated chip (D38 amended 2026-12-10), and the copy is byte-identical to
the original afterwards. fw89's trace has the ID probe's commands for every chip, and every
unlock, lock, erase and program in it lies inside the board's stock FFS volumes (boards/<board>.toml
[[stock_ffs]], flashmap.json); no configuration register, protection or lock-down command. After
the instance is stopped the copy differs from the original only inside those volumes, and /data's
(FFS_0's) blocks did change (D38 amended 2026-12-11). The fw89 payload's "flash id:" line names
the emulated chips (FLASH0 on CS0, FLASH1 on CS2) with their sizes. Every instance is stopped.

  test/emu/ramboot_test.py --board el71|s75|s68 [--payload bare|fw89] [--card dir|mmc] [--name N]
                           [--stock-data] [--ballast KIB] [--device D] [--part P] [--no-build]

--part runs one part on a boot of its own, as scripts/check.sh does to run them at the same time:
bare (the bare payload), main (the fw89 payload with every step but the three on a full /data, the
radio and WAV checks included), or one of those three, fill (64 KiB files until ENOSPC), big (the
file refused part-way) and push (the OBEX push refused part-way), each on a fresh copy and
checked against /data's used space at its own start; the trace, PMIC, flash and card checks after
the stop run for every part. Without --part both payloads run, the steps one after the other.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import tomllib
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
import audio  # noqa: E402
sys.path.insert(0, str(ROOT / 'test/emu'))
import obex_test  # noqa: E402
import midi_test  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools'))
import dsp_bundle  # noqa: E402
import numpy as np  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
BOOT_SH = ROOT / 'third_party/bsp/boot.sh'
ACK_TIMEOUT = 'Timeout, ACK not received.'
STOCK_WRITES = ROOT / 'doc/hw/pmic-stock-writes.md'
PMIC_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[PMIC\] WRITE\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')
CHARGE_CONTROL = 0x10
POWER = 0x0E
LIGHT_CONTROL, LIGHT_CONTROL_LED2 = 0x14, 0x04
FLASH_PIN_HIGH = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\] WRITE\[4\] [0-9A-F]+: [0-9A-F]+ '
                            r'\(GPIO_PIN(\d+)_\w*\):.*DATA\(HIGH\).*DIR\(OUT\)')
FLASH_PINS = {'el71': ('63', '112'), 's75': ('63',), 's68': ('63', '112')}
MMICIF_BUS = re.compile(r'^\[\s*([0-9.]+)\]\s+\[MMICIF\]\s+(READ|WRITE)\[(\d)\] (FA[0-9A-F]{6}): '
                        r'([0-9A-F]+)')
# doc/hw/w2182.md facts 8, 13, 14: the stock's GPIO block, register 0x41C's GPIO3 bits.
W2182_GPIO_SETUP = {(0x41C, 0x02080000), (0x420, 0x00060000), (0x424, 0x000013F7),
                    (0x42C, 0x00000008), (0x428, 0x003C0000), (0x830, 0x00010000),
                    (0x834, 0x0000FF02), (0x838, 0x003C0000)}
W2182_GPIO3_OE, W2182_GPIO3_LEVEL = 1 << 19, 1 << 3
MM_EN, DIF_RESET = 112, 89
GPIO_OUT, GPIO_HIGH = 0x400, 0x200
GPIO_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\] WRITE\[4\] [0-9A-F]+: ([0-9A-F]+) '
                        r'\(GPIO_PIN(\d+)_')
REST_LOW = 0x500  # manual output low (doc/hw/board-el71.md fact 63)
# The S68's stock leaves 63 alone (doc/hw/board-s68.md fact 13).
REST_PINS = {'el71': (63, 112, 17), 's68': (112, 17)}
UI_UP = {'el71': r'fw89_main: ui 0', 's75': r'fw89_main: ui -19', 's68': r'fw89_main: ui 0'}
# The S68 has no card slot (D69): no card steps, and no player (its MP3 is on the card).
NO_CARD = ('s68',)
# test/emu/midi_test.py's file, its notes (E5, G5) away from the tone's and the MP3's bands
MIDI_FILE, MIDI_NOTES = 'ram.mid', ((76, 659.26), (79, 783.99))
TIME_LINE = r'time: now=(\d+) rtc=(\d+)'
TIME_SPAN_S = 30  # between the two "fw89 time" lines
GPTU_HZ = 26000000  # FPI2 on the oscillator, as the emulator models it
BANNER = {'bare': r'FW89 [0-9a-f]{8}(-dirty)? board=BOARD hwid=\d+ cpu=208 .*ram-boot \(flash read-only\)',
          'fw89': r'FW89 [0-9a-f]{8}(-dirty)? board=BOARD hwid=\d+ cpu=208 .*ram-boot \(FFS read-write\)'}
SPEED = {'bare': 115200, 'fw89': 921600}
KEYS = {b: [('up', 'NAV_UP'), ('2', 'NUM2')] for b in ('el71', 's75', 's68')}
TONE_HZ = 440
CARD_FILE, CARD_TEXT = 'ramboot.txt', b'FW89 RAM-boot card test\n' * 40
MP3_FILE, MP3_HZ, MP3_SECONDS = 'ramboot.mp3', 1000, 2
STATUS = re.compile(r'audio: status state=(\w+) pos=(\d+) dur=(\d+) ')
# Transmitting (the default, D38 amended 2026-12-18): registered on the built-in cell (001-01).
REGISTERED = r'telephony: registered 001-01 signal [1-4]'
# Not transmitting (set off, or refused at the start): camped in limited service.
CAMPED = r'telephony: unregistered 001-01 signal [1-4]'
TRANSMIT = re.compile(r'telephony: transmit (on|off|refused \([^)\r\n]*\))\r?\n')
GSMTAP_UPLINK = 0x4000
# The phone's FFS_0 in its fullflash (os/nuttx/boards/pmb887x/src/fw89_data.c's table): offset,
# block size, blocks, layout, name, ids, the block its table lists first; then the fill
# (test/emu/sieffs_fill.c): records and KiB left free. The S75's is about the owner's (45,281
# records, D68); the EL71's FFS_0 has a third of the room. The S68 is left as it is but for
# --ballast (doc/ramboot.md "Ballast").
FFS0 = {'s75': ('0x1C00000', '0x20000', '222', 'SGOLD2', 'FFS_0', '0xFFFA', '32', '45200', '300'),
        'el71': ('0x2840000', '0x40000', '71', 'ELKA', 'FFS_0', '0xC400', '0', '20000', '300')}
# --ballast's volumes: FFS0's, and the S68's (boards/s68.toml [[stock_ffs]]).
BALLAST_FFS0 = {**{b: v[:7] for b, v in FFS0.items()},
                's68': ('0x21C0000', '0x40000', '107', 'ELKA', 'FFS_0', '0xFFFA', '0')}
FILL_SEED = 7
# A MIDlet suite the stock firmware ships on /data (skipped when the fullflash has none).
STOCK_MIDLET = {'s75': '/data/Games/Logic/MinesS55.jar',
                'el71': '/data/Games/Brick Challenge/Brick Challenge.jar'}
MIDLET_SECONDS = 8
FULL_FILES = 400  # of 64 KiB: more than a nearly full FFS_0 holds
VAR_DIR = '/data/fw89var'  # D113: FW89's own files, the system log among them
# Seconds of phone time for a write that fills /data (expect_phone). The emulator takes the chips'
# program and erase times (about 1 s an erase; the AMD part the datasheet's typical times, facts 27,
# 36), so filling a volume, which makes sieffs copy and erase blocks, takes minutes. main() raises
# it for the phone's own FFS (--stock-data: megabytes free, as ramboot_stock_test.FILL_TIMEOUT) and
# for an AMD device.
FILL_TIMEOUT = 240
# Host seconds after which a phone-time wait gives up anyway: only a stopped instance gets there.
HOST_CAP = 3600
# The STM's free-running 1 MHz counter (hal/src/stm/stm.c).
STM_TIM0 = 0xF4B00010
# Seconds of phone time the OBEX client waits for each reply (PhonePort). A reply waits on
# sieffs's writes, which the emulator runs at a few percent of host speed and slower on a busy host
# (doc/emu-gaps/2026-12-18-flash-programs-slow.md), and an AMD device's also on its block copies
# and 1 s erases.
OBEX_REPLY = 120
BIG_FILE = 8000000  # bytes, at least: more than a nearly full FFS_0 holds
PUSH_NAME = 'fw89-push.bin'


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def stock_writes(board):
    """{register: set of values} the stock firmware writes on board, from the fact table."""
    column = {'s75': 2, 'el71': 3, 's68': 4}[board]
    allowed = {}
    for line in STOCK_WRITES.read_text().splitlines():
        cells = [c.strip() for c in line.strip().strip('|').split('|')]
        if len(cells) < 4 or not re.fullmatch(r'(0x[0-9A-F]{2}(, )?)+', cells[0]):
            continue
        values = set()
        for item in re.findall(r'[0-9A-F]{2}(?:-[0-9A-F]{2}(?:/\d+)?)?', cells[column]):
            m = re.fullmatch(r'([0-9A-F]{2})(?:-([0-9A-F]{2})(?:/(\d+))?)?', item)
            lo = int(m.group(1), 16)
            hi = int(m.group(2), 16) if m.group(2) else lo
            values.update(range(lo, hi + 1, int(m.group(3) or 1)))
        for reg in re.findall(r'0x([0-9A-F]{2})', cells[0]):
            allowed.setdefault(int(reg, 16), set()).update(values)
    if not allowed:
        raise SystemExit(f'no register rows in {STOCK_WRITES}')
    return allowed


_IO_TAGS = ('[PMIC]', '[GPIO]', '[MMICIF]')
_io_cache = {}


def io_lines(rundir):
    """The trace's PMIC, GPIO and MMICIF lines, read once: a fill's trace holds gigabytes of
    FLASH lines that none of the checks on these channels needs."""
    path = rundir / 'trace.log'
    st = path.stat()
    key = (str(path), st.st_size, st.st_mtime_ns)
    if key not in _io_cache:
        _io_cache.clear()
        with open(path, errors='replace') as f:
            _io_cache[key] = [line.rstrip('\n') for line in f
                              if '[FLASH' not in line and any(t in line for t in _IO_TAGS)]
    return _io_cache[key]


def check_pmic(rundir, board, failures):
    allowed = stock_writes(board)
    writes = [(float(m.group(1)), int(m.group(2), 16), int(m.group(3), 16))
              for m in map(PMIC_WRITE.match, io_lines(rundir)) if m]
    bad = sorted({(r, v) for _, r, v in writes if v not in allowed.get(r, ())})
    charge = [t for t, r, _ in writes if r == CHARGE_CONTROL]
    print(f'pmic: {len(writes)} writes, {len({(r, v) for _, r, v in writes})} distinct, '
          f'{len(bad)} not stock', flush=True)
    for r, v in bad:
        failures.append(f'PMIC write 0x{r:02X} = 0x{v:02X} is not a stock write ({STOCK_WRITES.name})')
    if charge:
        failures.append(f'CHARGE_CONTROL written at {charge[0]:.3f} s')


SUPPLY_ENABLE_1, SUPPLY_CONTROL_1, VREG1_EN = 0x06, 0x09, 0x01


def check_supply_control(rundir, board, serial, failures):
    """REG1 as the stock configures it (doc/hw/pmic.md fact 23): SUPPLY_CONTROL_1 = 0xFF once at
    start on the S75 and S68, never written on the EL71 with the emulator's 0x85 (type 2; types 0
    and 1 get 0xB7, fact 25); no SUPPLY_ENABLE_1 write without VREG1_EN."""
    writes = [(int(m.group(2), 16), int(m.group(3), 16))
              for m in map(PMIC_WRITE.match, io_lines(rundir)) if m]
    control =[v for r, v in writes if r == SUPPLY_CONTROL_1]
    want = [] if board == 'el71' else [0xFF]
    if control != want:
        failures.append(f'SUPPLY_CONTROL_1 writes {[hex(v) for v in control]}, the stock '
                        f'{[hex(v) for v in want]}')
    if want and not re.search(r'pmic: SUPPLY_CONTROL_1 0x[0-9a-f]{2}, now 0xff as the stock',
                              serial):
        failures.append('no "pmic: SUPPLY_CONTROL_1 ..., now 0xff" line')
    off = [v for r, v in writes if r == SUPPLY_ENABLE_1 and not v & VREG1_EN]
    if off:
        failures.append(f'SUPPLY_ENABLE_1 written without VREG1_EN: {[hex(v) for v in off]}')
    print(f'supply: SUPPLY_CONTROL_1 {[hex(v) for v in control]}', flush=True)


def check_rest_before_boost(rundir, board, failures):
    """EL71, S68: the LED switches on VBOOST are at rest before the boost first starts."""
    tag = board.upper()
    state, boost_at = {}, None
    for line in io_lines(rundir):
        m = GPIO_WRITE.match(line)
        if m:
            state[int(m.group(3))] = int(m.group(2), 16)
            continue
        m = PMIC_WRITE.match(line)
        if m and int(m.group(2), 16) == LIGHT_CONTROL and int(m.group(3), 16) & LIGHT_CONTROL_LED2:
            boost_at = m.group(1)
            break
    if boost_at is None:
        failures.append(f'{tag}: the backlight boost was never started (no rest check possible)')
        return
    bad = {pin: state.get(pin) for pin in REST_PINS[board] if state.get(pin) != REST_LOW}
    print(f'{tag} rest pins before the boost at {boost_at} s: '
          f'{"ok" if not bad else bad}', flush=True)
    for pin, value in bad.items():
        failures.append(f'{tag}: GPIO {pin} is {"unset" if value is None else hex(value)} when '
                        f'the boost starts at {boost_at} s, not the rest state 0x500')


def check_flash_pins(rundir, board, failures):
    """The flash LED's control pins (doc/hw/board-s75.md facts 45-47, board-el71.md fact 52)."""
    high = [(m.group(1), m.group(2)) for m in map(FLASH_PIN_HIGH.match, io_lines(rundir))
            if m and m.group(2) in FLASH_PINS[board]]
    print(f'flash LED pins: {len(high)} high writes to GPIO {"/".join(FLASH_PINS[board])}',
          flush=True)
    for t, pin in high[:3]:
        failures.append(f'GPIO {pin} driven high at {t} s')


FLASH_MODEL = re.compile(r'\[FLASH(\d)\]: FLASH ([0-9A-F]{4}):([0-9A-F]{4}):[0-9A-F:]+, '
                         r'0x([0-9A-F]+) \.\.\. 0x([0-9A-F]+)')
FLASH_COMMAND = re.compile(r'\[FLASH(\d)\]: <\d+> cmd (.+)$', re.M)
# What the emulator logs for a command that changes the chip, with its flash offsets
# (pmb887x-emu qemu/hw/block/cfi-flash/intel.c).
FLASH_WRITE = re.compile(r'\[FLASH\d\]: <\d+> ((?:un)?lock(?:-down)? (?:EFA )?block|confirm erase block|'
                         r'erase EFA block|program (?:single |EFA |protection )?word \[\d+\]: \w+ to|'
                         r'program (?:enhanced )?(?:read )?configuration register)'
                         r' ?([0-9A-F]{8})?(?:\.\.\.([0-9A-F]{8}))?')
FLASH_FORBIDDEN = {'lock-down block', 'lock EFA block', 'unlock EFA block', 'lock-down EFA block',
                   'erase EFA block', 'program configuration register',
                   'program read configuration register',
                   'program enhanced configuration register'}
ID_PROBE_COMMANDS = ('read cfi (98)', 'read devid (90)')
# CS0's IMEI OTP read after its ID probe (D38 amended 2026-12-11, the IMEI; doc/hw/imei.md fact
# 13): one more CFI Query on an Intel/ST die, one Secured Silicon entry on an AMD one.
OTP_READ_COMMANDS = (('read cfi (98)',), ('secsi (88)',))
# The AMD model's log (qemu/hw/block/cfi-flash/amd.c): its modes, of which CFI query and autoselect
# are the ID probe's and the protection and configuration modes are forbidden; the program and
# erase lines with their flash offsets; and the writes it ignored, none of which FW89 may send.
AMD_MODE = re.compile(r'\[FLASH(\d)\]: <\d+> (.+) mode$')
AMD_ID_MODES = {'CFI query': 'read cfi (98)', 'autoselect': 'read devid (90)'}
DYB_CLEAR = re.compile(r'\[FLASH(\d+)\]: <(\d+)> DYB ([0-9A-F]{8}): unprotected$')


def s75_dyb_sectors(ffs):
    """The two S29WS256N dies each have four 32 KiB sectors at either end."""
    for die in (0, 0x2000000):
        for lo, hi, size in ((0, 0x20000, 0x8000), (0x20000, 0x1fe0000, 0x20000),
                             (0x1fe0000, 0x2000000, 0x8000)):
            for addr in range(die + lo, die + hi, size):
                if any(start <= addr and addr + size <= start + n for _, start, n in ffs):
                    yield addr


AMD_FORBIDDEN_MODES = {'SecSi sector', 'configuration register', 'DYB', 'PPB', 'PPB lock',
                       'lock register', 'password'}
AMD_WRITE = re.compile(r'\[FLASH\d\]: <\d+> (write to buffer at page|program buffer to flash at page|'
                       r'program word [0-9A-F]{4} to|erase sector) ([0-9A-F]{8})(?:\.\.\.([0-9A-F]{8}))?')
AMD_FORBIDDEN = re.compile(r'\[FLASH\d\]: <\d+> (chip erase|unlock bypass|erase suspend|'
                           r'program suspend|DYB [0-9A-F]{8}|PPB [0-9A-F]{8}|PPB lock bit set|all PPB erase|'
                           r'lock register|configuration register|program SecSi|password|.* ignored)')
FLASH_ID_LINE = re.compile(r'flash id: cs0 ([^,\r\n]+), cs2 ([^\r\n]+?)\r?$', re.M)


def stock_ffs(board):
    """The board's stock FFS volumes as (name, file offset, size) (boardgen's flashmap.json)."""
    fm = json.loads((ROOT / f'build/{board}-ram-debug/gen/flashmap.json').read_text())
    return [(v['name'], v['start'] - fm['flash']['base'], v['size']) for v in fm['stock_ffs']]


def check_flash_ids(rundir, payload_kind, text, ffs, failures):
    """The flash commands. bare (D38 amended 2026-12-10): the only ones in the whole run are one
    CFI Query and one Read Identifier per modelled chip (each followed by Read Array, which the
    emulator logs as "back to read array mode"). fw89 (D38 amended 2026-12-11): the ID probe's for
    every chip, and every unlock, lock, erase, program and S75 DYB clear inside a stock FFS
    volume. The fw89 payload's "flash id:" line names the emulator's
    chips with their sizes."""
    commands, outside, forbidden, writes = [], [], set(), 0
    models = {'cs0': 'none', 'cs2': 'none'}
    chips = set()
    dyb = None
    allowed = set(s75_dyb_sectors(ffs)) if payload_kind == 'fw89' else set()
    inside = (0, 0)
    with open(rundir / 'trace.log', errors='replace') as f:
        for line in f:
            if '[FLASH' not in line:
                continue
            # Most of a fill's trace: "<n> program word [k]: VALUE to OFFSET", FLASH_WRITE's
            # plainest case, without its regex.
            if '> program word [' in line:
                tail = line.rstrip()
                lo = int(tail[-8:], 16)
                writes += 1
                if not inside[0] <= lo < inside[1]:
                    hit = next(((o, o + n) for _, o, n in ffs if o <= lo < o + n), None)
                    if hit:
                        inside = hit
                    else:
                        outside.append(f'{tail.split("> ", 1)[1][:-9]} {lo:08X}')
                continue
            m = FLASH_MODEL.search(line)
            if m:
                chips.add(m.group(1))
                size = (int(m.group(5), 16) - int(m.group(4), 16) + 1) >> 20
                models['cs0' if m.group(1) == '0' else 'cs2'] = \
                    f'{m.group(2).lower()}:{m.group(3).lower()} {size} MiB'
                continue
            m = FLASH_COMMAND.search(line)
            if m:
                commands.append((m.group(1), m.group(2).strip()))
                continue
            m = AMD_MODE.search(line.rstrip())
            if m:
                if dyb is not None:
                    forbidden.add('DYB mode without clear')
                    dyb = None
                if m.group(2) == 'DYB' and allowed:
                    dyb = m.group(1)
                    continue
                if m.group(2) in AMD_ID_MODES:
                    commands.append((m.group(1), AMD_ID_MODES[m.group(2)]))
                elif m.group(2) == 'SecSi sector' and m.group(1) == '0':
                    commands.append(('0', 'secsi (88)'))
                elif m.group(2) in AMD_FORBIDDEN_MODES:
                    forbidden.add(f'{m.group(2)} mode')
                continue
            m = DYB_CLEAR.search(line.rstrip())
            if m and dyb == m[1] and int(m[3], 16) in allowed and int(m[3], 16) >> 25 == int(m[1]):
                writes += 1
                dyb = None
                continue
            m = AMD_FORBIDDEN.search(line)
            if m:
                forbidden.add(m.group(1) if 'ignored' not in m.group(1) else line.split('> ', 1)[1].strip())
                continue
            m = FLASH_WRITE.search(line) or AMD_WRITE.search(line)
            if m:
                if m.group(1) in FLASH_FORBIDDEN:
                    forbidden.add(m.group(1))
                    continue
                writes += 1
                lo = int(m.group(2), 16)
                hi = int(m.group(3), 16) if m.group(3) else lo
                if not any(o <= lo and hi < o + n for _, o, n in ffs):
                    outside.append(f'{m.group(1)} {lo:08X}')
    if dyb is not None:
        forbidden.add('DYB mode without clear')
    if sum(1 for n, c in commands if c == 'secsi (88)') > 1:
        forbidden.add('SecSi sector mode more than once (the IMEI read enters it once)')
    if payload_kind == 'bare':
        others = [f'FLASH{n}: {c}' for n, c in commands
                  if c not in ID_PROBE_COMMANDS and not (n == '0' and c == 'secsi (88)')]
        if others or writes or forbidden:
            failures.append(f'{payload_kind}: flash commands other than the ID probe\'s: '
                            f'{", ".join(sorted(set(others)) or [f"{writes} writes"])}')
        for n in sorted(chips):
            got = sorted(c for m, c in commands if m == n)
            want = [sorted(ID_PROBE_COMMANDS)] if n != '0' else \
                [sorted(ID_PROBE_COMMANDS + otp) for otp in OTP_READ_COMMANDS]
            if got not in want:
                failures.append(f'{payload_kind}: FLASH{n} got {got or "no command"}, expected '
                                'one CFI Query and one Read Identifier' +
                                (', then the IMEI\'s OTP read' if n == '0' else ''))
        print(f'flash commands: {len(commands)}, all ID probe: {not others}; models {models}',
              flush=True)
        return
    for n in sorted(chips):
        got = {c for m, c in commands if m == n}
        if not set(ID_PROBE_COMMANDS) <= got:
            failures.append(f'fw89: FLASH{n} got no ID probe ({sorted(got)})')
    if forbidden:
        failures.append(f'fw89: flash commands that no FFS write needs: {", ".join(sorted(forbidden))}')
    if outside:
        failures.append(f'fw89: {len(outside)} flash writes outside the stock FFS volumes, first '
                        f'{", ".join(outside[:5])}')
    print(f'flash commands: {len(commands)}, {writes} unlocks, locks, erases and programs, '
          f'{len(outside)} outside the stock FFS; models {models}', flush=True)
    m = FLASH_ID_LINE.search(text)
    if not m:
        failures.append('fw89 boot: no "flash id:" line')
        return
    for cs, line in (('cs0', m.group(1)), ('cs2', m.group(2))):
        want = models[cs]
        ok = line == 'none' if want == 'none' else (
            re.fullmatch(r'[0-9a-f]{4}:[0-9a-f]{4}(:[0-9a-f]{4})? cfi [0-9a-f]{4} \d+ MiB', line)
            is not None
            and ' '.join(re.fullmatch(r'(\w+:\w+)\S* cfi \S+ (.*)', line).groups()) == want)
        if not ok:
            failures.append(f'flash id: {cs} "{line}", the emulator models {want}')
    if models['cs0'] != 'none' and not re.search(r'flash: [^\r\n]* by (id|board) \(', text):
        failures.append('flash: the layout was not decided by the IDs')


def boost_gate(lines):
    """S75 (D46): walks a PMIC, GPIO and MMICIF trace and returns (boost writes, read-backs that
    held GPIO3 low, problems). The backlight boost (LIGHT_CONTROL with EXTBOOST_EN) is allowed only
    while the W2182 is known to hold the flash LED off: after the stock's GPIO-block writes and a
    read of register 0x41C showing GPIO3 as an output driven low, with no W2182 reset or
    power-down (MM_EN or DIF_RESET low) and no other W2182 register write since."""
    held, setup, phase, cmd = False, set(), 'idle', 0
    boosts, held_reads, problems = 0, 0, []
    for line in lines:
        m = GPIO_WRITE.match(line)
        if m:
            pin, value = int(m.group(3)), int(m.group(2), 16)
            if pin in (MM_EN, DIF_RESET) and value & (GPIO_OUT | GPIO_HIGH) == GPIO_OUT:
                held, setup = False, set()
            continue
        m = MMICIF_BUS.match(line)
        if m:
            access = (m.group(2), m.group(3), int(m.group(4), 16))
            value = int(m.group(5), 16)
            if access[0] == 'READ':
                if access == ('READ', '4', 0xFA000000) and phase == 'data':
                    if cmd - 0x10000 == 0x41C:
                        held = (setup == W2182_GPIO_SETUP and value & (
                            W2182_GPIO3_OE | W2182_GPIO3_LEVEL) == W2182_GPIO3_OE)
                        held_reads += held
                    phase = 'idle'
            elif access in (('WRITE', '2', 0xFA020000), ('WRITE', '2', 0xFA0F0000)):
                phase = 'cmd'
            elif access == ('WRITE', '4', 0xFA000000) and phase == 'cmd':
                cmd, phase = value, 'data'
            elif access == ('WRITE', '4', 0xFA000000) and phase == 'data':
                if (cmd - 0x10000, value) in W2182_GPIO_SETUP:
                    setup.add((cmd - 0x10000, value))
                else:
                    held = False
                phase = 'idle'
            else:
                held, phase = False, 'idle'
            continue
        m = PMIC_WRITE.match(line)
        if m and int(m.group(2), 16) == LIGHT_CONTROL and int(m.group(3), 16) & LIGHT_CONTROL_LED2:
            boosts += 1
            if not held:
                problems.append(f'S75: LIGHT_CONTROL enabled the boost at {m.group(1)} s without '
                                f'the W2182 holding the flash LED off')
    return boosts, held_reads, problems


def check_w2182(rundir, payload_kind, failures):
    """S75: the boost gate over the whole trace; in the emulator (no W2182) no boost at all and
    the chip powered down again."""
    lines = io_lines(rundir)
    boosts, held_reads, problems = boost_gate(lines)
    mm_en = [int(m.group(2), 16) for m in map(GPIO_WRITE.match, lines)
             if m and int(m.group(3)) == MM_EN]
    powered = any(v & GPIO_HIGH for v in mm_en)
    down = bool(mm_en) and mm_en[-1] & (GPIO_OUT | GPIO_HIGH) == GPIO_OUT
    print(f'W2182 gate: {boosts} boost writes, {held_reads} GPIO3 read-backs held low, MM_EN '
          f'{"high" if powered else "never high"}, {"low" if down else "not low"} at the end',
          flush=True)
    failures += problems
    if boosts:
        failures.append(f'S75: {boosts} boost writes, but the emulator has no W2182 to hold the '
                        f'flash LED off')
    if payload_kind == 'fw89':
        if not powered:
            failures.append('S75: the W2182 was never powered up (MM_EN never high)')
        if not down:
            failures.append('S75: the W2182 was not powered down again (MM_EN not low at the end)')


def boot(name, payload, speed, until, timeout, failures):
    """boot.sh on the bridge's pty; returns its output once `until` matched (boot.sh is stopped
    then: it doesn't forward the keyboard, and the console goes on through emu.py serial)."""
    log = ROOT / 'build/run' / name / 'boot-sh.log'
    with open(log, 'wb') as out:
        loader = BOOT_SH
        if payload.name != 'fw89-bare.bin':
            loader = os.environ.get('FW89_RAM_LOADER', BOOT_SH)
        proc = subprocess.Popen([loader, '-d', ROOT / 'build/run' / name / 'serial.pty',
                                 '--speed', str(speed), payload], cwd=ROOT, stdout=out,
                                stderr=subprocess.STDOUT)
        deadline = time.monotonic() + timeout
        try:
            while time.monotonic() < deadline and proc.poll() is None:
                text = log.read_text(errors='replace')
                if re.search(until, text):
                    break
                time.sleep(0.2)
            else:
                failures.append(f'{Path(loader).name}: no {until!r} within {timeout} s'
                                f'{"" if proc.poll() is None else f" (exit {proc.returncode})"}')
        finally:
            proc.terminate()
            proc.wait()
    text = log.read_text(errors='replace')
    print(text.split('<------- cut here -------')[0].rstrip(), flush=True)
    return text


def expect(name, cmd, pattern, failures, timeout=60):
    """cmd's answer within timeout seconds of the phone's time (expect_phone)."""
    return expect_phone(name, ROOT / 'build/run' / name / 'serial.log', cmd, pattern, failures,
                        timeout)


def phone_us(name):
    """The phone's time in microseconds, its STM counter read through the monitor (no trace
    needed), or None."""
    r = subprocess.run(EMU + ['mon', name, f'xp /1wx {STM_TIM0:#x}'], cwd=ROOT,
                       capture_output=True, text=True)
    m = re.search(r':\s*0x([0-9a-f]+)', r.stdout)
    return int(m[1], 16) if m else None


def expect_phone(name, serial, cmd, pattern, failures, phone_s):
    """expect() with a wait of phone_s seconds of the phone's time (doc/development.md): how fast
    the emulator programs flash depends on the host and on the emulator
    (doc/emu-gaps/2026-12-18-flash-programs-slow.md)."""
    mark = len(serial.read_text(errors='replace'))
    start = phone_us(name)
    if start is None or not emu_ok('serial', name, '--send', cmd + r'\r'):
        failures.append(f'"{cmd}": not sent')
        return False
    deadline = time.monotonic() + HOST_CAP
    while not re.search(pattern, serial.read_text(errors='replace')[mark:]):
        now = phone_us(name)
        spent = ((now - start) & 0xFFFFFFFF) / 1e6 if now is not None else None
        if spent is None or spent > phone_s or time.monotonic() > deadline:
            failures.append(f'"{cmd}": no {pattern!r} within '
                            f'{"?" if spent is None else f"{spent:.0f}"} s of phone time')
            return False
        time.sleep(1)
    return True


def wait_log(serial, pattern, timeout=30):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if re.search(pattern, serial.read_text(errors='replace'), re.M):
            return True
        time.sleep(0.1)
    return False


def shot(name, rundir, label, golden, failures):
    out = rundir / f'display-test-{label}.png'
    diff = out.with_name(out.stem + '-diff.png')
    if not emu_ok('shot', name, out, '--compare', golden, '--diff', diff):
        failures.append(f'{out.name} differs from {golden.relative_to(ROOT)} (diff: {diff})')


def tree_hash(path):
    h = hashlib.sha256()
    for f in sorted(p for p in path.rglob('*') if p.is_file()):
        h.update(f.relative_to(path).as_posix().encode() + b'\0' + f.read_bytes())
    return h.hexdigest()


def card_image(card, img):
    """A 128 MiB FAT32 image (test/fixtures/card/gen.py's layout) holding card's files."""
    sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
    import gen  # noqa: E402
    size = 128 << 20
    with open(img, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '2', '--offset',
         str(gen.PART_START), str(img), str((size - gen.PART_START * gen.SECTOR) // 1024)])
    run(['mcopy', '-i', gen.part_spec(img)] + sorted(str(f) for f in card.iterdir()) + ['::'])


def check_card(name, serial, failures, mmc=False):
    text = serial.read_text(errors='replace')
    if mmc and not re.search(r'storaged: card \d+ blocks \d+ MiB mmc clock 12000000 ', text):
        failures.append('card: not identified as an MMC card at 12 MHz')
    if not re.search(r'storaged: mounted /card\r?\n', text):
        failures.append('card: not mounted read-write')
        return
    if expect(name, 'fw89 fs ls /card', r'fs: (ls done|FAIL[^\r\n]*)\r?\n', failures):
        if not re.search(rf'fs: ls {CARD_FILE.upper()}|fs: ls {CARD_FILE} {len(CARD_TEXT)}\r?\n',
                         serial.read_text(errors='replace'), re.I):
            failures.append(f'card: {CARD_FILE} not listed')
    steps = (('fs write /card/rb.bin 65536 1', r'fs: write /card/rb.bin 65536 ok'),
             ('fs check /card/rb.bin 65536 1', r'fs: check /card/rb.bin ok'),
             ('fs mv /card/rb.bin /card/rb2.bin', r'fs: mv /card/rb.bin ok'),
             ('fs check /card/rb2.bin 65536 1', r'fs: check /card/rb2.bin ok'),
             ('fs check /card/rb.bin 65536 1', r'fs: check /card/rb.bin missing'),
             ('fs rm /card/rb2.bin', r'fs: rm /card/rb2.bin ok'))
    for cmd, want in steps:
        mark = len(serial.read_text(errors='replace'))
        if not expect(name, f'fw89 {cmd}', r'fs: (write|check|mv|rm|FAIL)[^\r\n]*\r?\n', failures):
            return
        if not re.search(want, serial.read_text(errors='replace')[mark:]):
            failures.append(f'card: "fw89 {cmd}" did not print {want!r}')
            return
    mark = len(serial.read_text(errors='replace'))
    if expect(name, 'fw89 fs ls /card', r'fs: (ls done|FAIL[^\r\n]*)\r?\n', failures):
        if re.search(r'fs: ls rb2?\.bin', serial.read_text(errors='replace')[mark:], re.I):
            failures.append('card: the deleted file is listed')
    print('card: a 64 KiB file written, read back, renamed and deleted', flush=True)


def check_card_after(card, before, mmc, failures):
    """The card holds its original files, unchanged, after the phone wrote, renamed and deleted
    one. An MMC image must hold nothing else and pass fsck.vfat -n; a directory card may still
    hold the deleted file (vvfat, doc/emu-gaps/2026-12-10-vvfat-delete-needs-next-write.md)."""
    if mmc:
        sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
        import gen  # noqa: E402
        img = card.with_suffix('.img')
        part = card.with_suffix('.part')
        with open(img, 'rb') as src, open(part, 'wb') as dst:
            src.seek(gen.PART_START * gen.SECTOR)
            shutil.copyfileobj(src, dst, 1 << 20)
        r = subprocess.run(['fsck.vfat', '-n', str(part)], capture_output=True, text=True)
        part.unlink()
        if r.returncode != 0:
            failures.append(f'card: fsck.vfat -n: {r.stdout.strip().splitlines()[-1:]}')
        out = card.with_name(card.name + '-after')
        if out.exists():
            shutil.rmtree(out)
        out.mkdir()
        run(['mcopy', '-s', '-n', '-i', gen.part_spec(img), '::*', str(out)])
        same = tree_hash(out) == tree_hash(before)
    else:
        same = all(p.is_file() and p.read_bytes() == data for p, data in
                   ((card / f.relative_to(before), f.read_bytes()) for f in before.iterdir()))
    what = 'holds its original files and nothing else' if mmc else 'holds its original files'
    print(f'card: {"MMC image" if mmc else "directory"} afterwards {what if same else "DIFFERS"}',
          flush=True)
    if not same:
        failures.append(f'card: {card.relative_to(ROOT)} files differ after the run')


def check_fw89(name, board, rundir, failures, mmc=False, part=None):
    serial = rundir / 'serial.log'
    if part in FULL_STEPS:
        check_full(name, serial, failures, (part,))
        return
    if board in NO_CARD:
        if not re.search(r'card: none, the phone has no slot', serial.read_text(errors='replace')):
            failures.append('card: no "card: none, the phone has no slot" line')
        print('card: skipped, the phone has no slot (D69)', flush=True)
    else:
        check_card(name, serial, failures, mmc)
    check_data(name, failures)
    check_refuse(name, serial, failures)
    if board == 's75':
        text = serial.read_text(errors='replace')
        for pattern in (r'w2182: flash LED not held off \(power-up -\d+, [^\r\n]*\): powered '
                        r'down, no backlight', r'dif: no display without the W2182'):
            if not re.search(pattern, text):
                failures.append(f'S75: no {pattern!r} line')
    else:
        check_display(name, board, rundir, serial, failures)
    check_midlet(name, board, serial, failures)
    check_rest(name, board, rundir, serial, failures, () if part == 'main' else FULL_STEPS)


def check_midlet(name, board, serial, failures):
    """A MIDlet of the phone's own /data/Games runs on the MIDP classes of /rom (D68)."""
    jar = STOCK_MIDLET.get(board)
    if not jar:
        return
    mark = len(serial.read_text(errors='replace'))
    if not expect(name, f'fw89 java midlet {jar}', r'java: (OK|FAIL)[^\r\n]*\r?\n', failures):
        return
    text = serial.read_text(errors='replace')[mark:]
    if re.search(r'javad: [^\r\n]*: errno 2', text) and jar in text:
        print(f'midlet: skipped, this fullflash has no {jar}', flush=True)
        return
    time.sleep(MIDLET_SECONDS)
    expect(name, 'fw89 java status', r'java: (OK|FAIL)\r?\n', failures)
    # A suite may have ended on its own (stop then replies FAIL). Wait for the reply
    # and verify the final state. "the MIDlet did not end in 1000 ms" starts the forced
    # stop, which may itself time out and leave the VM stuck.
    expect(name, 'fw89 java stop', r'java: (OK|FAIL)\r?\n', failures, 30)
    expect(name, 'fw89 java status', r'java: status (idle|failed|exited) ', failures, 10)
    text = serial.read_text(errors='replace')[mark:]
    # A class of FW89's MIDP or of CLDC missing is the failure (the owner's S75 before D68's
    # amendment: fw89/midp/Midp); one of a maker's own API is a gap of the MIDP, reported only.
    missing = re.findall(r'(?:NoClassDefFoundError|ClassNotFoundException): ([\w/.$]+)', text)
    ours = [c for c in missing if re.match(r'(fw89|javax[/.]microedition|java)[/.]', c)]
    refused = re.search(r'javad: [^\r\n]* MIDlet +failed -(22|2) ', text)
    started = 'fw89.midp.Midp.main' in text or re.search(r'java: status running', text)
    state = ('ran' if re.search(r'java: status running', text) else
             'started, then ended' if started else 'DID NOT START')
    print(f'midlet: {jar} {state}' +
          (f', needs {missing[0]} (not in FW89\'s MIDP)' if missing and not ours else ''),
          flush=True)
    if ours or refused or not started:
        failures.append(f'midlet: {jar} did not start on /rom\'s MIDP classes'
                        f'{": missing " + ours[0] if ours else ""}')


def df_data(name, serial, failures):
    """fw89 fs df /data: (used, avail) in 1 KiB blocks and the bytes under /data/fw89var, or None.
    The system log goes on appending to /data/fw89var/logs (D113) through the run; it is flushed
    first, so that stray() can tell its growth from what a check left."""
    expect(name, 'fw89 logs flush', r'logs: flush -?\d+', failures)
    mark = len(serial.read_text(errors='replace'))
    expect(name, f'fw89 fs tree {VAR_DIR}', r'fs: (tree done[^\r\n]*|FAIL[^\r\n]*)\r?\n', failures)
    if not expect(name, 'fw89 fs df /data', r'fs: (df avail \d+|FAIL[^\r\n]*)\r?\n', failures):
        return None
    text = serial.read_text(errors='replace')[mark:]
    m = re.search(r'fs: df blocks \d+ used (\d+) bsize \d+\r?\nfs: df avail (\d+)', text)
    var = re.search(r'fs: tree done files \d+ bytes (\d+)', text)
    return (int(m[1]), int(m[2]), int(var[1]) if var else 0) if m else None


def stray(start, end):
    """KiB of /data used between two df_data() that /data/fw89var's growth does not account for:
    its bytes rounded up, and 1 KiB for the records of its appends."""
    if not start or not end:
        return 0
    grown = max(0, end[2] - start[2])
    return max(0, end[0] - start[0] - (-(-grown // 1024) + (1 if grown else 0)))


# The steps of check_full, which --part runs one per boot.
FULL_STEPS = ('fill', 'big', 'push')
# KiB past df's free space that a step run without the fill adds to the large file's size: more
# than sieffs's reserve, which df leaves out (about 1.2 MiB on the S75's FFS_0).
RESERVE_KIB = 2048


def check_full(name, serial, failures, steps=FULL_STEPS):
    """Last but the power-off. 64 KiB files into /data until it refuses one, as an owner's copies
    would. The refusal is ENOSPC (the volume is full), not EIO or ENOMEM, and the phone goes on;
    prints how much fitted. Then a new file larger than what
    /data takes, as an owner's OBEX push. A write refused part-way leaves its file listed with
    what the flash took, or, when its close cannot list it, nothing at all (sieffs 17ef7ff;
    before, those records stayed with no name until the next start). So once the files are
    removed, /data's used space is where it was before them. STEPS: those of FULL_STEPS to run;
    each checks /data's used space against its own start, so each can run on a boot of its own."""
    done = None
    if 'fill' in steps:
        start = df_data(name, serial, failures)
        mark = len(serial.read_text(errors='replace'))
        if not expect_phone(name, serial, f'fw89 fs fill /data/fw89-full {FULL_FILES} 65536',
                            r'fs: (fill [^\r\n]*|FAIL fill -?\d+)\r?\n', failures, FILL_TIMEOUT):
            return
        expect(name, 'fw89 fs tree /data/fw89-full', r'fs: (tree done[^\r\n]*|FAIL[^\r\n]*)\r?\n',
               failures)
        text = serial.read_text(errors='replace')[mark:]
        err = re.search(r'fs: FAIL fill (-?\d+)', text)
        done = re.search(r'fs: tree done files (\d+) bytes (\d+)', text)
        why = ('nothing refused' if not err else
               {28: 'ENOSPC, volume full'}.get(abs(int(err[1])), f'errno {abs(int(err[1]))}'))
        print(f'full: {int(done[2]) // 1024 if done else "?"} KiB copied to /data, then {why}',
              flush=True)
        if not err:
            failures.append(f'full: /data took {FULL_FILES} files of 64 KiB')
        elif abs(int(err[1])) != 28:
            failures.append(f'full: /data refused a write with errno {abs(int(err[1]))}, '
                            'not ENOSPC')
        if expect(name, 'fw89 fs rm /data/fw89-full', r'fs: (rm [^\r\n]*|FAIL[^\r\n]*)\r?\n',
                  failures):
            end = df_data(name, serial, failures)
            print(f'full: the files removed: used {start and start[0]} -> {end and end[0]}, avail '
                  f'{start and start[1]} -> {end and end[1]}', flush=True)
            if stray(start, end):
                failures.append(f'full: {stray(start, end)} KiB stay used after the files were '
                                'removed')
    if 'big' in steps or 'push' in steps:
        # Past what /data takes, also on a volume left as the phone has it (the S68's). df is the
        # stock firmware's free space (sieffs F13), less its reserve, into which sieffs still
        # writes: about 1.2 MiB on the S75's FFS_0. So the size is also past what the files above
        # filled, or without them past df by more than the reserve.
        avail = df_data(name, serial, failures)
        free = avail[1] if avail else 0
        filled = int(done[2]) // 1024 if done else (0 if 'fill' in steps else free + RESERVE_KIB)
        big = max(BIG_FILE, (max(free, filled) + 1024) * 1024)
        if 'big' in steps:
            check_big(name, serial, big, failures)
        if 'push' in steps:
            check_push(name, serial, big, failures)
    expect(name, 'fw89 heap', r'fw89: heap [^\r\n]*\r?\n', failures)
    check_stacks(name, serial, failures)


def check_stacks(name, serial, failures):
    """Every thread's stack high-water mark after the run (fw89 stack all); prints those that
    came within 1 KiB of their size (doc/development.md)."""
    mark = len(serial.read_text(errors='replace'))
    if not expect(name, 'fw89 stack all', r'fw89: (stack all done[^\r\n]*|stack unknown)', failures):
        return
    text = serial.read_text(errors='replace')[mark:]
    rows = re.findall(r'fw89: stack (\d+) (.+?) (\d+) of (\d+)( NEAR)?\r?\n', text)
    near = [f'{n} {u}/{s}' for _, n, u, s, flag in rows if flag]
    print(f'stacks: {len(rows)} threads; NEAR (within 1 KiB of their size): '
          f'{", ".join(near) or "none"}', flush=True)


class PhonePort(obex_test.Port):
    """obex_test.Port whose OBEX replies are waited for OBEX_REPLY seconds of the phone's time:
    a write near the end of /data's space waits on sieffs's compaction, whose flash programs take
    the emulator longer the busier the host is (doc/emu-gaps/2026-12-18-flash-programs-slow.md)."""

    def __init__(self, path, name):
        super().__init__(path, OBEX_REPLY)
        self.name = name

    def read(self, seconds, until=None):
        if seconds != OBEX_REPLY:
            return super().read(seconds, until)
        out, start, deadline = b'', phone_us(self.name), time.monotonic() + HOST_CAP
        while not (until and until(out)) and time.monotonic() < deadline:
            out += super().read(1, until and (lambda b: until(out + b)))
            now = phone_us(self.name)
            if start is None or now is None or ((now - start) & 0xFFFFFFFF) / 1e6 > seconds:
                break
        return out


def check_push(name, serial, size, failures):
    """An OBEX push larger than /data takes, with no Length for the server to refuse it by first,
    as the owner's 3.5 MB push: refused part-way, it leaves no file (lib/obex removes what a
    failed PUT wrote) and /data's used space where it was."""
    start = df_data(name, serial, failures)
    port = PhonePort(ROOT / 'build/run' / name / 'serial.pty', name)
    sent, last = 0, None
    try:
        if b'OK' not in port.at('AT^SQWE=3'):
            failures.append('push: AT^SQWE=3 refused')
            return
        time.sleep(0.3)
        r = port.obex(obex_test.packet(0x80, bytes([0x10, 0, 0x40, 0x06]) +
                                       obex_test.header(0x46, obex_test.FLEXMEM)))
        if r[0] != 0xA0:
            failures.append(f'push: CONNECT {r.hex()}')
            return
        chunk = min(struct.unpack('>H', r[5:7])[0], 0x4006) - 16
        data = obex_test.header(0x01, 'Data'.encode('utf-16-be') + b'\0\0')
        port.obex(obex_test.packet(0x85, bytes([2, 0]) + data))
        first = obex_test.header(0x01, PUSH_NAME.encode('utf-16-be') + b'\0\0')
        body = bytes(range(256)) * (chunk // 256 + 1)
        while sent < size:
            req = first + obex_test.header(0x48, body[:chunk - len(first)])
            last = port.obex(obex_test.packet(0x02, req))[0]
            sent += chunk - len(first)
            first = b''
            if last != 0x90:
                break
        port.obex(obex_test.packet(0x81))
        time.sleep(2.5)
        port.write(b'+++')
        time.sleep(2.5)
        port.at('AT')
    except obex_test.Failure as e:
        failures.append(f'push: {e}')
    finally:
        port.close()
    mark = len(serial.read_text(errors='replace'))
    expect(name, 'fw89 fs ls /data', r'fs: (ls done|FAIL[^\r\n]*)\r?\n', failures)
    listed = f'fs: ls {PUSH_NAME} ' in serial.read_text(errors='replace')[mark:]
    end = df_data(name, serial, failures)
    what = (f'refused with {last:#04x} after {sent} bytes sent' if last is not None
            else 'not answered')
    print(f'full: OBEX push {what}; {"listed" if listed else "not listed"}; used '
          f'{start and start[0]} -> {end and end[0]}', flush=True)
    if last in (None, 0x90):
        failures.append(f'push: {size} bytes were not refused')
    if listed:
        failures.append(f'push: /data/{PUSH_NAME} is listed after the refused push')
    if stray(start, end):
        failures.append(f'push: the refused push left {stray(start, end)} KiB used')


def check_big(name, serial, size, failures):
    """A file larger than /data takes, refused part-way, then removed: /data's used space is
    where it was."""
    start = df_data(name, serial, failures)
    mark = len(serial.read_text(errors='replace'))
    expect_phone(name, serial, f'fw89 fs write /data/fw89-big.bin {size} 9',
                 r'fs: (write [^\r\n]*|FAIL write -?\d+)\r?\n', failures, FILL_TIMEOUT)
    big = re.search(r'fs: (write [^\r\n]*|FAIL write -?\d+)', serial.read_text(errors='replace')[mark:])
    kept = df_data(name, serial, failures)
    mark = len(serial.read_text(errors='replace'))
    expect(name, 'fw89 fs rm /data/fw89-big.bin', r'fs: (rm [^\r\n]*|FAIL rm -?\d+)\r?\n', failures)
    listed = 'fs: rm /data/fw89-big.bin ok' in serial.read_text(errors='replace')[mark:]
    end = df_data(name, serial, failures)
    print(f'full: a {size}-byte file: {big[1] if big else "?"}; used {start and start[0]} -> '
          f'{kept and kept[0]} ({"listed" if listed else "not listed"}), {end and end[0]} once '
          f'removed', flush=True)
    if big and big[1].startswith('write'):
        failures.append(f'full: /data took a {size}-byte file')
    elif stray(start, end):
        failures.append(f'full: the refused file left {stray(start, end)} KiB used')


def fill_ffs(a, name, ballast=None):
    """A copy of the fullflash whose FFS_0 is nearly full (test/emu/sieffs_fill.c), in the
    test's own directory; the original is not touched. With BALLAST (KiB) the phone's own files
    stay as they are and only 64 KiB files under /fw89-fill are added, until BALLAST KiB are free."""
    work = ROOT / 'build/run' / f'{name}-full'
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    tool, copy = work / 'sieffs_fill', work / 'flash.bin'
    run(['cc', '-std=c17', '-O2', '-D_DEFAULT_SOURCE', '-I', ROOT / 'third_party/sieffs/include',
         '-I', ROOT / 'third_party/sieffs/src', ROOT / 'test/emu/sieffs_fill.c',
         *sorted((ROOT / 'third_party/sieffs/src').glob('*.c')), '-o', tool])
    shutil.copyfile(a.base, copy)
    fill = FFS0[a.board] if ballast is None else (*BALLAST_FFS0[a.board], '0', str(ballast))
    run([tool, copy, *fill, str(FILL_SEED)])
    return str(copy)


def strip_streams(a, base, name):
    """BASE with every accepted DSP stream of the stock firmware zeroed: the payload must boot the
    DSP from its own copy (D12). BASE is the test's copy when it has one, else a copy is made."""
    if base == a.base:
        work = ROOT / 'build/run' / f'{name}-nostream'
        work.mkdir(parents=True, exist_ok=True)
        copy = work / 'flash.bin'
        shutil.copyfile(a.base, copy)
        base = str(copy)
    data = bytearray(Path(base).read_bytes())
    dsp = tomllib.loads((ROOT / f'boards/{a.board}.toml').read_text())['dsp']
    zeroed = []
    while (found := dsp_bundle.find_stream(data, None, set(dsp['stream_sha256']))):
        at, stream = found
        data[at:at + len(stream)] = bytes(len(stream))
        zeroed.append(f'0x{at + 0xA0000000:08X}')
    if not zeroed:
        sys.exit(f'ramboot_test: no accepted DSP stream in {a.base} to zero')
    Path(base).write_bytes(data)
    print(f'flash: the stock DSP stream zeroed at {", ".join(zeroed)}', flush=True)
    return base


def check_refuse(name, serial, failures):
    """fw89 flash-refuse: the NOR driver refuses to program (0xFFFF words, which change nothing)
    at each board region outside the FFS volumes and around the volumes' ends."""
    mark = len(serial.read_text(errors='replace'))
    if expect(name, 'fw89 flash-refuse', r'flash-refuse: (OK \d+|FAIL[^\r\n]*)', failures):
        text = serial.read_text(errors='replace')[mark:]
        tried = re.findall(r'flash-refuse: (0x[0-9a-f]{8})\+(\d+) (-?\d+)', text)
        ok = re.search(r'flash-refuse: OK (\d+)', text)
        print(f'flash-refuse: {len(tried)} addresses tried, '
              f'{sum(e == "-11" for _, _, e in tried)} refused', flush=True)
        if not ok:
            failures.append(f'flash-refuse: {re.search(r"flash-refuse: FAIL[^\r\n]*", text)[0]}')


def check_data(name, failures):
    """A file on the phone's FFS, on the flash (the flash is compared at the end)."""
    if expect(name, 'fw89 fs write /data/fw89-ramboot.bin 70000 5',
              r'fs: write /data/fw89-ramboot.bin [^\r\n]*\r?\n', failures):
        expect(name, 'fw89 fs check /data/fw89-ramboot.bin 70000 5',
               r'fs: check /data/fw89-ramboot.bin ok', failures)


def check_display(name, board, rundir, serial, failures):
    golden = ROOT / 'test/emu' / board / 'goldens/display-test.png'
    if expect(name, 'fw89 display-test', r'display-test: (patterns drawn|FAIL[^\r\n]*)\r?\n',
              failures):
        shot(name, rundir, 'windows', golden, failures)
        if emu_ok('serial', name, '--send', r'\r', '--expect',
                  r'display-test: (done|FAIL[^\r\n]*)\r?\n', '--timeout', 60):
            shot(name, rundir, 'full', golden, failures)
        else:
            failures.append('no "display-test: done"')
    if not re.search(r'display-test: backlight on level 1\r?\n', serial.read_text(errors='replace')):
        failures.append('display-test: the backlight was not at level 1')


def read_time(name, serial):
    """fw89 time's CLOCK_REALTIME and RTC seconds, the newest line."""
    before = len(re.findall(TIME_LINE, serial.read_text(errors='replace')))
    if not emu_ok('serial', name, '--send', r'fw89 time\r', '--expect', TIME_LINE, '--timeout',
                  20):
        return None
    found = re.findall(TIME_LINE, serial.read_text(errors='replace'))
    return tuple(map(int, found[-1])) if len(found) > before else None


def check_tick(name, serial, start, failures):
    """CLOCK_REALTIME against the RTC since `start`: the clock that ran four times fast on the
    owner's EL71 must advance with the RTC (doc/hw/timers.md fact 9). Then the tick's measured
    GPTU0 rate and its interrupts in the first 100 ticks (fact 11), logged at 1 s."""
    if start is None:
        failures.append('time: no first "fw89 time" line')
    else:
        time.sleep(max(0.0, start[0] + TIME_SPAN_S - time.monotonic()))
        end = read_time(name, serial)
        # A loaded host runs the phone slower than real time: wait for the phone's own span.
        deadline = time.monotonic() + 3 * TIME_SPAN_S
        while end is not None and end[1] - start[2] < TIME_SPAN_S and time.monotonic() < deadline:
            time.sleep(2)
            end = read_time(name, serial)
        if end is None:
            failures.append('time: no second "fw89 time" line')
        else:
            now_s, rtc_s = end[0] - start[1], end[1] - start[2]
            print(f'time: CLOCK_REALTIME +{now_s} s, RTC +{rtc_s} s', flush=True)
            if rtc_s < TIME_SPAN_S - 1 or abs(now_s - rtc_s) > 2:
                failures.append(f'time: CLOCK_REALTIME +{now_s} s while the RTC advanced '
                                f'+{rtc_s} s')
    text = serial.read_text(errors='replace')
    m = re.search(r'tick: GPTU0 (\d+) Hz against the STM', text)
    if not m or abs(int(m.group(1)) - GPTU_HZ) > GPTU_HZ // 50:
        failures.append(f'tick: GPTU0 not measured at {GPTU_HZ} Hz ({m and m.group(0)!r})')
    m = re.search(r'tick: 100 ticks in (\d+) GPTU0 interrupts', text)
    if not m or abs(int(m.group(1)) - 100) > 3:
        failures.append(f'tick: 100 ticks not in about 100 interrupts ({m and m.group(0)!r})')


def check_rest(name, board, rundir, serial, failures, full_steps=FULL_STEPS):
    first = read_time(name, serial)
    start = (time.monotonic(), *first) if first else None
    if expect(name, 'fw89 key-log', r'key-log: on', failures):
        for qemu_key, key in KEYS[board]:
            emu_ok('key', name, qemu_key)
            if not wait_log(serial, rf'^key-log: \d+ release {key} '):
                failures.append(f'key-log: no release of {key}')
        expect(name, 'fw89 key-log off', r'key-log: off', failures)

    expect(name, 'fw89 power-info', r'power-info: rtc state=\w+[^\r\n]*\r?\n', failures)
    expect(name, 'fw89 dsp-info', r'dsp-info: pcm [^\r\n]*\r?\n', failures)
    text = serial.read_text(errors='replace')
    m = re.search(r'power-info: temperature dk=(\d+) [^\r\n]*status=ok ntc=0x([0-9a-f]+)', text)
    if not m or not 2430 <= int(m.group(1)) <= 3530:
        failures.append('power-info: the board temperature not read with the payload\'s NTC table '
                        '(doc/hw/battery.md fact 33, D124)')
    if not re.search(r'dsp-info: state=0 [^\r\n]*volume=2 ', text):
        failures.append('dsp-info: not booted at volume step 2')
    if not re.search(r'dsp-info: stream [^\r\n]*accepted=1', text):
        failures.append('dsp-info: the bundled stream was not accepted')

    if expect(name, f'fw89 tone {TONE_HZ} 1', r'tone: (done|FAIL)[^\r\n]*\r?\n', failures):
        text = serial.read_text(errors='replace')
        if not re.search(rf'tone: start freq={TONE_HZ} seconds=1\.000 volume=2 ', text):
            failures.append('tone: not played at step 2')
        if re.search(r'tone: FAIL', text):
            failures.append('tone: FAIL')

    if board in NO_CARD:
        print('player: skipped, its MP3 is on the card and the phone has no slot (D69)',
              flush=True)
    else:
        check_player(name, failures)
        check_midi(name, serial, failures)
    check_tick(name, serial, start, failures)
    tx = check_radio(name, serial, failures)
    if board in ('el71', 's68') and not tx:
        check_dial(name, board, serial, failures)
    check_full(name, serial, failures, full_steps)
    if board in ('el71', 's68'):
        check_poweroff(name, rundir, failures)


def l1_report(text):
    """The last "telephony: l1 requests" line as ({request: n}, {indication: n})."""
    found = re.findall(r'^telephony: l1 requests (.*) \| indications (.*?)\r?$', text, re.M)
    if not found:
        return None
    return tuple({k: int(v) for k, v in (p.split('=') for p in part.split())} for part in found[-1])


def transmits(text):
    """What the start said: True for "telephony: transmit on", False for off or refused."""
    said = TRANSMIT.findall(text)
    return bool(said) and said[-1] == 'on'


def check_radio(name, serial, failures):
    """doc/ramboot.md, "SIM and radio": layer 1 starts, the stack finds the built-in cell and
    reads its system information and the SIM. Transmitting (the default since 2026-12-18) it
    registers ("registered 001-01") with a RACH; when the start says off or refused it camps in
    limited service ("unregistered 001-01") and no RACH and no dedicated channel reach the layer.
    Then fw89 radio off (the status "off") and on: the stack finds the cell again. Returns
    whether the session transmits."""
    if not wait_log(serial, r'telephony: transmit (on|off|refused)', 60):
        failures.append('radio: no "telephony: transmit" line at the start')
    tx = transmits(serial.read_text(errors='replace'))
    print(f'radio: transmit {"on" if tx else "off or refused"}', flush=True)
    settled = REGISTERED if tx else CAMPED
    if not wait_log(serial, settled, 90):
        failures.append(f'radio: never {"registered" if tx else "camped"} ({settled!r})')
    expect(name, 'fw89 telephony report', r'telephony: l1ctl tx=', failures, 20)
    text = serial.read_text(errors='replace')
    for pattern, what in ((r'telephony: l1 start 0\r?$', 'layer 1 did not start'),
                          (r'telephony: start both 0\r?$', 'the stack did not start'),
                          (r'Done reading SIM card', 'the SIM was not read')):
        if not re.search(pattern, text, re.M):
            failures.append(f'radio: {what}')
    report = l1_report(text)
    if not report:
        failures.append('radio: no "telephony: l1 requests" report')
    else:
        reqs, inds = report
        print(f'radio: fbsb={reqs["fbsb"]} ccch_mode={reqs["ccch_mode"]} '
              f'data_ind={inds["data_ind"]} rach={reqs["rach"]} dm_est={reqs["dm_est"]} '
              f'data={reqs["data"]}', flush=True)
        for key in ('fbsb', 'ccch_mode'):
            if reqs[key] < 1:
                failures.append(f'radio: no {key} request reached the layer')
        if inds['data_ind'] < 1:
            failures.append('radio: no block of the cell received')
        if tx and reqs['rach'] < 1:
            failures.append('radio: transmitting, yet no RACH request reached the layer')
        for key in ('rach', 'dm_est', 'data') if not tx else ():
            if reqs[key]:
                failures.append(f'radio: {reqs[key]} {key} requests reached a layer that may not transmit')
    mark = len(serial.read_bytes())
    if not expect(name, 'fw89 radio off', r'radio: off 0\r?\n', failures, 20):
        return tx
    if not wait_log(serial, r'telephony: radio off', 10) or \
            not re.search(rb'telephony: off - signal 0', serial.read_bytes()[mark:]):
        time.sleep(1.5)  # the status thread polls every 500 ms
        if not re.search(rb'telephony: off - signal 0', serial.read_bytes()[mark:]):
            failures.append('radio off: no "off" status published')
    mark = len(serial.read_bytes())
    if not expect(name, 'fw89 radio on', r'radio: on 0\r?\n', failures, 20):
        return tx
    # Registered again is the proof when transmitting, at any signal: after a radio off and on
    # the status's signal stays 0 once registered (flash images too, 2026-12-18; an open problem
    # of the stack's idle measurements, not of this test).
    again = r'telephony: registered 001-01 signal ([0-4])' if tx else settled
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        if m := re.search(again.encode(), serial.read_bytes()[mark:], re.M):
            how = f'registered (signal {m.group(1).decode()})' if tx else 'camped'
            print(f'radio: off, then on: {how} again', flush=True)
            return tx
        time.sleep(1)
    failures.append('radio on: the stack did not find the cell again')
    return tx


class Gsmtap(threading.Thread):
    """The built-in cell's air traffic (--gsm-gsmtap): every downlink block it sends and every
    uplink burst it decodes, the latter flagged in the ARFCN. Each instance listens on its own
    loopback address, so that parallel runs don't see each other's cell."""

    def __init__(self, name):
        super().__init__(daemon=True)
        h = zlib.crc32(name.encode())
        self.host = f'127.89.{1 + h % 250}.{1 + (h >> 8) % 250}'
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((self.host, 4729))
        self.sock.settimeout(0.5)
        self.down = self.up = 0
        self.running = True
        self.start()

    def run(self):
        while self.running:
            try:
                d = self.sock.recv(512)
            except socket.timeout:
                continue
            if len(d) >= 6 and d[0] == 2:
                if struct.unpack('>H', d[4:6])[0] & GSMTAP_UPLINK:
                    self.up += 1
                else:
                    self.down += 1

    def stop(self):
        self.running = False
        self.join(2)
        self.sock.close()


def check_air(tap, sim_state, sim_before, tx, failures):
    """Transmitting, the cell heard the phone; otherwise nothing reached the cell from the
    phone and the SIM's state is as it was."""
    print(f'air: {tap.down} downlink blocks from the cell, {tap.up} uplink bursts from the phone',
          flush=True)
    if tap.down == 0:
        failures.append('air: no GSMTAP downlink from the built-in cell (the capture is not working)')
    if tx:
        if not tap.up:
            failures.append('air: transmitting, yet the cell received no uplink burst')
        return
    if tap.up:
        failures.append(f'air: the cell received {tap.up} uplink bursts from a phone that may not transmit')
    sim_after = sha256(sim_state) if sim_state.exists() else None
    print(f'sim: state {"unchanged" if sim_after == sim_before else "CHANGED"}', flush=True)
    if sim_after != sim_before:
        failures.append('sim: the SIM card\'s state changed')


def check_dial(name, board, serial, failures):
    """Receive only: a number dialled from the dialler is refused at once (not registered:
    ENETUNREACH) with a toast; the call screen never comes up."""
    sys.path.insert(0, str(ROOT / 'test/emu'))
    import uidemo
    from uidemo import Phone, SHOWN
    uidemo.SHORT_MS = 250  # shorter taps are often lost in the emulator's serial-boot mode
    phone = Phone(name, board)
    # display-test and key-log, run before this, leave the UI paused.
    if not expect(name, 'fw89 ui-resume', r'ui-resume: OK', failures):
        return
    mark = phone.size()
    if not expect(name, 'fw89 test-cfg trace=1 hold=1', r'test-cfg: (OK|FAIL[^\r\n]*)', failures):
        return
    first = phone.wait(SHOWN, mark, timeout=10)
    if not first:
        failures.append('dial: no "ui: shown" line after test-cfg trace=1')
        return
    phone.releases = int(first.group(2))
    mark = phone.size()
    for key in ['1', '0', '0', '0', 'send']:
        if err := phone.key(f'{key}'):
            failures.append(f'dial: {err}')
            break
    refused = phone.wait(re.compile(rb'telephony: dial refused (-?\d+)'), mark, timeout=5)
    toast = phone.wait(re.compile(rb'ui: shown dial\+toast '), mark, timeout=5)
    shown = [p.decode() for p, _ in SHOWN.findall(serial.read_bytes()[mark:])]
    print(f'dial: refused {refused and refused.group(1).decode()}, front {shown[-1:]}', flush=True)
    if not refused:
        failures.append('dial: no "telephony: dial refused" line')
    if not toast:
        failures.append('dial: no toast on the dialler')
    if 'call' in shown:
        failures.append('dial: the call screen came up without a network')
    for key in ['up', 'end']:
        phone.key(key)
    if phone.path not in ('dial', 'home'):
        failures.append(f'dial: front is {phone.path} after End')
    expect(name, 'fw89 test-cfg trace=0 hold=0', r'test-cfg: (OK|FAIL[^\r\n]*)', failures)


def wait_poweroff(trace, timeout=30):
    """The trace can lag the UART. Tail new complete lines, even on multi-GiB traces."""
    deadline = time.monotonic() + timeout
    partial = ''
    while True:
        for line in trace:
            line = partial + line
            if not line.endswith('\n'):
                partial = line
                break
            partial = ''
            m = PMIC_WRITE.match(line)
            if m and int(m.group(2), 16) == POWER and int(m.group(3), 16) == 0x14:
                return True
        if time.monotonic() >= deadline:
            return False
        time.sleep(0.05)


def check_poweroff(name, rundir, failures):
    """EL71, S68: fw89 poweroff sends the stock's request, POWER = 0x14 (the emulator stays on)."""
    with (rundir / 'trace.log').open(errors='replace') as trace:
        trace.seek(0, os.SEEK_END)
        if not expect(name, 'fw89 poweroff', r'power: off\r?\n', failures, 30):
            return
        if not wait_poweroff(trace):
            failures.append('poweroff: no PMIC write POWER = 0x14')
        else:
            print('poweroff: POWER = 0x14 written', flush=True)


def check_player(name, failures):
    """audiod plays a stereo 44.1 kHz MP3 from the card to its end."""
    if not expect(name, f'fw89 audio play /card/{MP3_FILE}', r'audio: play -?\d+', failures, 30):
        return
    states, deadline = set(), time.monotonic() + MP3_SECONDS + 20
    while time.monotonic() < deadline:
        r = subprocess.run(EMU + ['serial', name, '--send', r'fw89 audio status\r', '--expect',
                                  r'audio: status state=[^\r\n]*\r?\n', '--timeout', '15'],
                           cwd=ROOT, capture_output=True, text=True)
        m = STATUS.search(r.stdout)
        if m:
            states.add(m.group(1))
            # A console slower than the 2 s track (flash writes) may answer only at its end.
            if m.group(1) == 'stopped' and int(m.group(2)) == int(m.group(3)) > 0:
                states.add('played')
            if m.group(1) == 'stopped' and states & {'playing', 'played'}:
                break
        time.sleep(0.5)
    print(f'player: /card/{MP3_FILE} states {sorted(states)}', flush=True)
    if not states & {'playing', 'played'} or 'stopped' not in states:
        failures.append(f'player: /card/{MP3_FILE} did not play to its end ({sorted(states)})')


def check_midi(name, serial, failures):
    """A MIDI file from the card plays to its end through the DSP's synth, with the stock
    firmware's own bank found in the flash (doc/audiod.md "MIDI", D75)."""
    early = re.search(r'dsp: (?:MIDI bank at|no MIDI bank)', serial.read_text(errors='replace'))
    if early:
        failures.append('midi: the bank was looked for before the first MIDI play')
    if not expect(name, f'fw89 audio play /card/{MIDI_FILE}', r'audio: play -?\d+', failures, 30):
        return
    states, deadline = set(), time.monotonic() + 20
    while time.monotonic() < deadline:
        r = subprocess.run(EMU + ['serial', name, '--send', r'fw89 audio status\r', '--expect',
                                  r'audio: status state=[^\r\n]*\r?\n', '--timeout', '15'],
                           cwd=ROOT, capture_output=True, text=True)
        m = STATUS.search(r.stdout)
        if m:
            states.add(m.group(1))
            if m.group(1) == 'stopped' and 'playing' in states:
                break
        time.sleep(0.5)
    bank = re.search(r'dsp: MIDI bank at [^\r\n]*', serial.read_text(errors='replace'))
    print(f'midi: {bank.group(0) if bank else "no bank"}; states {sorted(states)}', flush=True)
    if not bank or '(stock)' not in bank.group(0) or not re.search(r'in \d+ ms', bank.group(0)):
        failures.append('midi: the stock firmware\'s bank was not found (with its time)')
    if 'playing' not in states or 'stopped' not in states:
        failures.append(f'midi: /card/{MIDI_FILE} did not play to its end ({sorted(states)})')


def band(x, rate, freq, width=50.0):
    """X with only FREQ +- WIDTH Hz left: the WAV has no gaps between streams (QEMU writes only
    while one is open), so the tone and the MP3 follow each other directly."""
    x = audio.mono(x)
    spectrum = np.fft.rfft(x)
    spectrum[np.abs(np.fft.rfftfreq(len(x), 1 / rate) - freq) > width] = 0
    return np.fft.irfft(spectrum, len(x))


def check_tone(rundir, board, failures):
    rate, x = audio.read_wav(rundir / 'audio.wav')
    spans = audio.tone_spans(band(x, rate, TONE_HZ), rate, TONE_HZ)
    if not spans:
        failures.append(f'no {TONE_HZ} Hz tone in the WAV')
        return
    s = spans[0]
    print(f'tone: {s.end - s.start:.3f} s at {s.level_db:.1f} dBFS', flush=True)
    if abs(s.end - s.start - 1.0) > 0.05:
        failures.append(f'tone lasted {s.end - s.start:.3f} s, expected 1 s')
    if board in NO_CARD:
        return
    spans = audio.tone_spans(band(x, rate, MP3_HZ), rate, MP3_HZ)
    length = sum(s.end - s.start for s in spans)
    print(f'player: {MP3_HZ} Hz for {length:.2f} s in the WAV', flush=True)
    if abs(length - MP3_SECONDS) > 0.2:
        failures.append(f'player: {MP3_HZ} Hz for {length:.2f} s, expected {MP3_SECONDS} s')


def check_imgcheck(payload_kind, text, failures):
    """The image's page CRCs checked before the banner, at 26 and at 208 MHz (doc/ramboot.md
    "Image check"; the damaged cases are test/emu/imgcheck_test.py's)."""
    for which, mhz in (('a', 26), ('b', 208)):
        m = re.search(rf'imgcheck: {which} ok, (\d+) pages \((\d+) bytes\) in (\d+) us at '
                      rf'{mhz} MHz\r?\n', text)
        if not m:
            failures.append(f'{payload_kind}: no "imgcheck: {which} ok ... at {mhz} MHz" line')
        else:
            print(f'imgcheck {which}: {m.group(1)} pages in {m.group(3)} us', flush=True)


def run_payload(a, payload_kind, failures):
    name = f'{a.name}-{payload_kind}'
    rundir = ROOT / 'build/run' / name
    if payload_kind == 'bare':
        payload = ROOT / f'build/{a.board}-ram/fw89-bare.bin'
    else:
        payload = ROOT / f'build/{a.board}-ram-debug/fw89-{a.board}.bin'
    if not payload.exists():
        failures.append(f'{payload.relative_to(ROOT)} does not exist (build it, or drop --no-build)')
        return
    print(f'== {a.board} {payload_kind}: {payload.relative_to(ROOT)}, {payload.stat().st_size} '
          f'bytes, {SPEED[payload_kind]} baud', flush=True)
    card = ROOT / 'build/run' / f'{name}-card'
    if payload_kind == 'fw89':
        if card.exists():
            shutil.rmtree(card)
        card.mkdir(parents=True)
        (card / CARD_FILE).write_bytes(CARD_TEXT)
        (card / MIDI_FILE).write_bytes(midi_test.test_mid(MIDI_NOTES))
        subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y', '-f', 'lavfi', '-i',
                        f'sine=frequency={MP3_HZ}:sample_rate=44100:duration={MP3_SECONDS}',
                        '-ac', '2', '-c:a', 'libmp3lame', '-b:a', '128k', card / MP3_FILE],
                       check=True)
        card_before = card.with_name(card.name + '-orig')
        if card_before.exists():
            shutil.rmtree(card_before)
        shutil.copytree(card, card_before)
    mmc = payload_kind == 'fw89' and a.card == 'mmc'
    if mmc:
        img = card.with_suffix('.img')
        card_image(card, img)
        card_args = ['--wav', '--', '-drive', f'if=none,id=mmc0,format=raw,file={img}',
                     '-device', 'emmc,drive=mmc0,bus=CARD']
    else:
        card_args = ['--wav', '--sdcard', card] if payload_kind == 'fw89' else []
        if payload_kind == 'fw89' and a.board in NO_CARD:
            card_args = ['--wav']
    channels = 'PMIC,GPIO,MMICIF' if a.board == 's75' else 'PMIC,GPIO'
    base = a.base
    if payload_kind == 'fw89' and a.board in FFS0 and not a.stock_data:
        base = fill_ffs(a, name)
    elif payload_kind == 'fw89' and a.ballast is not None and a.part != 'main':
        base = fill_ffs(a, name, a.ballast)
    if payload_kind == 'fw89':
        base = strip_streams(a, base, name)
    radio_args, tap, sim_state = [], None, rundir.with_name(name + '-sim.bin')
    if payload_kind == 'fw89':
        tap = Gsmtap(name)
        sim_state.unlink(missing_ok=True)
        radio_args = ['--gsm-gsmtap', tap.host, '--sim-storage', sim_state]
    start = EMU + ['start', name, '--device', a.device, '--flash', base, '--rw', '--serial',
                   '--wait-serial', '--trace-io', channels, '--trace', 'FLASH*',
                   '--trace-time'] + radio_args + card_args
    run(start)
    before = sha256(base)
    sim_before = sha256(sim_state) if sim_state.exists() else None
    text = ''
    try:
        banner = BANNER[payload_kind].replace('BOARD', a.board)
        if payload_kind == 'bare':
            text = boot(name, payload, SPEED['bare'], r'PM_WADOG: no longer served', 120,
                        failures)
            if not re.search(banner + r'\r?\nSDRAM OK \d+\r?\nHB 1\r?\nHB 2\r?\n', text):
                failures.append('bare: no banner, "SDRAM OK" and heartbeats in boot.sh\'s output')
            if not re.search(r'HB 20\r?\nPM_WADOG: no longer served', text):
                failures.append('bare: PM_WADOG not given up after HB 20')
        else:
            text = boot(name, payload, SPEED['fw89'], UI_UP[a.board], 240, failures)
            if (ACK_TIMEOUT in text and 'Preloader ready' not in text and failures
                    and repr(UI_UP[a.board]) in failures[-1]):
                # The loader waits 2 s of the host's time for the boot ROM's ACK (@sie-js/serial
                # BSL.js), which a busy host misses; the phone has run nothing yet (--wait-serial).
                print('boot: the loader missed the boot ROM\'s ACK, once more on a new start',
                      flush=True)
                del failures[-1]
                run(EMU + ['stop', name])
                run(start)
                text = boot(name, payload, SPEED['fw89'], UI_UP[a.board], 240, failures)
            for pattern in (banner, r"data: /data /cache /config the phone's FFS, READ-WRITE",
                            r'fw89_main: midp \d+ KiB in /rom',
                            r'dsp: booted mask 0x0801'):
                if not re.search(pattern, text):
                    failures.append(f'fw89 boot: no {pattern!r}')
            if re.search(r'data: FFS_\w+ shares a flash partition', text):
                failures.append('fw89 boot: an FFS volume shares a partition with the stock code')
            check_fw89(name, a.board, rundir, failures, mmc, a.part)
        check_imgcheck(payload_kind, text, failures)
    finally:
        emu_ok('stop', name)
        if tap:
            tap.stop()
    serial = (rundir / 'serial.log').read_text(errors='replace')
    whole = a.part in (None, 'main')
    if tap and whole:
        check_air(tap, sim_state, sim_before, transmits(serial), failures)
    if 'pmic: refused' in serial:
        failures += [f'refused: {line.strip()}' for line in serial.splitlines()
                     if 'pmic: refused' in line]
    check_pmic(rundir, a.board, failures)
    if payload_kind == 'fw89':
        check_supply_control(rundir, a.board, serial, failures)
    check_flash_pins(rundir, a.board, failures)
    ffs = stock_ffs(a.board)
    check_flash_ids(rundir, payload_kind, text, ffs, failures)
    if a.board == 's75':
        check_w2182(rundir, payload_kind, failures)
    if a.board in REST_PINS and payload_kind == 'fw89':
        check_rest_before_boost(rundir, a.board, failures)
    if payload_kind == 'fw89' and whole and (rundir / 'audio.wav').exists():
        check_tone(rundir, a.board, failures)
    if payload_kind == 'fw89' and a.board not in NO_CARD:
        check_card_after(card, card_before, mmc, failures)
    check_flash_changes(base, rundir / 'flash.bin', payload_kind, ffs, before, failures)


def changed_ranges(a, b, chunk=1 << 20):
    """[(offset, end)) where files a and b differ, merged within 64 KiB."""
    out = []
    with open(a, 'rb') as fa, open(b, 'rb') as fb:
        off = 0
        while True:
            x, y = fa.read(chunk), fb.read(chunk)
            if not x and not y:
                break
            if x != y:
                n = min(len(x), len(y))
                diff = np.flatnonzero(np.frombuffer(x[:n], np.uint8) != np.frombuffer(y[:n], np.uint8))
                if len(x) != len(y):
                    diff = np.append(diff, n)
                cut = np.flatnonzero(np.diff(diff) > 65536)
                for lo, hi in zip(np.r_[diff[0], diff[cut + 1]], np.r_[diff[cut], diff[-1]] + 1):
                    lo, hi = off + int(lo), off + int(hi)
                    if out and lo - out[-1][1] <= 65536:
                        out[-1] = (out[-1][0], hi)
                    else:
                        out.append((lo, hi))
            off += len(x)
    return out


def check_flash_changes(base, copy, payload_kind, ffs, before, failures):
    """bare: the copy is the original. fw89: they differ only inside the stock FFS volumes, and
    FFS_0 (/data, written by the test) did change."""
    after = sha256(copy)
    if payload_kind == 'bare' or after == before:
        print(f'flash: original {before[:16]}, run copy after {after[:16]}', flush=True)
        if after != before and payload_kind == 'bare':
            failures.append(f'bare: the emulated flash changed ({before[:16]} -> {after[:16]})')
        elif payload_kind == 'fw89':
            failures.append('fw89: the flash did not change: nothing was written to /data')
        return
    ranges = changed_ranges(base, copy)
    per = {name: 0 for name, _, _ in ffs}
    outside = []
    for lo, hi in ranges:
        hit = [(name, o, n) for name, o, n in ffs if o <= lo and hi <= o + n]
        if hit:
            per[hit[0][0]] += hi - lo
        else:
            outside.append(f'0x{lo:07X}-0x{hi - 1:07X}')
    print(f'flash: changed only in the stock FFS: {not outside}; '
          f'{", ".join(f"{k} {v >> 10} KiB" for k, v in per.items())}', flush=True)
    if outside:
        failures.append(f'fw89: the flash changed outside the stock FFS volumes: '
                        f'{", ".join(outside[:5])}')
    if not per.get('FFS_0'):
        failures.append('fw89: FFS_0 (/data) did not change')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 's68'))
    p.add_argument('--payload', choices=('bare', 'fw89'), action='append',
                   help='repeatable (default: both)')
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--card', choices=('dir', 'mmc'), default='dir',
                   help='fw89 payload: a directory SD card (default) or an MMC image card')
    p.add_argument('--stock-data', action='store_true',
                   help="fw89 payload: the phone's FFS as the fullflash has it (default: its "
                        'FFS_0 filled nearly full first, on the EL71 and the S75)')
    p.add_argument('--ballast', type=int, metavar='KIB',
                   help='fw89 payload, where FFS_0 is not filled (--stock-data, the S68): before '
                        'the steps on a full /data (not --part main), 64 KiB files under '
                        '/fw89-fill until KIB are free, so that the phone writes only that much '
                        'and sieffs\'s reserve to fill it')
    p.add_argument('--name', help='instance name prefix (default: ramboot-<board>)')
    p.add_argument('--device', help='emulator board (default: siemens-<board>), for example a '
                   'two-die S68 model (doc/emu-gaps/2026-12-10-s68-flash-second-die.md)')
    p.add_argument('--part', choices=('bare', 'main') + FULL_STEPS,
                   help='one independent part on a boot of its own (check.sh runs them in '
                        'parallel): bare, the fw89 payload without the full-/data steps (main), or '
                        'one of those steps')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    a.device = a.device or f'siemens-{a.board}'
    global FILL_TIMEOUT
    if a.stock_data:
        FILL_TIMEOUT = 600
    if '+spansion' in a.device:
        FILL_TIMEOUT = 1800
    a.base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not a.base:
        sys.exit(f'set FW89_FULLFLASH_{a.board.upper()} or pass --base')
    a.base = str(Path(a.base).resolve())
    a.name = a.name or f'ramboot-{a.board}'
    kinds = a.payload or ['bare', 'fw89']
    if a.part:
        kinds = ['bare' if a.part == 'bare' else 'fw89']
    if not a.no_build:
        if 'bare' in kinds:
            run([sys.executable, 'tools/fw89.py', 'build', '--board', a.board, '--config', 'bare',
                 '--ram'])
        if 'fw89' in kinds:
            run([sys.executable, 'tools/fw89.py', 'build', '--board', a.board, '--ram', '--debug'])

    failures = []
    for kind in kinds:
        run_payload(a, kind, failures)
    for f in failures:
        print(f'FAIL {f}', flush=True)
    print('PASS' if not failures else f'FAIL ({len(failures)})', flush=True)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
