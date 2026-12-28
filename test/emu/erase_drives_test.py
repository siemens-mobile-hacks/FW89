#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Settings > Storage > Erase drives and Drive sizes on an installed SGOLD2 phone, in the emulator.

Installs the debug image (for fw89 erase-delay) on a copy of the user's fullflash at the firmware
offset, keeping the stock FFS. Boots it with the serial console and checks (every wait and pause in
the phone's time, its STM read through the monitor, so that a loaded host doesn't hurry the keys):
  stock:   /data /cache /config are the phone's FFS;
  cancel:  Erase drives, Next, Next at the sizes, then OK again (not #) erases nothing; Off-softkey
           cancels;
  erase:   with the largest apps area (D154), # erases ("data: erased, one empty volume"),
           "ui: storage format 0"; with each
           block slowed (fw89 erase-delay) and a 5 s backlight, the progress reaches N of N with a
           time left on the way, the screen stays lit (no "powerd: screen dim|off" while held) and
           the "storage: erase timing" line follows;
  single:  after a system reset /data is one FW89 volume ("data: /data sieffs");
  cut:     a system reset in the middle of an erase to the smallest apps area: the border is found
           where it was, or higher, and the packages are all there;
  again:   Erase drives after that works too, with the smallest apps area, and /data is one volume
           after a reset;
  packages: the image's default packages, preinstalled in the apps area, are all still there
           after each erase and restart (D131, owner 2026-12-18: Erase drives keeps installed
           packages): the store mounts with the same modules, its size changed by what the border
           moved.
Part resize, on its own phone: Erase drives with the smallest apps area, 8 MB of files, then Drive
sizes (D155), after each restart with /data whole, every file's content and the packages checked:
  resize-cut:   the next larger apps area, and a system reset once three blocks have moved, which
                leaves the border where it was or at the new place;
  resize-apps:  the next larger one, to its end;
  resize-files: one size back. Before resize-apps when the cut one had moved the border: most
                phones have two sizes.
Part stock, on a phone as it came, with the stock's volumes:
  sizes:   Drive sizes says that it needs one FW89 drive, and Erase drives asks its question, twice
           each, and the phone goes on.
--spansion, any part: on AMD flash with every sector protected at each start (some S75s). At each
           start the flash's own account must show the disk's sectors unprotected, all of them and no
           others but one of the apps area or EXIT around its own write; every write goes to an
           unprotected one, a sector that the apps area gets is protected again, no PPB or lock command is
           sent, and BCORE, EELITE and EEFULL are the same bytes at the end.
--intel-pair: the S68 with two Intel dies, whose erase blocks are half the board's: the apps area then
           reaches from its usual place up to the stock's volumes, and packages lie there.
The instance is always stopped.

  test/emu/erase_drives_test.py --board el71|e71|s75|s68|c81 [--part erase|resize|stock] [--spansion]
                                [--intel-pair] [--name N] [--no-build]
"""
import argparse
import json
import os
import re
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from power_test import EMU, ROOT, Phone, emu_ok, run  # noqa: E402
from ramboot_test import DYB_WRITE, amd_sector, dyb_sectors  # noqa: E402
from uidemo import boot_screen_gone  # noqa: E402

sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402

HOLD = 120
PROMPT = rb'ui: storage settings\.drive_'
STOCK = rb'data: /data /cache /config the phone\'s FFS'
SINGLE = rb'data: /data sieffs, (\d+) blocks of (\d+) KiB'
BOOTED = rb'fw89_main: bus OK'
# Slow enough that the erase outlasts the backlight (5 s, then 5 s dim) on every board.
DELAY_MS = 120
PROGRESS = rb'ui: storage progress (\w+) (\d+)/(\d+) left=(-?\d+)'
TIMING = (rb'storage: erase timing blocks=(\d+) erased=(\d+) kib=\d+ erase_ms=\d+ avg_ms=\d+ '
          rb'min_ms=\d+ max_ms=\d+ format_ms=\d+ check_ms=\d+ delay_ms=\d+ result=(-?\d+)')
STORE = rb'store: (\d+) modules, (\d+) of (\d+) KiB free'
BORDER = rb'data: apps area up to 0x([0-9a-f]{8}), cached 0'
SIZES = rb'ui: storage settings\.drive_sizes apps=(\d+) disk=(\d+)'
CRASH = re.compile(rb'up_assert|PANIC|ui: FAIL|Assertion failed|data: erase FAIL')


class Failed(Exception):
    pass


def need(phone, pattern, start, what, timeout=60):
    """PATTERN in the console from START within TIMEOUT seconds of the phone's time."""
    deadline = emu.PhoneDeadline(phone.name, timeout)
    while True:
        m = re.compile(pattern).search(phone.log(), start)
        if m:
            return m
        if deadline.expired():
            raise Failed(what)
        time.sleep(0.2)


def phone_sleep(phone, seconds):
    emu.phone_sleep(phone.name, seconds)


def press(phone, key, pause=0.6):
    if key in phone.keys:
        phone.key(key, HOLD)
    else:
        emu_ok('key', phone.name, f'{key}:{HOLD}')
    phone_sleep(phone, pause)


def booted(phone, start, label):
    need(phone, BOOTED, start, f'{label}: FW89 did not start', 180)
    need(phone, rb'fw89_main: ui 0', start, f'{label}: the UI did not start', 120)
    phone.release_end(start)
    phone_sleep(phone, 8)  # the UI's first screens
    if not boot_screen_gone(phone.name):
        raise Failed(f'{label}: the boot screen stayed up, or "Battery low" came up')




def full_path():
    """Storage's last row: Up from the first, as the list wraps (ui/widgets/list.c), whatever rows
    come before it (a card slot or not, D69; Screenshots, 97aac2fd). Erase drives is the last row
    unless a cut format adds Finish format after it (apps/settings/settings.c, storage_rows)."""
    return ['center', 'hash', '6', 'up', 'center']


def open_erase(phone, keys):
    """full_path(): Home > Menu > Settings (the last item) > Storage > the last row, Erase drives.
    Settings comes back where it was left (D20): after a cancel, Erase drives is still selected."""
    start = len(phone.log())
    for key in keys:
        press(phone, key)
    need(phone, PROMPT + rb'(replace|damaged)', start, 'Erase drives did not show its question', 20)
    return start


def choose(phone, start, key, times=1):
    """Next, KEY up to TIMES times or until the sizes no longer change, then Next: the chosen
    /data's KiB."""
    press(phone, 'center')
    last = need(phone, SIZES, start, 'Next did not show the sizes', 20)
    for _ in range(times):
        press(phone, key)
        # The line can come after the key's own; without one the end of the range is reached.
        try:
            last = need(phone, SIZES, last.end(), '', 5)
        except Failed:
            break
    phone.shot('sizes')
    print(f'sizes: {int(last[1]) >> 10} MiB for apps, {int(last[2]) >> 10} MiB for /data', flush=True)
    press(phone, 'center')
    need(phone, PROMPT + rb'confirm', last.end(), 'Next did not ask for #', 20)
    return int(last[2])


def border_at(phone, start, label):
    return int(need(phone, BORDER, start, f'{label}: no border line', 5)[1], 16)


def check_store(phone, at, label):
    """The packages of before, in an area that grew or shrank as the border moved."""
    border = border_at(phone, at, label)
    store = need(phone, STORE, at, f'{label}: no store mount line after the restart', 60)
    modules, total = int(phone.store[0]), int(phone.store[2])
    if int(store[1]) != modules or int(store[3]) - total != (border - phone.border) // 1024:
        raise Failed(f'{label}: the apps area is not as expected: {phone.store} up to {phone.border:#x} '
                     f'before, {store.groups()} up to {border:#x} after')
    phone.store, phone.border = store.groups(), border
    print(f'{label}: packages: the store still has {modules} modules, {int(store[3])} KiB', flush=True)


def cancel(phone):
    start = open_erase(phone, full_path())
    choose(phone, start, 'right')
    press(phone, 'center')
    press(phone, 'soft_right')
    need(phone, rb'ui: storage cancelled', start, 'Cancel did not close the screen', 20)
    if re.search(PROMPT + rb'wait', phone.log()[start:]):
        raise Failed('cancel: erased without #')
    print('cancel: OK twice and Cancel erased nothing', flush=True)


def check_progress(phone, label, start):
    """The progress lines between "held" and "released": rising to N of N, a time left on the way,
    the screen never dimmed or switched off meanwhile; then the timing line."""
    log = phone.log()
    held = need(phone, rb'ui: storage screen held', start, f'{label}: the screen was not held', 5)
    released = need(phone, rb'ui: storage screen released', held.end(),
                    f'{label}: the screen was not released', 5)
    window = log[held.end():released.start()]
    seen = [(m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4)))
            for m in re.finditer(PROGRESS, window)]
    erasing = [p for p in seen if p[0] == b'erase']
    if not erasing or not any(0 < d < n for _, d, n, _ in erasing):
        raise Failed(f'{label}: no "Erasing n of N" progress on the way ({len(seen)} lines)')
    total = erasing[0][2]
    if [d for _, d, _, _ in erasing] != sorted(d for _, d, _, _ in erasing):
        raise Failed(f'{label}: the progress went backwards')
    if not any(left >= 0 for _, _, _, left in erasing):
        raise Failed(f'{label}: no time left was shown')
    if not any(d == total == n for _, d, n, _ in seen):
        raise Failed(f'{label}: the progress never reached {total} of {total}')
    dark = re.search(rb'powerd: screen (dim|off)', window)
    if dark:
        raise Failed(f'{label}: the screen went {dark.group(1).decode()} during the erase')
    timing = need(phone, TIMING, held.end(), f'{label}: no "storage: erase timing" line', 5)
    # A block that reads erased and passes the chip's blank check is not erased again: only the
    # performance command set's dies have it (doc/hw/nor-flash.md, "Skipping erased blocks").
    blank_check = re.search(rb'flash cs0 (0020:8819|0089:887e) ', phone.log())
    erased = int(timing.group(2))
    if int(timing.group(1)) != total or timing.group(3) != b'0' or \
            not (0 < erased <= total if blank_check else erased == total):
        raise Failed(f'{label}: timing line {timing.group(0).decode()} for {total} blocks')
    print(f'{label}: progress to {total} of {total}, a time left, the screen lit throughout; '
          f'{timing.group(0).decode()}', flush=True)


def cut(phone, keys):
    before = phone.border
    if not phone.command(f'erase-delay {DELAY_MS}', rb'erase-delay: \d+ ms'):
        raise Failed('cut: fw89 erase-delay did not answer')
    start = open_erase(phone, keys)
    choose(phone, start, 'left', 20)
    press(phone, 'kp_divide')
    need(phone, rb'ui: storage progress erase [3-9]\d/\d+', start, 'cut: no erase to cut', 300)
    at = len(phone.log())
    emu_ok('mon', phone.name, 'system_reset')
    booted(phone, at, 'cut')
    check_store(phone, at, 'cut')
    if phone.border < before:
        raise Failed(f'cut: the border went from {before:#x} down to {phone.border:#x}')
    print(f'cut: at {phone.border:#x} after a reset during the erase', flush=True)


def erase(phone, label, keys, key, times=1):
    if not phone.command(f'erase-delay {DELAY_MS}', rb'erase-delay: \d+ ms'):
        raise Failed(f'{label}: fw89 erase-delay did not answer')
    if not phone.command('powerd set backlight 5', rb'powerd: set 0'):
        raise Failed(f'{label}: powerd did not take a 5 s backlight')
    start = open_erase(phone, keys)
    kib = choose(phone, start, key, times)
    press(phone, 'kp_divide')
    need(phone, PROMPT + rb'wait', start, f'{label}: # did not start the erase', 20)
    need(phone, rb'ui: storage progress erase \d+/\d+ left=\d+', start,
         f'{label}: no time left during the erase', 120)
    phone.shot(f'{label}-progress')
    if key == 'left' and phone.border > phone.usual and not re.search(rb'store: packed below [0-9a-f]{8} in \d+ ms: 0', phone.log()[start:]):
        raise Failed(f'{label}: the packages were not moved below the new border')
    m = need(phone, rb'ui: storage format (-?\d+)', start, f'{label}: the erase never ended', 900)
    if m.group(1) != b'0':
        raise Failed(f'{label}: the erase returned {m.group(1).decode()}')
    check_progress(phone, label, start)
    phone.command('powerd set backlight 30', rb'powerd: set 0')
    need(phone, rb'data: erased, one empty volume of \d+ blocks', start,
         f'{label}: no "data: erased" line')
    need(phone, PROMPT + rb'done', start, f'{label}: no "done" screen')
    phone.shot(f'{label}-done')
    at = len(phone.log())
    emu_ok('mon', phone.name, 'system_reset')
    booted(phone, at, label)
    m = need(phone, SINGLE, at, f'{label}: /data is not one FW89 volume after the restart', 5)
    if int(m[1]) * int(m[2]) != kib:
        raise Failed(f'{label}: /data has {int(m[1]) * int(m[2])} KiB, not the {kib} chosen')
    check_store(phone, at, label)
    if re.search(STOCK, phone.log()[at:]):
        raise Failed(f'{label}: the stock FFS still mounts')
    print(f'{label}: erased, /data one FW89 volume after a restart', flush=True)


# D155: enough for the first blocks of an empty volume, which are the ones that go, to be used.
FILES = [(f'/data/resize/f{i}', 700000 + 1237 * i, 11 + i) for i in range(12)]


def files(phone, what, label):
    # On a screen gone dark meanwhile the next key would only light it.
    if not phone.command('powerd set backlight 600', rb'powerd: set 0'):
        raise Failed(f'{label}: powerd did not take a 600 s backlight')
    for path, size, seed in FILES:
        if not phone.command(f'fs {what} {path} {size} {seed}', rb'fs: %s %s (?:\d+ )?ok' %
                             (what.encode(), path.encode()), 90):
            raise Failed(f'{label}: fs {what} {path}')
    print(f'{label}: {len(FILES)} files: {what} ok', flush=True)


def resize(phone, label, key, times=1, reset_at=0):
    """Settings > Storage > Drive sizes, the row above Erase drives. With RESET_AT, a reset once that
    many blocks were moved."""
    start = len(phone.log())
    for k in ['center', 'hash', '6', 'up', 'up', 'center']:
        press(phone, k)
    last = need(phone, SIZES, start, f'{label}: Drive sizes did not show the sizes', 20)
    for _ in range(times):
        press(phone, key)
        last = need(phone, SIZES, last.end(), f'{label}: the size did not change', 10)
    press(phone, 'center')
    need(phone, PROMPT.replace(b'drive_', b'resize_') + rb'confirm', start, f'{label}: no confirmation', 20)
    press(phone, 'kp_divide')
    if reset_at:
        need(phone, rb'ui: storage progress move [%d-9]/\d+' % reset_at, start,
             f'{label}: no block moved', 300)
    else:
        done = need(phone, rb'ui: storage format (-?\d+)', start, f'{label}: it never ended', 900)
        if done[1] != b'0':
            raise Failed(f'{label}: the resize returned {done[1].decode()}')
        need(phone, rb'data: resized from 0x[0-9a-f]+ to 0x[0-9a-f]+, \d+ blocks: 0', start,
             f'{label}: no "data: resized" line', 5)
        phone.shot(f'{label}-done')
    at = len(phone.log())
    emu_ok('mon', phone.name, 'system_reset')
    booted(phone, at, label)
    m = need(phone, SINGLE, at, f'{label}: /data is not one FW89 volume after the restart', 5)
    if re.search(rb'READ ONLY|damaged', phone.log()[at:]):
        raise Failed(f'{label}: /data is damaged')
    if not reset_at and int(m[1]) * int(m[2]) != int(last[2]):
        raise Failed(f'{label}: /data has {int(m[1]) * int(m[2])} KiB, not the {int(last[2])} chosen')
    check_store(phone, at, label)
    files(phone, 'check', label)
    print(f'{label}: the border is at {phone.border:#x}, every file is there', flush=True)


def stock_sizes(phone):
    # Cancel leaves the row selected.
    keys = ['center', 'hash', '6', 'up', 'up']
    for up, question in ((None, rb'resize_none'), ('down', rb'drive_replace')) * 2:
        start = len(phone.log())
        for key in keys + ([up] if up else []) + ['center']:
            press(phone, key)
        need(phone, rb'ui: storage settings\.' + question, start, f'sizes: no {question.decode()}', 20)
        press(phone, 'soft_right')
        need(phone, rb'ui: storage cancelled', start, 'sizes: the screen did not close', 20)
        keys = ['up'] if up else []
    if not phone.command('erase-delay 0', rb'erase-delay: 0 ms'):
        raise Failed('sizes: the phone no longer answers')
    print('sizes: Drive sizes and Erase drives open with the stock\'s volumes', flush=True)


# Installed past the smallest apps area, as by the user: a smaller area must move them. (The S68's
# stock volumes leave no room there: its border is at the usual place already.)
ABOVE = ('world_time.elf', 'calculator.elf')


def put_above(flash, folder, elf, start, size, block):
    """ABOVE's packages of FOLDER, linked to core ELF, at CPU address START of the flash image."""
    sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/appstore')]
    import appstore
    version = re.search(r'FW89_API_VERSION_MAJOR (\d+).*?FW89_API_VERSION_MINOR (\d+)',
                        (ROOT / 'sdk/include/fw89/version.h').read_text(), re.S)
    data = bytearray(b'\xff' * size)
    appstore.install(data, start, [(start, size, block, False)],
                     appstore.core_description(elf, f'{version[1]}.{version[2]}'),
                     [folder / 'packages' / name for name in ABOVE])
    at = start - 0xA0000000
    flash[at:at + size] = data


def usual_border(board):
    m = json.loads((ROOT / 'build' / f'{board}-debug/gen/flashmap.json').read_bytes())
    return next(r['start'] for r in m['flash']['region'] if r['kind'] == 'data')


def install(board, base, out):
    """Overlay just the installed firmware and preserve the stock filesystems."""
    sys.path.insert(0, str(ROOT / 'tools'))
    import stock_resources as stock
    folder = ROOT / 'build' / f'{board}-debug'
    m = json.loads((folder / 'gen/flashmap.json').read_bytes())
    flash = bytearray(Path(base).read_bytes())
    img = (folder / f'fw89-{board}.img').read_bytes()
    stock.check_map(board, m)
    stock.check_base(board, flash, m)
    data = stock.install_bytes(img, m)
    if not stock.embedded(img, board, m):
        raise Failed(f'{board}: the image carries no stock data (D124): build it with FW89_FULLFLASH_{board.upper()}')
    flash[stock.ENTRY:stock.ENTRY + len(data)] = data
    # The apps area with the default packages, as the flasher writes it.
    import fw89
    packages = [p for p in fw89.default_packages(board, True) if Path(p).name not in ABOVE]
    files = fw89.write_apps_image(m, folder / f'fw89-{board}.img', str(out / 'apps{n}.bin'),
                                  bytes(flash), packages)
    for start, apps, _ in files:
        at = start - m['flash']['base']
        flash[at:at + len(apps)] = apps
    put_above(flash, fw89.out_dir(fw89.image_for(board), True), folder / f'fw89-{board}.elf',
              usual_border(board), 0x200000, m['flash']['block'])
    path = out / 'flash.bin'
    path.write_bytes(flash)
    return path


FLASH_WRITE = re.compile(r'(?:program word [0-9A-F]+ to|write to buffer at page|erase sector) ([0-9A-F]{8})')
FLASH_REFUSED = re.compile(r'PPB|lock register|password|invalid DYB| ignored')


def check_protection(phone, base):
    """The flash's trace, start by start, against the borders the phone named."""
    m = json.loads((ROOT / 'build' / f'{phone.board}-debug/gen/flashmap.json').read_bytes())
    at = m['flash']['base']
    regions = {r['name']: range(r['start'] - at, r['start'] - at + r['size'])
               for r in m['flash']['region']}
    kept = {n: regions[n] for n in ('BCORE', 'EELITE', 'EEFULL')}
    data_end = next(r['start'] + r['size'] for r in m['flash']['region'] if r['kind'] == 'data') - at
    apps = next(regions[r['name']].start for r in m['flash']['region'] if r['kind'] == 'apps')
    stock = set(dyb_sectors([(v['name'], v['start'] - at, v['size']) for v in m['stock_ffs']]))
    borders = [int(b[1], 16) - at for b in re.finditer(BORDER, phone.log())]
    mounts = [b'sieffs' in v[0] for v in re.finditer(STOCK + b'|' + SINGLE, phone.log())]
    ends = {int(b[1], 16) - at for b in re.finditer(rb'(?:apps area up to|resized from 0x[0-9a-f]+ to|'
                                                    rb'one empty volume of \d+ blocks at) 0x([0-9a-f]+)', phone.log())}
    if len(borders) != len(mounts):
        raise Failed(f'protection: {len(borders)} borders for {len(mounts)} mounts')

    def disk(border):
        return set(dyb_sectors([('disk', border, data_end - border)]))

    starts, opened, single, writes = [], set(), None, 0
    with (phone.dir / 'trace.log').open(errors='replace') as trace:
        for line in trace:
            if line.startswith('CPU Reset'):
                starts.append(opened)
                opened, single = set(), None
            if '[FLASH' not in line:
                continue
            if d := DYB_WRITE.search(line.rstrip()):
                sector, clear = int(d[3], 16), d[4] == 'unprotected'
                if sector != amd_sector(sector) or not (apps <= sector < data_end or
                                                        sector in regions['EXIT']):
                    raise Failed(f'protection: {line.strip()}')
                opened = opened | {sector} if clear else opened - {sector}
            elif FLASH_REFUSED.search(line):
                raise Failed(f'protection: {line.strip()}')
            elif w := FLASH_WRITE.search(line):
                addr, writes = int(w[1], 16), writes + 1
                if amd_sector(addr) not in opened:
                    raise Failed(f'protection: {line.strip()} in a protected sector')
    starts = [s for s in starts + [opened] if s]
    if len(starts) != len(borders):
        raise Failed(f'protection: {len(starts)} starts with sectors unprotected, not {len(borders)}')
    for i, (left, border, own) in enumerate(zip(starts, borders, mounts)):
        # What is unprotected when the start ends: its own disk, or that of the change made in it.
        allowed = [disk(b) for b in ends | {border}] if own or left != stock else [stock]
        if left not in allowed:
            raise Failed(f'protection: start {i}: {len(left)} sectors unprotected, e.g. '
                         f'{min(left):08x}-{max(left):08x}, with the border at {border:08x}')
    after = (phone.dir / 'flash.bin').read_bytes()
    before = Path(base).read_bytes()
    for name, r in kept.items():
        if before[r.start:r.stop] != after[r.start:r.stop]:
            raise Failed(f'protection: {name} changed')
    print(f'protection: {len(starts)} starts, {writes} writes, {", ".join(map(str, map(len, starts)))} '
          f'sectors unprotected; {", ".join(kept)} unchanged', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: erase-drives-<board>)')
    p.add_argument('--part', choices=['erase', 'resize', 'stock'],
                   help='only this part (default: erase and resize)')
    p.add_argument('--spansion', action='store_true', help='AMD flash, every sector protected (S75, C81)')
    p.add_argument('--intel-pair', action='store_true', help='two Intel dies (S68)')
    p.add_argument('--no-build', action='store_true', help='use the existing debug image')
    p.add_argument('--shots', default=str(ROOT / 'tmp/erase-drives-shots'), help='screenshots')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'erase_drives_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    name = a.name or f'erase-drives-{a.board}'
    failures = []
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = install(a.board, Path(base).resolve(), Path(tmp))
        phone = Phone(name, a.board, Path(a.shots))
        phone.usual = usual_border(a.board)
        device = f'siemens-{a.board}' + ('+spansion-dyb' if a.spansion else '+intel-pair' if a.intel_pair else '')
        run(EMU + ['start', name, '--device', device, '--flash', flash, '--serial'] +
            (['--rw', '--trace', 'FLASH*'] if a.spansion else []))
        try:
            booted(phone, 0, 'boot')
            need(phone, STOCK, 0, 'stock: the phone\'s FFS did not mount', 5)
            phone.store = need(phone, STORE, 0, 'packages: no store mount line', 60).groups()
            phone.border = border_at(phone, 0, 'stock')
            if int(phone.store[0]) == 0:
                raise Failed('packages: the default packages are not installed')
            if a.intel_pair and phone.border != 0xA1C00000:
                raise Failed(f'stock: the apps area ends at {phone.border:08x}, not at the stock\'s volumes')
            print(f'packages: {int(phone.store[0])} modules installed', flush=True)
            print('stock: /data /cache /config are the phone\'s FFS', flush=True)
            if a.part == 'stock':
                stock_sizes(phone)
            elif a.part != 'resize':
                cancel(phone)
                erase(phone, 'erase', ['center'], 'right', 20)
                cut(phone, full_path())
            if a.part != 'stock':
                erase(phone, 'resize-erase' if a.part == 'resize' else 'again', full_path(), 'left', 20)
            if a.part not in ('erase', 'stock'):
                smallest = phone.border
                files(phone, 'write', 'resize')
                resize(phone, 'resize-cut', 'right', reset_at=3)
                steps = [('resize-apps', 'right'), ('resize-files', 'left')]
                for label, key in steps if phone.border == smallest else steps[::-1]:
                    resize(phone, label, key)
        except Failed as e:
            failures.append(str(e))
            phone.shot('failed')
            print(phone.log()[-1500:].decode(errors='replace'), flush=True)
        finally:
            emu_ok('stop', name)
        if a.spansion and not failures:
            try:
                check_protection(phone, flash)
            except Failed as e:
                failures.append(str(e))
    crash = CRASH.search(phone.log())
    if crash:
        failures.append(f'{crash.group(0).decode()} on the console')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: erase-drives')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
