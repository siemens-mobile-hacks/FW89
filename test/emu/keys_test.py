#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Settings, Keys and the switcher's keys (doc/ui/README.md, "Keys"; D213) with real key presses.

  test/emu/keys_test.py --board PHONE [--name N] [--no-build]

PHONE is one of phone_smoke.py's. In one start of FW89's debug image, on a copy of the phone's own
fullflash ($FW89_FULLFLASH_<PHONE>; without it the test is skipped), with test/java's tick.jar on a
memory card, or on the phone's own disk where the emulator has no card slot (S66):
  - the locked keypad: END, held or not, and the volume keys do nothing, and the phone stays on;
  - END twice: on a phone without a key for the switcher the switcher and then the idle screen, else
    the Phone menu and the idle screen; in the switcher END is the idle screen, held it closes it;
  - the switcher's key, held: the app in front is closed and the one before it shown, then the
    idle screen, where it does nothing;
  - a Java program: it gets a softkey as it is pressed, even held; with a hold set in Settings, Keys
    it gets the short press on the release, and the held key only opens the switcher;
  - END held on the idle screen switches the phone off.
All waits are for the phone's own lines or time.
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
import tomllib

from key_log import qemu_keys
from phone_smoke import SGOLD, SGOLD2, install
from nuttx_nsh import Console, EMU, ROOT
from sgold_audio import with_files
from sgold_shell import FAULT, SGOLD_KEYS, require, run, wait

sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402
sys.path.insert(0, str(ROOT))
import tools.fw89 as fw89  # noqa: E402

CFG = 'test-cfg noanim=1 clock=14:41 date=2026-12-06 lang=en theme=dark trace=1'
SHORT_MS, LONG_MS = 100, 1500


class Keys:
    def __init__(self, board, name):
        self.board, self.name = board, name
        self.con = Console(name)
        self.dir = ROOT / 'build/run' / name
        self.keys = role_keys(board)

    def say(self, text):
        print(f'keys {self.board}: {text}', flush=True)

    def send(self, line, expect, timeout=30):
        mark = len(self.con.text())
        emu.serial_send(self.name, f'fw89 {line}\r'.encode())
        return wait(self.con, expect, mark, timeout)

    def press(self, role, ms=SHORT_MS):
        """Presses a key; where the log was before it."""
        mark = len(self.con.text())
        emu.monitor(self.name, f'sendkey {self.keys[role]} {ms}')
        return mark

    def go(self, role, screen, ms=SHORT_MS):
        mark = self.press(role, ms)
        wait(self.con, rf'ui: shown {screen} keys \d+\r?\n', mark)
        self.released(role, mark)
        return mark

    def released(self, role, mark):
        """A held key acts before it is let go: the next one waits for that."""
        wait(self.con, rf'ui: key release {role}\r?\n', mark)

    def front(self):
        return self.send('ui-state', r'ui-state: (\S+) keys')[1]

    def stays(self, role, ms, screens, phone_s=2):
        """A key that does nothing: the front afterwards is one of SCREENS."""
        mark = self.press(role, ms)
        self.released(role, mark)
        emu.phone_sleep(self.name, phone_s)
        front = self.front()
        require(front in screens, f'{role} for {ms} ms: {front} in front')
        return self.con.text()[mark:]

    def idle(self):
        """From an app to the idle screen with END."""
        if 'app_switcher' not in self.keys:
            self.go('end', 'switcher')
        self.go('end', 'home')

    def open(self, app, screen):
        self.send(f'app-open {app}', rf'ui: shown {screen} keys')

    def start(self, flash, card):
        run(*EMU, 'start', self.name, '--device', f'siemens-{self.board}', '--flash', flash, '--rw',
            '--serial', '--sim', 'none', '--sdcard', card)
        wait(self.con, r'fw89_main: ui 0\r?\n', timeout=120)
        if 'input: END held at start' in self.con.text():
            wait(self.con, 'input: END released', timeout=60)
        self.send(CFG, r'test-cfg: OK')
        deadline = emu.PhoneDeadline(self.name, 60)
        while self.front() != 'home':
            require(not deadline.expired(), 'the boot screen stayed up')
            emu.phone_sleep(self.name, 0.5)

    def locked(self):
        self.send('ui-status locked=1', 'ui-status: OK')
        log = self.stays('end', LONG_MS, ('home', 'home+lock'))
        for role in ('volume_up', 'volume_down'):
            if role in self.keys:
                log += self.stays(role, SHORT_MS, ('home', 'home+lock'), 0)
        require('shutdown' not in log and '+hud' not in log, 'a key of the locked keypad acted')
        self.send('ui-status locked=0', 'ui-status: OK')
        self.say('locked: END held and the volume keys did nothing')

    def end(self):
        if 'app_switcher' in self.keys:
            self.go('end', r'home\+sheet')
            self.go('end', 'home')
            self.open('about', r'about/\S+')
            self.go('app_switcher', 'switcher')
            self.go('end', r'about/\S+', LONG_MS)
            self.go('app_switcher', 'switcher')
            self.go('end', 'home')
            self.say('END: the Phone menu, and in the switcher the idle screen')
            return
        self.go('end', 'switcher')
        self.go('end', 'home')
        self.open('about', r'about/\S+')
        self.go('end', 'switcher')
        self.go('end', r'about/\S+', LONG_MS)
        self.go('end', 'switcher')
        self.go('end', 'home')
        self.go('soft_right', r'home\+sheet')
        self.go('soft_right', 'home')
        self.say('END twice: the switcher, then the idle screen, whose softkey has the Phone menu')

    def stop_app(self):
        if 'app_switcher' not in self.keys:
            return
        self.open('settings', r'settings/\S+')
        self.go('app_switcher', r'about/\S+', LONG_MS)
        self.go('app_switcher', 'home', LONG_MS)
        self.stays('app_switcher', LONG_MS, ('home',), 0)
        self.say("the switcher's key held: settings closed, about closed, the idle screen kept")

    def java(self):
        """The left softkey's hold is off, then Open switcher, chosen on the phone."""
        self.send('j2me run tick', 'TickMIDlet: ticking', 60)
        wait(self.con, r'ui: shown j2me/run')
        mark = self.press('soft_left', LONG_MS)
        wait(self.con, r'TickMIDlet: key -?\d+', mark)
        self.released('soft_left', mark)
        emu.phone_sleep(self.name, 0.5)
        require(self.front() == 'j2me/run', 'java: a held softkey left the program')

        self.idle()
        self.send('settings open page:keys', r'ui: shown settings/keys')
        for _ in range(3):  # from END up: Reset to defaults, the right softkey, the left one
            self.go('up', 'settings/keys')
        self.go('center', 'settings/key')
        self.go('center', 'settings/key-action')
        self.go('down', 'settings/key-action')  # from Nothing, the last, to Open switcher
        self.go('center', 'settings/key-action')
        self.send('app-open j2me', r'ui: shown j2me/run')

        mark = self.press('soft_left')
        wait(self.con, r'TickMIDlet: key -?\d+', mark)
        mark = self.go('soft_left', 'switcher', LONG_MS)
        self.go('end', 'j2me/run', LONG_MS)
        log = self.con.text()[mark:]
        require('TickMIDlet: key' not in log, 'java: the program got the held softkey')
        self.say('java: a softkey goes to the program, held it does what Settings, Keys says')

    def off(self):
        self.idle()
        pid = emu.read_pid(self.dir / 'pid')
        self.press('end', LONG_MS)
        deadline = emu.PhoneDeadline(self.name, 60)
        while emu.pid_alive(pid):
            require(not deadline.expired(), 'END held on the idle screen: still on')
            time.sleep(0.2)
        require(not re.search(FAULT, self.con.text()), 'fault')
        self.say('END held on the idle screen: off')


def role_keys(board):
    """{role: QEMU key} of the phone: its board table's, or the SGOLD image's (gen/board.c)."""
    if board in SGOLD2:
        return qemu_keys(board, tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys'])
    text = (ROOT / 'build/sgold-132x176-debug/gen/board.c').read_text()
    text = text[text.index(f'.name = "{board}"'):]
    roles = re.findall(r'\[FW89_ROLE_(\w+)\] = FW89_KEY_(\w+)', text[:text.index('.key_name')])
    return {role.lower(): SGOLD_KEYS[key] for role, key in roles}


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('--board', required=True, choices=[*SGOLD2, *SGOLD])
    p.add_argument('--name', help='emulator instance (default: keys-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'skipped {a.board}: FW89_FULLFLASH_{a.board.upper()} not set')
        return 77
    target = 'sgold-132x176' if a.board in SGOLD else a.board
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', target, '--debug')
    keys = Keys(a.board, a.name or f'keys-{a.board}')
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='keys-') as tmp:
        flash, card = Path(tmp) / 'flash.bin', Path(tmp) / 'card'
        (card / 'Java').mkdir(parents=True)
        for f in ('tick.jar', 'tick.jad'):
            shutil.copyfile(ROOT / 'test/java' / f, card / 'Java' / f)
        out = ROOT / 'build' / f'{target}-debug'
        if not emu.sd_slot(f'siemens-{a.board}'):
            own = Path(tmp) / 'base.bin'
            own.write_bytes(with_files(Path(tmp), Path(base).read_bytes(), card))
            base = own
        install(a.board, Path(base), out, flash)
        if a.board in SGOLD:
            fw89.write_sgold_apps(out / f'fw89-{target}.img', flash, None,
                                  fw89.default_packages(target, True))
        try:
            keys.start(flash, card)
            keys.locked()
            keys.end()
            keys.stop_app()
            keys.java()
            keys.off()
        finally:
            subprocess.run([*EMU, 'stop', keys.name], cwd=ROOT, stdout=subprocess.DEVNULL, check=False)
    print(f'PASS {a.board}: keys')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError, emu.EmuError) as exc:
        sys.exit(f'FAIL {exc}')
