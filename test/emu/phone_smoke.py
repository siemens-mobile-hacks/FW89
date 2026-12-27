#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""One start of a phone, its main functions checked: check.sh's default emulator level.

  test/emu/phone_smoke.py --board PHONE [--own-disk] [--name N] [--no-build] [--update]

PHONE is any phone FW89 has an image and the emulator a board for: el71, e71, s75, s68, c81 and every
phone of the SGOLD image (tools/boardgen R65). FW89's debug image is installed on a copy of the
phone's own fullflash ($FW89_FULLFLASH_<PHONE>; without it the test is skipped) as the flasher does,
and in that one start:
  - the board detected is the phone's, /data is mounted, the apps area is mapped as the phone's
    flash layout has it, no fault, no failed service;
  - the picture has the panel's size, and the idle screen and the main menu look like
    test/emu/goldens/phone-<width>x<height>-*.png: compared in blocks (tools/emu/screen.py
    compare_rough), so that a changed text or a moved line doesn't fail it, but a wrong panel mode,
    colour order or a missing part does;
  - every key of the board's table arrives, press and release, side keys and the SK65's keyboard too
    (`fw89 key-log`);
  - three brightness levels reach the PMIC's light outputs;
  - the battery's voltage is the emulator's; the vibrator runs and stops;
  - an app opens and the End key closes it;
  - a beep is heard in the recorded sound, where FW89 has a driver for the phone's DSP, and on
    SGOLD the amplifier goes from the stock's quietest step to its loudest;
  - the switch-off ends the emulator, and until then the watchdog was served in its window.

--own-disk (SGOLD): the same start with FW89's own disk (doc/storage.md) in place of the stock's
volumes, over every sector of the layout's disk runs.

Serial lines (check.sh): "smoke PHONE ...: ..." for each, then PASS or FAIL.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

import numpy as np

import data_image
from key_log import QEMU_KEYS, board_keys, emu_key_names, wait_release
from nuttx_nsh import Console, EMU, FW89IMG, ROOT, WINDOW_S, wadog_intervals
from sgold_shell import FAULT, SGOLD_KEYS, SIRIUS, require, run, wait

sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/boardgen'), str(ROOT / 'tools/emu')]
import boardgen  # noqa: E402
from tools.sgold import full  # noqa: E402
import audio  # noqa: E402
import emu  # noqa: E402
import r65_stock  # noqa: E402
import screen  # noqa: E402

SGOLD2 = ('el71', 'e71', 's75', 's68', 'c81')
SGOLD = tuple(boardgen.R65)
CFG = 'test-cfg noanim=1 hold=1 clock=14:41 date=2026-12-06 lang=en theme=dark build=fixed trace=1'
STATUS = 'ui-status batt=76 card=0 play=none charging=0 locked=0'
APP, APP_SCREEN = 'about', r'about/\S+'
KEY_MS = 100
SECTOR = 0x20000
VIBRA = 0x47  # doc/hw/vibra.md
AMPLIFIER, MUTE = 0x50, 0xB9  # doc/hw/sgold-board-facts.md fact 34
LIGHT = 0x12  # LIGHT_PWM1, the display's (doc/hw/display.md, doc/hw/backlight.md)
LEVELS = (1, 3, 5)
PMIC = re.compile(r'\[PMIC\] WRITE\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')


class Smoke:
    def __init__(self, board, name, update):
        self.board, self.name, self.update = board, name, update
        self.sgold = board in SGOLD
        self.dir = ROOT / 'build/run' / name
        self.con = Console(name)
        self.keys = 0

    def say(self, what, text):
        print(f'smoke {self.board} {what}: {text}', flush=True)

    def send(self, line, expect, timeout=20):
        mark = len(self.con.text())
        emu.serial_send(self.name, line.encode() + b'\r')
        return wait(self.con, expect, mark, timeout)

    def press(self, key, shown):
        mark = len(self.con.text())
        emu.monitor(self.name, f'sendkey {key} {KEY_MS}')
        self.keys += 1
        return wait(self.con, rf'ui: shown {shown} keys \d+\r?\n', mark)

    def leave(self):
        """END to the idle screen, through the switcher where no other key opens that (D213)."""
        if self.board in ('e71', 'sk65'):
            self.press(QEMU_KEYS['END_CALL'], 'switcher')
        self.press(QEMU_KEYS['END_CALL'], 'home')

    def picture(self, what, size):
        shot = self.dir / f'smoke-{what}.png'
        run(*EMU, 'shot', self.name, shot)
        got = screen.load_rgb(shot)
        require(got.shape[:2] == (size[1], size[0]),
                f'{what}: {got.shape[1]}x{got.shape[0]} drawn on a {size[0]}x{size[1]} panel')
        golden = ROOT / f'test/emu/goldens/phone-{size[0]}x{size[1]}-{what}.png'
        if self.update:
            golden.parent.mkdir(exist_ok=True)
            shutil.copyfile(shot, golden)
        require(golden.exists(), f'no {golden.relative_to(ROOT)}')
        result = screen.compare_rough(got, screen.load_rgb(golden))
        require(result.ok, f'{what}: {result.message}, see {shot}')
        return result.message

    def start(self, flash, own_disk):
        run(*EMU, 'start', self.name, '--device', f'siemens-{self.board}', '--flash', flash,
            '--rw', '--serial', '--sim', 'none', '--wav', '--trace-io', 'PMIC,GPIO', '--trace-time')
        wait(self.con, r'fw89_main: ui 0\r?\n', timeout=120)
        log = self.con.text()
        banner = re.search(r'^board: (\S+) .*', log, re.M)
        require(banner and banner[1] == self.board, f'detected as {banner and banner[0]}')
        failed = re.findall(r'^fw89_main: (\w+ -\d+)', log, re.M)
        require(not failed, f'services: {failed}')
        data = re.search(r'(?:^sgold: /data (mounted|read-only)|^data: /data sieffs, (\d+ blocks))', log, re.M)
        require(data, 'no /data')
        cached = re.findall(r'apps [^\n]* cached (-?\d+)', log)
        require(not self.sgold or cached or data[1] == 'read-only', 'no apps area')
        require(set(cached) <= {'0'} and 'not protected' not in log, 'the flash is not mapped as the '
                f'layout has it: {re.findall(r"[^" + chr(10) + r"]*(?:cached -|not protected)[^" + chr(10) + r"]*", log)}')
        disk = re.search(r'^sgold: FW89 disk (\d+) sectors', log, re.M)
        require(bool(disk) == own_disk, "FW89's own disk" + (' missing' if own_disk else ' unexpected'))
        self.say('start', f'{banner[1]}, /data {data[1] or data[2]}'
                 + (f", FW89's own disk of {disk[1]} sectors" if disk else ''))
        if 'input: END held at start' in log:
            wait(self.con, 'input: END released', timeout=60)

    def shown(self):
        """The idle screen and the menu, an app opened and closed."""
        info = self.send('fw89 display-info', r'display: panel (\S+) (\d+)x(\d+)\D')
        size = (int(info[2]), int(info[3]))
        self.send(f'fw89 {CFG}', r'test-cfg: OK')
        self.send(f'fw89 {STATUS}', r'ui-status: OK')
        deadline = emu.PhoneDeadline(self.name, 30)
        while self.send('fw89 ui-state', r'ui-state: (\S+) keys')[1] != 'home':
            require(not deadline.expired(), 'the boot screen stayed up')
            emu.phone_sleep(self.name, 0.5)
        emu.phone_sleep(self.name, 0.5)
        home = self.picture('home', size)
        self.press(QEMU_KEYS['NAV_CENTER'], 'menu')
        menu = self.picture('menu', size)
        self.leave()
        self.say('screen', f'{info[1]} {size[0]}x{size[1]}, home: {home}, menu: {menu}')
        self.send(f'fw89 app-open {APP}', rf'ui: shown {APP_SCREEN} keys')
        self.leave()
        self.say('app', f'{APP} opened and closed')

    def keypad(self, out):
        keys = board_keys(out, self.board)
        if self.sgold:
            names = {k: SGOLD_KEYS.get(k) for k in keys}
        else:
            theirs = emu_key_names(self.board)
            names = {k: QEMU_KEYS.get(theirs.get(k, k)) for k in keys}
        require(all(names.values()), f'no emulator key for {[k for k in keys if not names[k]]}')
        if self.board == 'sk65':
            emu.monitor(self.name, 'qom-set /machine/peripheral/SLIDER open false')
            wait(self.con, 'keyboard position 2')
        self.send('fw89 key-log', r'key-log: on')
        mark = len(self.con.text())
        log = self.dir / 'serial.log'
        for key in keys:
            emu.monitor(self.name, f'sendkey {names[key]} {KEY_MS}')
            require(wait_release(log, key, 1), f'key {key} did not arrive')
        events = re.findall(r'key-log: \d+ (press|release) (\w+)', self.con.text()[mark:])
        require(events == [(a, k) for k in keys for a in ('press', 'release')],
                f'keys: {[e for e in events if e[1] not in keys] or events[:8]}')
        self.send('fw89 key-log off', r'key-log: off')
        if self.board == 'sk65':
            emu.monitor(self.name, 'qom-set /machine/peripheral/SLIDER open true')
            wait(self.con, 'keyboard position 1')
        self.say('keys', f'all {len(keys)} arrived')

    def written(self, register, at, enough):
        """The values written to a PMIC register since the trace was AT bytes long."""
        deadline = emu.PhoneDeadline(self.name, 10)
        while True:  # the emulator writes its trace in blocks
            with (self.dir / 'trace.log').open('rb') as f:
                f.seek(at)
                writes = [int(v, 16) for r, v in PMIC.findall(f.read().decode(errors='replace'))
                          if int(r, 16) == register]
            if enough(writes) or deadline.expired():
                return writes
            time.sleep(0.2)

    def light(self):
        trace = self.dir / 'trace.log'
        got = []
        for level in LEVELS:
            at = trace.stat().st_size
            self.send(f'fw89 powerd set brightness {level}', r'powerd: set 0')
            writes = self.written(LIGHT, at, bool)
            got.append(writes[-1] if writes else None)
        require(None not in got and 0 < got[0] < got[1] < got[2], f'brightness {LEVELS}: PWM {got}')
        self.say('light', f'levels {LEVELS} on the PMIC: {" ".join(f"{v:02X}" for v in got)}')

    def battery(self):
        text = self.send('fw89 powerd status', r'powerd: status [^\n]*\n')[0]
        read = re.search(r' mv=(-?\d+).* percent=(-?\d+)', text)
        require(read, f'no battery reading: {text}')
        mv, percent = int(read[1]), int(read[2])
        require(abs(mv - emu.BATTERY_MV) < 150, f'battery {mv} mV, the emulator has {emu.BATTERY_MV}')
        self.say('battery', f'{mv} mV, {percent} %')

    def vibrator(self):
        at = (self.dir / 'trace.log').stat().st_size
        self.send('fw89 powerd vibrate 100 200', r'powerd: vibrate 0')
        writes = self.written(VIBRA, at, lambda w: any(w) and w[-1] == 0)
        require(any(writes) and writes[-1] == 0, f'vibrator: {writes}')
        self.say('vibrator', f'{max(writes):02X}, then off')

    def sound(self):
        if 'fw89_main: dsp 0' not in self.con.text():
            self.say('sound', 'no driver for this phone\'s DSP')
            return
        wav = self.dir / 'audio.wav'
        at = wav.stat().st_size if wav.exists() else 0  # made with the first sound
        self.send('fw89 audio beep 1', r'audio: beep 0')
        emu.phone_sleep(self.name, 1.5)
        with wav.open('rb') as f:
            f.seek(at - at % 4)
            data = f.read()
        pcm = np.frombuffer(data[:len(data) // 4 * 4], '<i2').astype(np.float64)
        peak = np.abs(pcm - (pcm.mean() if pcm.size else 0)).max(initial=0)
        require(peak > 200, f'the beep is not in the recording (peak {peak:.0f})')
        self.say('sound', f'beep recorded, peak {peak:.0f}')
        if self.sgold:
            self.loudness()

    def loudness(self):
        """The amplifier's gain at the lowest and the top volume: the stock's quietest and loudest."""
        steps = r65_stock.R65_SPEAKER[self.board][1]
        for level, gain in ((1, steps[0]), (20, steps[-1])):
            self.send(f'fw89 audio vol {level}', r'audio: vol 0')
            at = (self.dir / 'trace.log').stat().st_size
            self.send('fw89 audio beep 1', r'audio: beep 0')
            writes = self.written(AMPLIFIER, at, lambda w: w and w[-1] == MUTE)
            require(writes == [gain, MUTE], f'volume {level}: amplifier {bytes(writes).hex(" ")}, not {gain:02x}')
        self.say('volume', f'amplifier {steps[0]:02X} to {steps[-1]:02X}, the stock\'s')

    def switch_off(self):
        pid = emu.read_pid(self.dir / 'pid')
        self.send('fw89 poweroff', r'poweroff: sync')
        deadline = emu.PhoneDeadline(self.name, 30)
        while emu.pid_alive(pid):
            require(not deadline.expired(), 'still on after the switch-off')
            time.sleep(0.2)
        log = self.con.text()
        require(not re.search(FAULT, log), 'fault')
        require('stack high' not in log, 'a stack over 3/4 full')
        gaps = wadog_intervals((self.dir / 'trace.log').read_text(errors='replace'))
        require(gaps and WINDOW_S[0] <= min(gaps) and max(gaps) <= WINDOW_S[1],
                f'watchdog served at {min(gaps, default=0):.2f} to {max(gaps, default=0):.2f} s')
        self.say('off', f'switched off, watchdog served every {min(gaps):.2f} to {max(gaps):.2f} s')


def install(board, base, out, flash):
    """FW89 on a copy of BASE, as the kit's flasher writes it."""
    if board in SGOLD:
        full.package(board, base.read_bytes(), (out / 'fw89-sgold-132x176.img').read_bytes(), flash)
        return
    flashmap = out / 'gen/flashmap.json'
    run(FW89IMG, 'build-flash', '--flashmap', flashmap, '--base', base, '--image',
        out / f'fw89-{board}.img', '--out', flash, *data_image.args(board, flashmap))
    data_image.install_default_packages(board, flash, flashmap)


def make_disk(board, flash, tree=None):
    """FW89's own disk over all its runs of the phone's flash layout (as Erase drives leaves it with
    the smallest apps area): empty, or with the files of the folder tree."""
    from files_bench import sieffsimg
    layout = full.stock_volumes.map_name(board, full.stock_map(flash.read_bytes()))
    runs = boardgen.SGOLD_DISK[layout]
    offsets = [at for start, end in runs for at in range(start, end, SECTOR)]
    data = bytearray(flash.read_bytes())
    for start, end in runs:
        data[start:end] = b'\xff' * (end - start)
    flash.write_bytes(data)
    blocks, out = flash.with_suffix('.blocks'), flash.with_suffix('.disk')
    blocks.write_text(''.join(f'{at:x}\n' for at in offsets))
    env = {k: v for k, v in os.environ.items() if not k.startswith('SIEFFSIMG_')}
    subprocess.run([sieffsimg(), flash, '0', str(SECTOR), str(len(offsets)), 'SGOLD', 'FW89', '1024',
                    'format', *(['tree', tree] if tree else [])], check=True, stdout=subprocess.DEVNULL,
                   env={**env, 'SIEFFSIMG_MAP': str(blocks), 'SIEFFSIMG_SGOLD_OUT': str(out)})
    os.replace(out, flash)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--board', choices=[*SGOLD2, *SGOLD], required=True)
    parser.add_argument('--name')
    parser.add_argument('--own-disk', action='store_true', help="with FW89's own disk")
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--update', action='store_true', help='write the panel size\'s goldens')
    args = parser.parse_args()
    base = os.environ.get(f'FW89_FULLFLASH_{args.board.upper()}')
    if not base:
        print(f'skipped {args.board}: FW89_FULLFLASH_{args.board.upper()} not set')
        return 77
    target = 'sgold-132x176' if args.board in SGOLD else args.board
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', target, '--debug')
    out = ROOT / 'build' / f'{target}-debug'
    smoke = Smoke(args.board, args.name or f'{ROOT.name}-smoke-{args.board}', args.update)
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='smoke-') as tmp:
        flash = Path(tmp) / 'flash.bin'
        install(args.board, Path(base), out, flash)
        if args.own_disk:
            make_disk(args.board, flash)
        try:
            smoke.start(flash, args.own_disk)
            smoke.shown()
            smoke.keypad(out)
            smoke.light()
            smoke.battery()
            smoke.vibrator()
            smoke.sound()
            smoke.switch_off()
        finally:
            subprocess.run([*EMU, 'stop', smoke.name], cwd=ROOT, stdout=subprocess.DEVNULL, check=False)
    print(f'PASS {args.board}: one start')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError, emu.EmuError) as exc:
        sys.exit(f'FAIL {exc}')
