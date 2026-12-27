#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A busy thread filling /data does not starve powerd's heartbeat (D127), in the emulator.

On a copy of the user's fullflash, with its stock FFS kept (nearly full on the owner's phones):
  SGOLD2 (el71, s75, s68): the debug image installed; from the console, at the UI's priority
           ("fw89 fs -p 100"), "fw89 fs fill" until /data refuses a file, then a file larger
           than /data takes, then that one removed; "fw89 wdt" gives each watchdog client's
           longest gap between heartbeats, and powerd's must stay under POWERD_GAP_MS.
  s66:     the release image packaged in (tools/sgold/full.py); an OBEX push larger than /data
           over the cable, which obexd (priority 100) writes until /data refuses it; then a key
           still answers.
  --own:   (SGOLD2) the same on FW89's own drive (Erase drives makes it) instead of the stock's
           volumes, OWN_FREE short of full from the start: more pieces than the index had room for
           at its default size, so the drive must mount, and take files until under a megabyte is
           free.
The SGOLD2 phones show the notice about a nearly full /data once, then switch off from the Phone menu with /data still full, which must be done
within OFF_S. Every board fails on any "wdt:" line that reports a missed heartbeat, a late lease
or a lapsed one: any of them ends in a switch-off. Waits are in phone time (the STM), the OBEX replies' too:
near the end of /data's space one request waits for up to 40 s of it on sieffs's reclaims.

  test/emu/disk_fill_test.py --board el71|s75|s68|c81|s66 [--own] [--name N] [--no-build]
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import obex_test  # noqa: E402
import ramboot_test as rt  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

ROOT = rt.ROOT
EMU = rt.EMU
WDT_BAD = re.compile(rb'wdt: [^\r\n]*(missed|late|ran out)[^\r\n]*')
CLIENT = re.compile(r'wdt: (\S+) longest (\d+) of (\d+)')
# powerd's loop wakes at least every 500 ms (LOOP_MS); its timeout is 10 s.
POWERD_GAP_MS = 2500
OFF_S = 35         # powerd's two limits of 12 s, the UI's 2 s and power_off()
FILL_S = 900       # phone seconds for the fill and for the large write
FILL_FILES = 4000  # of 64 KiB: more than any phone's /data takes
PUSH_BYTES = 4 << 20
NOTICE_S = 90      # the UI looks once a minute
OWN_FREE = 4 << 20
# The UI's and the console's level: "fw89 fs" runs at 80 unless told (data_test.c, D127).
FILL_PRIORITY = 100
PUSH_NAME = 'fw89-disk-fill.bin'


def log_of(name):
    p = ROOT / 'build/run' / name / 'serial.log'
    return p.read_bytes() if p.exists() else b''


def wait_log(name, pattern, start, timeout):
    deadline = emu.PhoneDeadline(name, timeout)
    while not deadline.expired():
        m = re.search(pattern, log_of(name)[start:])
        if m:
            return m
        time.sleep(0.2)
    return None


def switch_off(name, failures):
    start = len(log_of(name))
    clock = emu.PhoneClock(name)
    emu.key(name, 'f4')
    emu.phone_sleep(name, 1)
    emu.key(name, 'kp_enter')
    spent = 0
    while spent < OFF_S:
        # Read before the log: once the phone is off the clock would count the host's time.
        spent = clock.elapsed()
        if b'power: off' in log_of(name)[start:]:
            print(f'off: within {spent:.0f} s', flush=True)
            return
        time.sleep(.3)
    failures.append(f'the phone was not off {OFF_S} s after Switch off')


def low_notice(name, failures):
    """The UI says once that /data is nearly full (ui/sdk/space.c), when the screen is lit."""
    start = emu.PhoneClock(name)
    # The notice may have come during the filling, and the screen gone dark since: a dark screen
    # takes the first key for itself.
    emu.key(name, 'kp_add')
    emu.phone_sleep(name, 5)
    while not (low := re.findall(rb'ui: /data low, (\d+) KiB free', log_of(name))):
        if start.elapsed() > NOTICE_S:
            failures.append(f'no notice about a full /data within {NOTICE_S} s')
            return
        emu.key(name, 'kp_add')  # a volume key: only lights the screen or shows the volume
        emu.phone_sleep(name, 5)
    print(f'notice: at {int(low[0])} KiB free', flush=True)
    if len(low) != 1:
        failures.append(f'the notice about a full /data came {len(low)} times')
    emu.key(name, 'f2')
    emu.phone_sleep(name, 1)


def own_drive(board, flash, tmp):
    """Replaces FLASH's data region with one volume that has OWN_FREE left."""
    sys.path.insert(0, str(ROOT / 'tools'))
    import fw89
    m = json.loads((ROOT / f'build/{board}-debug/gen/flashmap.json').read_text())['flash']
    data = next(r for r in m['region'] if r['kind'] == 'data')
    src = tmp / 'files'
    src.mkdir()
    for i in range((data['size'] * 15 // 16 - OWN_FREE) >> 20):
        (src / f'fill{i}').write_bytes(os.urandom(1 << 20))
    image = fw89.write_data_image(tmp / 'data.img', m['block'], data['size'] // m['block'],
                                  fw89.DATA_LAYOUT[board], src)
    with open(flash, 'r+b') as f:
        f.seek(data['start'] - m['base'])
        f.write(image.read_bytes())


def sgold2(a, base, name, failures):
    from erase_drives_test import Failed, booted, install
    from power_test import Phone

    serial = ROOT / 'build/run' / name / 'serial.log'

    def fs(cmd, pattern, seconds=60):
        mark = len(serial.read_text(errors='replace'))
        if not rt.expect_phone(name, serial, f'fw89 fs -p {FILL_PRIORITY} {cmd}', pattern,
                               failures, seconds):
            return None
        return re.search(pattern, serial.read_text(errors='replace')[mark:])

    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = install(a.board, Path(base).resolve(), Path(tmp))
        if a.own:
            own_drive(a.board, flash, Path(tmp))
        phone = Phone(name, a.board)
        rt.run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', str(flash),
                      '--serial'])
        try:
            booted(phone, 0, 'boot')
            if not phone.command('wdt reset', rb'wdt: reset'):
                failures.append('"fw89 wdt reset" did not answer')
                return
            df = fs('df /data', r'fs: (df avail (\d+)|FAIL[^\r\n]*)\r?\n')
            avail = int(df[2]) if df and df[2] else 0
            fill = fs(f'fill /data/fw89-fill {FILL_FILES} 65536',
                      r'fs: (fill [^\r\n]*|FAIL fill -?\d+)\r?\n', FILL_S)
            done = fs('tree /data/fw89-fill', r'fs: (tree done files \d+ bytes (\d+)|FAIL[^\r\n]*)')
            kib = int(done[2]) // 1024 if done and done[2] else 0
            print(f'fill: {kib} KiB into /data ({avail} KiB free before), then '
                  f'{fill[1] if fill else "no answer"}', flush=True)
            if fill and not re.fullmatch(r'FAIL fill -?28', fill[1]):
                failures.append(f'fill: /data ended with "{fill[1]}", not ENOSPC')
            if a.own:
                left = fs('df /data', r'fs: (df avail (\d+)|FAIL[^\r\n]*)\r?\n')
                if not left or not left[2] or int(left[2]) > 1024:
                    failures.append(f'fill: refused with {left and left[1]} KiB')
            size = (max(avail, kib) + 1024) * 1024
            big = fs(f'write /data/fw89-big.bin {size} 9',
                     r'fs: (write [^\r\n]*|FAIL write -?\d+)\r?\n', FILL_S)
            print(f'big: a {size}-byte file: {big[1] if big else "no answer"}', flush=True)
            fs('rm /data/fw89-big.bin', r'fs: (rm [^\r\n]*|FAIL rm -?\d+)\r?\n', 300)
            out = phone.command('wdt', rb'wdt: done')
            if not out:
                failures.append('"fw89 wdt" did not answer')
                return
            clients = CLIENT.findall(out)
            print('wdt: longest gaps ' + ', '.join(f'{n} {g} of {t} ms' for n, g, t in clients),
                  flush=True)
            gap = next((int(g) for n, g, _ in clients if n == 'powerd'), None)
            if gap is None:
                failures.append('powerd is not a watchdog client')
            elif gap >= POWERD_GAP_MS:
                failures.append(f'powerd went {gap} ms without a heartbeat')
            low_notice(name, failures)
            switch_off(name, failures)
        except Failed as e:
            failures.append(str(e))
        finally:
            rt.emu_ok('stop', name)


def push(name, failures):
    """An OBEX PUT to Data, with no Length, of more than /data takes: (bytes sent, last reply)."""
    port = rt.PhonePort(ROOT / 'build/run' / name / 'serial.pty', name)
    sent, last = 0, None
    try:
        if b'OK' not in port.at('AT^SQWE=3'):
            failures.append('push: AT^SQWE=3 refused')
            return sent, last
        emu.phone_sleep(name, 0.3)
        r = port.obex(obex_test.packet(0x80, bytes([0x10, 0, 0x40, 0x06]) +
                                       obex_test.header(0x46, obex_test.FLEXMEM)))
        if r[0] != 0xA0:
            failures.append(f'push: CONNECT {r.hex()}')
            return sent, last
        chunk = min(int.from_bytes(r[5:7], 'big'), 0x4006) - 16
        port.obex(obex_test.packet(0x85, bytes([2, 0]) + obex_test.header(
            0x01, 'Data'.encode('utf-16-be') + b'\0\0')))
        first = obex_test.header(0x01, PUSH_NAME.encode('utf-16-be') + b'\0\0')
        body = bytes(range(256)) * (chunk // 256 + 1)
        while sent < PUSH_BYTES:
            req = first + obex_test.header(0x48, body[:chunk - len(first)])
            last = port.obex(obex_test.packet(0x02, req))[0]
            sent += chunk - len(first)
            first = b''
            if last != 0x90:
                break
        port.obex(obex_test.packet(0x81))
    except obex_test.Failure as e:
        failures.append(f'push: {e}')
    finally:
        # Also after a failure: the log, where the caller looks for a key, is muted in a session.
        emu.phone_sleep(name, 2.5)
        port.write(b'+++')
        emu.phone_sleep(name, 2.5)
        port.at('AT')
        port.close()
    return sent, last


def sgold(a, base, name, failures):
    from sgold_shell import monitor
    sys.path.insert(0, str(ROOT))
    from tools.sgold.full import package

    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package('s66', Path(base).read_bytes(), image, flash)
        rt.run(EMU + ['start', name, '--device', 'siemens-s66', '--flash', str(flash), '--rw',
                      '--serial', '--sim', 'none'])
        try:
            if not wait_log(name, rb'fw89_main: ui 0', 0, 240):
                failures.append('the UI did not start')
                return
            emu.phone_sleep(name, 5)
            sent, last = push(name, failures)
            what = f'refused with {last:#04x}' if last is not None else 'not answered'
            print(f'push: {what} after {sent} bytes', flush=True)
            if last in (None, 0x90):
                failures.append(f'push: {PUSH_BYTES} bytes were not refused')
            # A press can go unseen while the refused file's records are still being written.
            for _ in range(3):
                emu.phone_sleep(name, 5)
                start = len(log_of(name))
                monitor(name, 'sendkey down 100')
                if wait_log(name, rb'sgold: \w+ release', start, 20):
                    break
            else:
                failures.append('no key release logged after the push: the phone is not running')
        finally:
            rt.emu_ok('stop', name)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81', 's66'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: disk-fill-<board>)')
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--own', action='store_true', help="FW89's own drive, nearly full (SGOLD2)")
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'FAIL {a.board}: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        cmd = ['build', '--board', 'sgold-132x176'] if a.board == 's66' else \
              ['build', '--board', a.board, '--debug']
        subprocess.run([sys.executable, str(ROOT / 'tools/fw89.py'), *cmd], cwd=ROOT, check=True)
    name = a.name or f'disk-fill-{a.board}'
    failures = []
    (sgold if a.board == 's66' else sgold2)(a, base, name, failures)
    for m in WDT_BAD.finditer(log_of(name)):
        failures.append(m.group(0).decode(errors='replace'))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: disk-fill')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
