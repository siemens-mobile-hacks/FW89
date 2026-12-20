#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Keypad acceptance run (doc/tasks/T3.3-keypad.md) in the emulator.

Builds FW89's debug image (tools/fw89.py build --debug: the debug commands, services/init) and a
flash from the user's fullflash, and boots it in the emulator's ONLINE startup scenario (END held
for the first 5 s, as a phone switched on with END). As early as the console answers, it turns on
`fw89 key-log`, waits --settle seconds for the hold to end, then presses every key of the board's
table (gen/board.c) once, END for --long-ms and NAV_DOWN for --repeat-hold-ms, and turns the log
off. Checks:
  - the log, from "key-log: on" to "key-log: off" with timestamps masked, is
    test/emu/<board>/goldens/key-log.txt exactly (--update writes it);
  - END held at start: "input: END held at start" at boot, the log on before the hold ends
    (t < ONLINE_MS - BOOT_MARGIN_MS of the phone's clock, which starts after the emulator's), the
    first key after it (t >= ONLINE_MS), and no END event until the long END (the golden);
  - each key's press comes before its release, timestamps never go back, the long press is
    INPUT_LONG_MS after its press and repeats come INPUT_REPEAT_DELAY_MS after it, then every
    INPUT_REPEAT_INTERVAL_MS, within --tolerance-ms.
On the EL71 the test doesn't move the slider: the golden holds only the levels the slider switches
read at start.
The instance is always stopped; the serial log is build/run/<name>/serial.log.

  test/emu/key_log.py --board el71 [--update] [--no-build]
"""

import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

import data_image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

# enum fw89_key name -> QEMU key (the emulator's board/keyboard.c).
QEMU_KEYS = {
    'NAV_UP': 'up', 'NAV_DOWN': 'down', 'NAV_LEFT': 'left', 'NAV_RIGHT': 'right',
    'NAV_CENTER': 'kp_enter', 'SOFT_LEFT': 'f1', 'SOFT_RIGHT': 'f2', 'SEND': 'f3',
    'END_CALL': 'f4', 'MUSIC': 'f5', 'PLAY_PAUSE': 'f6', 'PTT': 'f7', 'CAMERA': 'f8',
    'BROWSER': 'f9', 'VOLUME_UP': 'kp_add', 'VOLUME_DOWN': 'kp_subtract',
    'STAR': 'kp_multiply', 'HASH': 'kp_divide',
    **{f'NUM{n}': str(n) for n in range(10)},
}


def emu_key_names(board):
    """FW89's bsp key name -> the emulator's, for BOARD: the same matrix contact under the name
    the emulator's own bsp gives it. The two bsps can differ (the emulator's renamed the EL71's
    MUSIC, PLAY_PAUSE and PTT to their labels in bsp ed6d39f); without the emulator's bsp next
    to $PMB887X_EMU the names are taken as they are."""
    sys.path.insert(0, str(ROOT / 'tools/boardgen'))
    import tomllib
    from bsp import load_board
    name = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['bsp']
    sys.path.insert(0, str(ROOT / 'tools/emu'))
    from emu import EMU as emu_bin
    emu = Path(emu_bin)
    theirs_dir = emu.resolve().parent.parent / 'bsp/lib/data'

    def contacts(data_dir):
        table, _ = load_board(data_dir, name)
        keys = table.get('peripheral', {}).get('KEYPAD_MATRIX', {}).get('keys', {})
        return {k: tuple(v) for k, v in keys.items()}
    ours = contacts(ROOT / 'third_party/bsp/lib/data')
    if not (theirs_dir / 'board' / f'{name}.toml').is_file():
        return {k: k for k in ours}
    by_contact = {v: k for k, v in contacts(theirs_dir).items()}
    return {k: by_contact.get(v, k) for k, v in ours.items()}


def qemu_keys(board, roles):
    """{role: QEMU key} for boards/BOARD.toml's [keys] ROLES, by the emulator's names."""
    names = emu_key_names(board)
    return {role: QEMU_KEYS[names.get(k, k)] for role, k in roles.items()}


# platform/include/platform/input.h
LONG_MS = 700
REPEAT_DELAY_MS = 500
REPEAT_INTERVAL_MS = 150
REPEAT_KEY = 'NAV_DOWN'
KEY_LINE = re.compile(r'^key-log: (\d+) (.*)$')
ON_LINE = re.compile(r'^key-log: on t=(\d+) (.*)$')
END_HELD = 'input: END held at start'
# The emulator's ONLINE scenario holds END this long from its start (bsp siemens-sg2-elka.toml).
ONLINE_MS = 5000
BOOT_MARGIN_MS = 1000


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run(cmd, cwd=ROOT, check=True, **kw)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def wait_release(log, key, count, timeout=10):
    """Waits for the count-th release of key in the log. Emulated time doesn't keep pace with
    the wall clock, so `emu.py key`'s sleep alone doesn't mean the key is up for the phone."""
    pattern = re.compile(rf'^key-log: \d+ release {key} ', re.M)
    deadline = emu.PhoneDeadline(log.parent.name, timeout)
    while not deadline.expired():
        if len(pattern.findall(log.read_text(errors='replace'))) >= count:
            return True
        time.sleep(0.1)
    return False


def board_keys(out, board):
    """The board's key table in its descriptor's tables (tools/boardgen/emit.py)."""
    text = (out / 'gen/board.c').read_text()
    table = text[text.index(f'struct fw89_board_key {board}_keys[]'):]
    table = table[:table.index('};')]
    return re.findall(r'\{FW89_KEY_(\w+),', table)


def log_lines(text):
    """The key-log's lines and the input driver's, without line ends."""
    keep = ('key-log: ', 'input: ', 'fw89: ')
    out = []
    for raw in text.splitlines():
        line = raw.rstrip('\r')
        for k in keep:
            i = line.find(k)
            if i >= 0:
                out.append(line[i:])
                break
    return out


def masked(lines):
    """The lines from "key-log: on" to "key-log: off", times as "*"."""
    out, on = [], False
    for line in lines:
        m = ON_LINE.match(line)
        if m:
            on = True
            out.append(f'key-log: on t=* {m.group(2)}')
            continue
        if not on:
            continue
        m = KEY_LINE.match(line)
        if m:
            out.append(f'key-log: * {m.group(2)}')
        elif line == 'key-log: off':
            out.append(line)
            break
    return out


def check_timing(lines, a, failures):
    last, pressed = 0, {}
    for line in lines:
        m = KEY_LINE.match(line)
        if not m:
            continue
        t, rest = int(m.group(1)), m.group(2).split()
        if t < last:
            failures.append(f'time goes back: {line!r}')
        last = t
        kind, key = rest[0], rest[1]
        if kind == 'press':
            pressed[key] = t
        elif kind == 'release':
            if key not in pressed:
                failures.append(f'release without press: {line!r}')
            pressed.pop(key, None)
        elif kind in ('long', 'repeat'):
            if key not in pressed:
                failures.append(f'{kind} without press: {line!r}')
                continue
            want = LONG_MS if kind == 'long' else \
                REPEAT_DELAY_MS + (int(rest[3]) - 1) * REPEAT_INTERVAL_MS
            if abs(t - pressed[key] - want) > a.tolerance_ms:
                failures.append(f'{kind} {t - pressed[key]} ms after the press, not {want}: '
                                f'{line!r}')


def check_end_at_start(lines, failures):
    if not any(l.startswith(END_HELD) for l in lines):
        failures.append(f'no "{END_HELD}": END was not down at start')
        return
    on = next((ON_LINE.match(l) for l in lines if ON_LINE.match(l)), None)
    times = [int(m.group(1)) for m in map(KEY_LINE.match, lines) if m]
    if on is None or not times:
        failures.append('no "key-log: on" or no key events')
        return
    on_t = int(on.group(1))
    if on_t >= ONLINE_MS - BOOT_MARGIN_MS:
        failures.append(f'key-log on at {on_t} ms, maybe after END was released: the check '
                        'proves nothing (start the log sooner)')
    if times[0] < ONLINE_MS:
        failures.append(f'first key at {times[0]} ms, while END may still be held (raise --settle)')
    print(f'END held at start: key-log on at {on_t} ms, first event at {times[0]} ms, no END '
          'event before the long END', flush=True)


def check(a, base):
    failures = []
    board = a.board
    out = ROOT / 'build' / f'{board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', board, '--debug'])
    flashmap = out / 'gen/flashmap.json'
    flash = out / 'flash-test-keylog.bin'
    run([FW89IMG, 'build-flash', '--flashmap', flashmap, '--base', base,
         '--image', out / f'fw89-{board}.img', '--out', flash] + data_image.args(board, flashmap))
    keys = board_keys(out, board)
    names = emu_key_names(board)
    missing = [k for k in keys if names.get(k, k) not in QEMU_KEYS]
    if missing:
        return [f'no QEMU key for {missing}']

    name = a.name or f'keypad-keylog-{board}'
    log = ROOT / 'build/run' / name / 'serial.log'
    run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
               '--startup', 'ONLINE'])
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: bus OK\r?\n', '--timeout', 60):
            return ['no "fw89_main: bus OK"']
        if not emu_ok('serial', name, '--send', r'fw89 key-log\r', '--expect',
                      r'key-log: on[^\n]*\n', '--timeout', 10):
            return ['no "key-log: on" after "fw89 key-log"']
        emu_ok('wait', name, '--seconds', a.settle)
        presses = [(k, a.hold_ms) for k in keys if k != 'END_CALL']
        presses += [('END_CALL', a.long_ms), (REPEAT_KEY, a.repeat_hold_ms)]
        released = {}
        for k, hold in presses:
            emu_ok('key', name, f'{QEMU_KEYS[names.get(k, k)]}:{hold}')
            released[k] = released.get(k, 0) + 1
            if not wait_release(log, k, released[k]):
                failures.append(f'no release of {k} in the log')
        if not emu_ok('serial', name, '--send', r'fw89 key-log off\r', '--expect',
                      r'key-log: off\r?\n', '--timeout', 10):
            failures.append('no "key-log: off" after "fw89 key-log off"')
    finally:
        subprocess.run(EMU + ['stop', name], cwd=ROOT)

    lines = log_lines(log.read_text(errors='replace'))
    got = masked(lines)
    golden = ROOT / 'test/emu' / board / 'goldens/key-log.txt'
    if a.update:
        golden.parent.mkdir(parents=True, exist_ok=True)
        golden.write_text('\n'.join(got) + '\n')
        print(f'wrote {golden.relative_to(ROOT)}', flush=True)
    elif not golden.exists():
        failures.append(f'no golden {golden.relative_to(ROOT)} (run with --update)')
    else:
        want = golden.read_text().splitlines()
        if got != want:
            for i, (g, w) in enumerate(zip(got + [''] * len(want), want + [''] * len(got))):
                if g != w:
                    failures.append(f'line {i + 1}: got {g!r}, want {w!r}')
                    break
            failures.append(f'the log differs from {golden.relative_to(ROOT)} '
                            f'({len(got)} lines, golden {len(want)})')
    check_timing(lines, a, failures)
    check_end_at_start(lines, failures)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: keypad-keylog-<board>)')
    p.add_argument('--settle', type=float, default=6,
                   help='seconds to wait after "key-log: on" for the ONLINE END hold to end')
    p.add_argument('--hold-ms', type=int, default=120, help='how long each key is held')
    p.add_argument('--long-ms', type=int, default=1500, help='how long END is held')
    p.add_argument('--repeat-hold-ms', type=int, default=900,
                   help=f'how long {REPEAT_KEY} is held (repeats at 500, 650, 800 ms)')
    p.add_argument('--tolerance-ms', type=int, default=40)
    p.add_argument('--update', action='store_true', help='write the golden')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'key_log: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: key-log')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
