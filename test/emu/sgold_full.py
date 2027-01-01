#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the S66 application image on a disposable copy of the Cingular control."""
import argparse
import filecmp
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from PIL import Image

from sgold_shell import default_apps, Console, EMU, FAULT, ROOT, WINDOW_S, monitor, require, run, wait, wadog_intervals
import stock_light  # noqa: E402  (on the path through sgold_shell)

sys.path.insert(0, str(ROOT))
from tools.sgold import audio, contract  # noqa: E402
from tools.sgold.flasher import prepare  # noqa: E402
from tools.sgold.layout_plan import EXIT, MAX_RANGES, PARTS, SECTOR, blocks  # noqa: E402
from tools.fw89 import build_mksieffs  # noqa: E402
from tools.sgold.full import package, validate  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

# Hashes only. Never publish the control or images of its contents.
SCREENS = {
    'home': '1751ce1e3121be999d756279454e642f7408d7ac1aa9a7c30c0851dd4cb109a5',
    'menu': '927940d470476048b827ac3b0d5e6ba35f960f1b2696caf4aff6d4b2d1f24cc8',
    'music': '402ef06d347977ee7210230416a3a97535f9613d33fa632fd33ccd0bbeebcea6',
    'files': '6189ff135e24cb41b4b0b748cf199e76d8037857e1c8aff8ea70bcf4afea5c58',
    'apps': '8fc5d03db0a7280673eeb46258e0e5f9787e3552f03a29c7b280889db6c6233d',
    'terminal': '2cc231ceaba0499829164752b06df2609df36eec404aea06c4a6400eca58f80a',
    'settings': 'e6392406900d270c65f617d55f37adb5b6a23f542cf770bfc5ab6f8383de0b7b',
    'stock': '11f634590928b249c2e3edf1c5277887bdde9bb3cd8a9ea5c7e7fbe532c27799',
    'picture': '327d7d47fdb7d70d0f792b0c92d7765a5a79e3b317c5f79b76d7937dea0bd16f',
    'fullscreen': '3778d133921e98927fbcc6b721d13f209e90614e68b293a2319cc26838d8cd54',
    'options': 'ed615ddff1cb31fe95f886879d245478f5c6f93a41bcacc83115a41584ce443d',
    'archive': 'a659f0916b4e1e38c7010edd1161107368696a7fd4f9ac9f4c2944b6e4d0cbfa',
    'opened': '4802dd5a20d113f02b8df4ebac08b6aabfb9faa7ad338c86f93f36fe1bf6a51a',
    'unzipped': 'd038d91ab60af014e7ba260b179dca0f24dd80b24852e2394d98bd29e0708b17',
    'midlet': '600b3e7152e42feef7faa3fad8ac1485899ec81b7be557f81a2ef011973e911a',
    'dial': '14e8b67ae4dcd80277cc5d9fff7b3eb4a27c8c5eb85f547d948bcc47e8ca8ef4',
    'end-menu': '46749feb7deded944347cbb3157e428276f23877a34e997c4e1089b38761a5b5',
    'players': '7ef2969f27986b17fb884e876e4eb96c38ec1e76b032cfcf39a69eb517c3e4ab',
}
RAM_SCREENS = {
    'stock': '75e2e549367b3b8a69c95ef9e3c91b258e595f0e2a1ccbd6baa88f95313615f5',  # fw89var's item count
    'options': 'e8a971e9d9ec92f247c41cf71b94fcce30bf06d102e5d205aea561a9649f10df',
    'files': 'a3396d8e9f6b01f2c1920296c409629e5642516e076a8d5c0bab7a1145354cf5',  # no Apps drive
    'music': '402ef06d347977ee7210230416a3a97535f9613d33fa632fd33ccd0bbeebcea6',
    'fast': '36892dbbb587bc8d9757bb0d24322a3a80c3746422d45ff0b33ddaed788bc4a9',
    'power': '74cce5cb6d97c7f97b770f66429c1ddbe451821303b14050372fc2c179818fc6',
    'home': 'd2bc7567973609e6492bffb21c11f3c3794f81fdaea7380a41f266cdf68b75a2',
    'menu': '4115cbaeb93e862f75cf7d3e70d8885aafca0171e85e85f03e3ddfd4532bb00a',
    'settings': '1f9d8222f1b92c3f37ab97991f8efa99af32daabc229aca29dc0e57304cd7901',
}
# The launcher's slots (ui/appmgr/appmgr.c grid, menu_key): 7 Apps, 8 Music, 0 Files, # Settings.
KEYS = {'terminal': 'kp_multiply up up up kp_enter', 'apps': '7', 'music': '8', 'files': '0',
        'settings': 'kp_divide'}
# Skip the clock, date, the blinking terminal cursor and Phone's free space, which changes with
# the logs written, and how much of Apps the packages take.
RECORD = False
REGIONS = {'home': (0, 94, 132, 176), 'terminal': (0, 0, 132, 15), 'settings': (0, 16, 132, 110),
           'files': (0, 64, 132, 142), 'end-menu': (0, 100, 132, 176)}


def but_exit(flash):
    """The flash without the stock's EXIT, where every start may add records (D101)."""
    start, end = EXIT
    return flash[:start] + flash[end:]


def check_ram_clock(log, trace):
    checks = re.findall(r'imgcheck: ([ab]) ok, (\d+) pages \((\d+) bytes\) in \d+ us at (\d+) MHz', log)
    require(len(checks) == 2 and checks[0][1:3] == checks[1][1:3] and
            [(row[0], row[3]) for row in checks] == [('a', '26'), ('b', '104')],
            f'wrong clock or CRC checks: {checks}')
    tick = re.search(r'tick: GPTU0 (\d+) Hz against the STM', log)
    # tick_due() uses elapsed STM time. An early overflow can cost one
    # extra IRQ without losing a tick. Match sgold_nsh.py's S66 bounds.
    irqs = re.search(r'tick: 100 ticks in (\d+) GPTU0 interrupts', log)
    require(tick and abs(int(tick[1]) - 26000000) <= 520000, 'GPTU0 frequency')
    require(irqs and abs(int(irqs[1]) - 100) <= 3, 'expected about 100 IRQs per 100 ticks')

    writes = re.findall(r'\[(?:EBU|CGU|SCU)\] WRITE\[4\] (\w+): (\w+) .*?PC: (\w+)', trace)
    # The early ID probe also uses a protected alias. Select the final switch.
    addresses = {'F00000E0', 'F0000120', 'F00000A0', 'F0000080', 'F0000040', 'F0000048',
                 'F0000088', 'F00000C8', 'F0000050', 'F0000060', 'F4400044'}
    first_cgu = min(i for i, (addr, val, _) in enumerate(writes)
                    if addr == 'F45000A0' and val == '01070000')
    start = max(i for i, (addr, val, _) in enumerate(writes[:first_cgu])
                if addr == 'F00000E0' and val == '80520637')
    # Later BUSCON4 writes are the NOR driver lifting write protection for one store.
    bus = [(a, v, pc) for i, (a, v, pc) in enumerate(writes[start:], start)
           if (a in addresses or a.startswith('F45000A')) and (a != 'F00000E0' or i == start)]
    # SDRMREF0's 0A00 are status bits, written back as they were read. CGU_CON2's bit 24 is CLK32,
    # which the card's bridge switches whenever it wakes and sleeps (doc/hw/sgold-s66-card.md
    # facts 39-40).
    def settled(seq):
        out, last = [], {}
        for addr, val in seq:
            if addr == 'F0000040':
                val = f'{int(val, 16) & ~0xA00:08X}'
            if addr == 'F45000AC':
                val = f'{int(val, 16) & ~(1 << 24):08X}'
            if addr != 'F45000AC' or last.get(addr) != val:
                out.append((addr, val))
            last[addr] = val
        return out

    expected = [('F00000E0', '80520637'), ('F0000120', 'FFFFFFFF'),
                ('F00000A0', 'A0000011'), ('F0000080', 'A0000010'),
                ('F0000040', '00001A06'), ('F0000040', '00000A06'),
                ('F45000A0', '01070000'), ('F45000A0', '00030000'),
                ('F45000A0', '00030001'), ('F45000A0', '00030101'),
                ('F45000AC', '20000000'), ('F45000AC', '20000002'),
                ('F45000AC', '20000102'), ('F45000A8', '00200000'),
                ('F45000A8', '00200002'), ('F45000A8', '00220002'),
                ('F45000AC', '2000C102'), ('F45000AC', '2000C122'),
                ('F45000AC', '2000E122'), ('F4400044', '000000F1'),
                ('F0000040', '00000E06'), ('F0000040', '00000A06')]
    settings = [('F45000AC', value) for value in ('2100F122', '2100F322', '2100F122', '2100E122')]
    enter = [('F45000A4', '22000812'), ('F45000A0', '00030505'), ('F45000A8', '00420002')]
    leave = [('F45000A8', '00220002'), ('F45000A0', '00030101'), ('F45000A4', '22000012')]
    require(settled((a, v) for a, v, _ in bus) ==
            settled(expected + enter + leave + settings) and
            all(0x80000 <= int(pc, 16) < 0x98000 for _, _, pc in bus[:len(expected)]),
            f'unexpected S66 clock path: {bus}')


def switched_off(name, timeout=20):
    """The emulated D1094 cuts the power at POWER.POWEROFF, before FW89 can log it."""
    pid = int((ROOT / 'build/run' / name / 'pid').read_text())
    deadline = emu.PhoneDeadline(name, timeout)
    while not deadline.expired():
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return
        time.sleep(.1)
    raise ValueError('the emulator kept running after the switch-off request')


def exercise(name, flash, ram=None):
    con = Console(name)
    path = con.log.parent

    screens = {**SCREENS, **RAM_SCREENS} if ram else SCREENS
    # In the RAM image the Settings region ends above the Date and time row's clock, and the drives'
    # begins below the cache's free space.
    regions = {**REGIONS, 'settings': (0, 16, 132, 84), 'files': (0, 68, 132, 176),
               'power': (0, 120, 132, 176)} if ram else REGIONS

    def powered_off():
        # The PMIC cuts the power on the request, before the line after it leaves the UART.
        wait(con, 'power: off')
        deadline = emu.PhoneDeadline(name, 10)
        while not re.search(r'\(PMIC_POWER\): .*POWEROFF', (path / 'trace.log').read_text(errors='replace')):
            require(not deadline.expired(), 'no PMIC power-off request')
            time.sleep(.2)
        require('switch-off request failed' not in con.text(), 'PMIC switch-off request failed')

    def screen(label):
        out = path / (label + '.png')
        deadline = emu.PhoneDeadline(name, (90 if label == 'midlet' else 12))
        while True:
            require(not re.search(FAULT, con.text()), con.text()[-400:])
            subprocess.run([*EMU, 'shot', name, out], check=True, stdout=subprocess.DEVNULL)
            with Image.open(out) as im:
                require(im.size == (132, 176), 'wrong panel dimensions')
                region = im.convert('RGB').crop(regions.get(label, (0, 16, 132, 176)))
            digest = hashlib.sha256(region.tobytes()).hexdigest()
            if digest == screens.get(label):
                return
            if RECORD and deadline.expired():
                # --record: the screen is kept as <label>-<n>.png with its digest, to review.
                n = len(list(path.glob(f'{label}-*.png')))
                shutil.copyfile(out, path / f'{label}-{n}.png')
                print(f'record {label} {digest} {label}-{n}.png', flush=True)
                return
            require(not deadline.expired(), f'{label}: got {digest}, see {out}')
            time.sleep(.4)

    def press(key, count=1, ms=100):
        for _ in range(count):
            before = len(con.text())
            monitor(name, f'sendkey {key} {ms}')
            wait(con, r'sgold: \w+ release', before)
            emu.phone_sleep(name, .35 if ram else .2)

    def files():
        press('kp_enter')
        screen('stock')
        press('down', 4)  # Pictures follows Animations, fw89var, Java and Misc (D113).
        press('kp_enter', 3)
        screen('picture')
        press('kp_divide')
        screen('fullscreen')
        press('kp_divide')
        screen('picture')
        press('f2')
        press('f1')
        screen('options')
        press('f2')
        press('1', ms=900)  # Extra
        press('down', 2)  # Create ZIP
        press('kp_enter')
        press('kp_enter', 2)  # the compression and the name that are offered
        screen('archive')
        press('f2')
        press('down')
        press('kp_enter')
        screen('opened')
        press('f1', 2)  # Unzip all
        press('f1')  # into the picture's folder
        screen('unzipped')
        press('f2', 2)
        press('up')
        press('kp_enter')
        screen('picture')

    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
        '--battery', '3900', '--sim', 'none',
        '--trace-io', 'GPIO,PMIC,EBU,CGU,SCU' if ram else 'GPIO,PMIC',
        '--trace-time', *(['--wait-serial'] if ram else []))
    try:
        if ram:
            from ramboot_test import boot
            errors = []
            boot(name, ram, 921600, 'fw89_main: ui 0|PANIC|Assertion failed', 180, errors)
            require(not errors, str(errors))
            emu.phone_sleep(name, 2)
            require(not re.search(r'fw89_main: (powerd|telephony) ', con.text()),
                    'unexpected hardware service')
        else:
            wait(con, 'input: END released')
            wait(con, 'fw89_main: ui 0')
            wait(con, 'light: read 07=0d 12=40 13=40 14=20')
        log = con.text()
        for marker in (('board=s66 hwid=333 cpu=104 os=nuttx ram-boot (full, SieFFS) ram=8M',
                        'fw89_main: bus OK',
                        'fw89_main: javad 0', 'fw89_main: mediad 0',
                        'fw89_main: dsp deferred', 'fw89_main: audiod 0',
                        'light: on 07=0d 12=40 13=40 14=20') if ram else ('board=s66 hwid=333 cpu=104 os=nuttx (full, SieFFS) ram=8M',
                       'FIQ selftest OK', 'fw89_main: javad 0', 'fw89_main: mediad 0',
                       'fw89_main: audiod 0',
                       'fw89_main: bus OK', 'fw89_main: powerd 0',
                       'sgold: DSP mask 0602 accepted 20 records, branch 0020, stream 63b53f6e', 'fw89_main: dsp 0',
                       'light: read 07=0d 12=40 13=40 14=20')):
            require(marker in log, f'missing {marker}')
        # The test's explicit 3900 mV through this phone's EELITE calibration, above the low
        # alert, whose dialog would take the keys.
        battery = re.search(r'powerd: S66 battery mv=(\d+) percent=\d+', log)
        require(ram or (battery and 3744 <= int(battery.group(1)) <= 3824),
                f'S66 battery reading: {battery.group(0) if battery else "none"}')
        # The emulator seeds a running, valid counter at its first start (doc/hw/rtc.md fact 12).
        require(re.search(r'rtc: 32 kHz clock (started|running), time ok', log),
                'RTC not started or its time not read')
        # The emulated S1D13716 has no card controller: no command ends, so no card.
        require(re.search(r'card: CMD0 0+ -> -19 ', log) and 'storaged: no card' in log,
                'expected the S66 card driver to find no card controller')
        mounts = re.findall(r'(\d+) records, 0 repaired\s+'
                            r'sieffs: (\S+) object check, 0 mended\s+'
                            r'sgold: (/\S+) mounted', log)
        require(mounts == [('21102', 'FFS', '/data'), ('156', 'FFS_B', '/cache'),
                           ('1572', 'FFS_C', '/config')] and 'in RAM' not in log,
                f'unexpected mounts {mounts}')
        screen('home')
        if ram:
            press('kp_enter')
            screen('menu')
            press('kp_divide')  # # opens the grid's last slot, Settings
            screen('settings')
            press('down', 3)  # Processor
            press('kp_enter')
            press('up')
            press('kp_enter')  # 208 MHz, no confirmation; saved, so Files shows less free
            screen('fast')
            press('f4')
            screen('home')
        apps = ('music', 'files', 'settings') if ram else (
            'music', 'files', 'apps', 'terminal', 'settings')
        for i, app in enumerate(apps):
            print(f'app {app}', flush=True)
            press('kp_enter')
            if not ram and not i:
                screen('menu')
            # The 3x4 grid opens each app on its keypad key; it keeps the last focus.
            for key in KEYS[app].split():
                press(key)
            screen('fast' if ram and app == 'settings' else app)
            if ram and app == 'settings':
                for direction in ('down', 'down', 'down', 'up', 'up'):
                    press(direction)
                    press('kp_enter')
            if app == 'files':
                files()
            if app == 'apps':
                press('down', 13)  # OceanBattle
                press('kp_enter')
                screen('midlet')
                press('kp_enter')
                screen('players')
            press('f4')
            screen('home')
        require(ram or 'javad: hidden' in con.text(), 'Java surface still visible')
        if not ram:
            # powerd's timeout turns the light off; the next key only lights it (doc/powerd.md).
            require(re.search(r'powerd: screen on level=[1-5]', con.text()), 'backlight never lit')
            wait(con, r'powerd: screen off level=0', len(con.text()), timeout=90)
            woke = len(con.text())
            press('down')
            wait(con, r'powerd: screen on level=[1-5]', woke)
            screen('home')
            press('1')
            screen('dial')  # no Call without GSM
            press('f4')
            screen('home')
        press('f4')
        if not ram:
            screen('end-menu')  # Restart, GSM
        if ram:
            screen('power')  # the Phone menu
            press('f2')
            screen('home')
            wait(con, 'light: off 07=09', len(con.text()), timeout=60)
            press('down')
            screen('home')
            require('ui: sync' not in con.text(), 'shutdown on cancel')
            press('f4')
            screen('power')
            press('kp_enter')
            powered_off()  # the emulator then waits for the next cable boot instead of exiting
            require('ui: sync' in con.text(), 'missing RAM shutdown sync')
        else:
            press('kp_enter')
            powered_off()
            switched_off(name)
            require(re.search(r'powerd: radio off 0 in \d+ ms[^\x00]*powerd: sync', con.text()),
                    'missing sync, or the radio was not off before it')
    finally:
        run(*EMU, 'stop', name)
    trace = (path / 'trace.log').read_text(errors='replace')
    gaps = wadog_intervals(trace)
    require(sum(gaps) > (60 if ram else 30) and min(gaps) >= WINDOW_S[0] and max(gaps) <= WINDOW_S[1],
            f'watchdog lease or timing: {gaps[:4]}')
    writes = re.findall(r'\[PMIC\] WRITE\[1\] ([0-9A-F]{2}: [0-9A-F]{2})', trace)
    if ram:
        from sgold_nsh import check_s66_ram_light, without_start_image
        log = con.text()
        require('S66 keys poll' in log and 'S66 keys recovered' not in log,
                'expected real keypad interrupts throughout normal operation')
        require(re.search(r'S66 keys poll .*irq=[1-9]\d*', log),
                'keypad interrupt counter did not advance')
        require('sgold: DSP mask' not in log.split('fw89_main: ui 0')[0],
                'audio hardware started before UI was ready')
        check_ram_clock(log, trace)
        require(writes[-1:] == ['0E: 14'] and writes.count('0E: 14') == 1,
                f'expected one final POWER request: {writes[-4:]}')
        # The MIDlet's MIDI powers the audio codec (PMIC 0x42-0x5C); only light registers count.
        light = re.sub(r'.*\[PMIC\] WRITE\[1\] (?!0[7C]|1[234])[0-9A-F]{2}: .*\n?', '',
                       without_start_image(trace))
        check_s66_ram_light(light, start_image=False)
    else:
        require(writes[-1:] == ['0E: 14'], f'no power-off request: {writes[-4:]}')
        # The stock's path (doc/hw/backlight.md facts 3, 8): master, VBOOST_EN, both sinks.
        light = stock_light.classify(stock_light.parse(trace))
        require(light and (light['boost'], light['level'], light['control_before'],
                           light['keypad_follows']) == ('vboost', 0x40, 0x20, True),
                f'light path differs from the stock: {light}')
        lit = writes.index('07: 0D')
        off = writes.index('07: 09', lit)
        require(writes[off - 2:off] == ['12: 00', '13: 00'] and writes.index('07: 0D', off),
                f'no idle light-off and wake: {writes[lit:lit + 12]}')
    print(f'app watchdog {sum(gaps):.1f}s, longest gap {max(gaps):.3f}s')


STAMP = r'\d{4}-\d\d-\d\d \d\d:\d\d:\d\d up=\d+\.\d{3} '
# What FW89 wrote at /data's top before D113 (all of it now under /data/fw89var).
OLD_PLACES = re.compile(r'/(logs|settings|apps|cache|media|telephony|sms|rate|stress|rww\.bin|'
                        r'fw89-test\.cfg|powerd-test\.cfg|powerd-charge(\.old)?\.log|'
                        r'\.offline-charge|\.restart)(/|$)')


def ffs(flash, volume, *command, write=False):
    """sieffsimg (fw89.py's mksieffs) on a stock volume of an S66 flash copy, read-only unless `write`."""
    runs = next(part[4] for part in PARTS if part[0] == volume)
    offsets = list(blocks(*runs))
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        table = Path(tmp) / 'map'
        table.write_text(''.join(f'{b:x}\n' for b in offsets))
        env = {k: v for k, v in os.environ.items() if not k.startswith('SIEFFSIMG_')}
        new = Path(tmp) / 'new.bin'  # an edited SGOLD image is another file
        env.update(SIEFFSIMG_MAP=str(table), **({'SIEFFSIMG_SGOLD_OUT': str(new)} if write else {'SIEFFSIMG_RO': '1'}))
        out = Path(tmp) / 'out'
        args = [str(a) for a in command] + ([str(out)] if command[0] == 'get' else [])
        result = subprocess.run([build_mksieffs(), flash, '0', str(SECTOR), str(len(offsets)),
                                 'SGOLD', volume, '1024', *args], env=env, capture_output=True)
        if command[0] == 'get':
            return out.read_text(errors='replace') if result.returncode == 0 else None
        require(result.returncode == 0, f'sieffsimg {volume} {command}: {result.stderr[-300:]}')
        if write:
            shutil.move(new, flash)
        return result.stdout.decode(errors='replace')


def check_files(base, flash, ram):
    """D113 on the S66: the system log is in /data/fw89var/logs with the run's lines, FW89 wrote
    nothing at /data's old places, and /cache and /config hold the stock's files only."""
    dmesg = ffs(flash, 'FFS', 'get', '/fw89var/logs/dmesg.log')
    require(dmesg, 'no /data/fw89var/logs/dmesg.log on the S66')
    lines = [ln for ln in dmesg.split('\n') if re.match(STAMP, ln)]
    wanted = [r'board=s66 hwid=333', r'fw89_main: mediad 0', r'sgold: /data mounted',
              r'ui: sync' if ram else r'powerd: sync']
    if not ram:
        wanted += [r'powerd: S66 battery mv=', r'fw89_main: powerd 0']
    for what in wanted:
        require(any(re.search(STAMP + '.*' + what, ln) for ln in lines),
                f'dmesg.log has no stamped "{what}" ({len(lines)} lines)')
    tree = ffs(flash, 'FFS', 'ls')
    stray = [row.split('\t')[0] for row in tree.splitlines() if OLD_PLACES.match(row.split('\t')[0])]
    require(not stray, f'FW89 files outside /data/fw89var: {stray}')
    for volume in ('FFS_B', 'FFS_C'):
        require(ffs(flash, volume, 'ls') == ffs(base, volume, 'ls'),
                f'{volume} (/cache or /config) changed')
    print(f'app logs: dmesg.log {len(lines)} stamped lines, nothing outside /data/fw89var, '
          '/cache and /config unchanged', flush=True)


def reject_bad_stream(name, base, image, tmp):
    # The stream is the image's own (D111): flip one byte of the embedded copy and re-seal the
    # image. The DSP must stay off and never see a word; storage is independent of it.
    require(audio.embedded(image), 'the image carries no S66 DSP stream')
    edited = bytearray(image)
    start = edited.index(audio.MARKER) + len(audio.MARKER)
    _, lo, hi, _ = audio.PARTS[0]
    edited[start + hi - lo + 7] ^= 1
    body = contract.BODY - contract.START
    image = bytes(edited[:body]) + contract.seal(edited[body:-contract.TAIL])
    flash = tmp / 'unsupported.bin'
    package('s66', base, image, flash)
    con = Console(name)
    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--trace-io', 'DSP,SCU', '--trace-time')
    try:
        wait(con, 'fw89_main: ui 0', timeout=60)
        # platform/dsp/manager.c refuses it: dsp_start() answers -EBADMSG.
        require('fw89_main: dsp -74' in con.text(), 'damaged DSP stream accepted')
        require('sgold: /data mounted' in con.text(), 'storage depends on the DSP stream')
    finally:
        run(*EMU, 'stop', name)
    trace = (con.log.parent / 'trace.log').read_text(errors='replace')
    require('[DSP] WRITE' not in trace, 'DSP writes with an invalid stream')


def check_restored_data(base, image, used, tmp):
    restored = tmp / 'restored-after-run.bin'
    package('s66', base, image, used, restore=restored, after_run=True)
    actual = used.read_bytes()
    expected = bytearray(base)
    expected[0x200000:0x220000] = actual[0x200000:0x220000]  # the stock's EXIT, the crash log
    expected[0x260000:0x800000] = actual[0x260000:0x800000]
    expected[0x1800000:] = actual[0x1800000:]
    require(expected != base, 'no persistent edits')
    require(restored.read_bytes() == expected, 'restoring the OS lost filesystem edits')
    try:
        package('s66', base, image, used, verify=True)
    except ValueError:
        pass
    else:
        raise ValueError('strict verification accepted a used flash')
    # The EEPROM ends just before FFS_B. Post-run mode must still check it.
    changed = bytearray(actual)
    changed[0x25FFFF] ^= 1
    bad = tmp / 'bad-eeprom.bin'
    bad.write_bytes(changed)
    try:
        package('s66', base, image, bad, verify=True, after_run=True)
    except ValueError:
        return
    raise ValueError('post-run verification accepted an EEPROM edit')


def check_flasher(base, image, flash, tmp):
    def apply(start, directory):
        result = bytearray(start)
        for path in sorted(directory.glob('*.bin')):
            offset = int(path.stem.split('_From_')[1], 16) << 16
            result[offset:offset + path.stat().st_size] = path.read_bytes()
        return result

    kit = tmp / 'flasher'
    prepare(base, image, kit)
    installed = apply(base, kit / 'install')
    require(installed == flash.read_bytes(), 'Flasher offsets do not reproduce emulator image')
    installed[0x1000000:0x1800000] = b'P' * 0x800000  # installed packages
    require(apply(installed, kit / 'undo-os-only') == base, 'OS rollback mismatch')
    for lo, hi in MAX_RANGES:
        installed[lo:hi] = b'X' * (hi - lo)
    current = tmp / 'reset.bin'
    current.write_bytes(installed)
    restore = tmp / 'recovery'
    prepare(base, image, restore, recover=current)
    require(apply(installed, restore / 'restore-original') == base, 'full recovery mismatch')
    installed[0x220000] ^= 1
    current.write_bytes(installed)
    try:
        prepare(base, image, tmp / 'unexpected', recover=current)
    except ValueError:
        return
    raise ValueError('accepted an unexpected EEPROM change during recovery')


def reject_bad_layout(base, image):
    changed = bytearray(base)
    # Label pointers, counts, table pointers, names and sector pairs.
    for offset in (0x83a864, 0x83a878, 0x83a87c, 0x83a99f, 0x83a468, 0x83a7d0,
                   0x83a7d8, 0x83a458, 0x83a460, 0x83a730, 0x83a750,
                   0x83a8a8, 0x83a9a3, 0x83a8d4, 0x83a9a9):
        changed[offset] ^= 1
        try:
            validate('s66', changed, image)
        except ValueError:
            pass
        else:
            raise ValueError(f'accepted unexpected stock layout at {offset:#x}')
        changed[offset] ^= 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--ram', action='store_true')
    parser.add_argument('--record', action='store_true',
                        help='keep going past a screen that differs; print its digest')
    args = parser.parse_args()
    global RECORD
    RECORD = args.record
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold',
            *(['--ram'] if args.ram else []))
    if args.ram:
        flash = Path(os.environ['FW89_FULLFLASH_S66'])
        exercise(args.name, flash, ROOT / 'build/sgold-ram/fw89-s66.bin')
        before = flash.read_bytes()
        after = (Console(args.name).log.parent / 'flash.bin').read_bytes()
        check_files(flash, Console(args.name).log.parent / 'flash.bin', True)
        # The three stock FFS volumes take FW89's files; nothing else may change.
        for start, end in ((0, 0x260000), (0x800000, 0x1800000)):
            require(before[start:end] == after[start:end], 'NOR changed outside stock FFS')
        require(len(before) == len(after), 'flash size changed')
        print('PASS S66 RAM applications, storage, backlight and NOR outside FFS unchanged')
        return
    base = Path(os.environ['FW89_FULLFLASH_S66']).read_bytes()
    image = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash, original = Path(tmp) / 'test.bin', Path(tmp) / 'restore.bin'
        package('s66', base, image, flash)
        reject_bad_layout(base, image)
        check_flasher(base, image, flash, Path(tmp))
        package('s66', base, image, flash, restore=original)
        require(original.read_bytes() == base, 'restoration mismatch')
        reject_bad_stream(args.name + '-bad', base, image, Path(tmp))
        # The kit's apps file: the image's default packages (D131), as the Flasher writes it.
        default_apps(flash, ('t9ru', 'archives'))
        try:
            exercise(args.name, flash)
        finally:
            # emu.py --rw retains mutations in its own run directory.
            used = Console(args.name).log.parent / 'flash.bin'
            package('s66', base, image, used, verify=True, after_run=True)
        check_files(flash, used, False)
        check_restored_data(base, image, used, Path(tmp))
    print('PASS S66 applications, storage, MIDlet, PMIC request, restoration and unchanged non-FFS regions')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
