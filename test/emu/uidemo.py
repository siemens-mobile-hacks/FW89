#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""UI walks (test/ui/*.walk) in the emulator, with screenshot goldens.

Builds FW89's image, makes a flash from the user's fullflash, boots it with the serial
console and runs the walks one after the other (default test/ui/shell.walk): "cfg", "status"
and "alert" become the console commands fw89 test-cfg / ui-status / ui-alert (the first cfg also turns on trace=1); "key" lines
press keys through the board's role table (boards/<board>.toml [keys]); after each key the test
waits for the phone's "ui: shown <path> keys <n>" line, which the UI prints once the screen shows
the result of the n-th released key. "expect" checks that path; "await PATH" waits up to 10 s
for a "ui: shown PATH" line (a timer); "shot NAME" compares the screen with
test/emu/<board>/goldens/<walk>-NAME.png exactly (--update-goldens writes them); "shot-settled
NAME" does so for a screen that changes by itself for a while (the camera's first frames): it
must come to equal the golden within 20 s (updating: three shots alike); "shot-frame NAME
[untitled]" compares the title, the soft keys and how full the body is (screen.compare_frame).
After "status-bar aside" the walk's shots are compared below the status bar.
A walk of test/ui passes too with the host tests' golden, status bar aside: a change of such a
screen is accepted there once, and --update-goldens keeps no copy here. "log REGEX" waits up to
60 s for REGEX in the serial log after the last key. "max-pixels KEY N"
checks the last press against the image's ui-stats pixel count. Other steps are
emulator-only (test/emu/player.walk, test/emu/idle-apps.walk): "fw89 CMD SUB [ARGS]" runs an
audio or media console command and wants "CMD: SUB 0" back, "ui CMD [ARGS]" a UI command
(ui/appmgr/core.c) that answers "CMD: OK", and "sleep S" waits S seconds. "saw screen off"
waits for powerd's "powerd: screen off" after the last key (the host walk's stand-in event).
"emu-only LINE" runs LINE; "host-only LINE" is skipped (the host runner's only). Also prints
the LVGL heap and the list render time from "fw89 ui-bench" at the end.
The instance is always stopped. Screenshots: build/run/<name>/<walk>-NAME.png.

  test/emu/uidemo.py --board el71|s75 [--walk FILE]... [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

sys.path.insert(0, str(Path(__file__).resolve().parent))
import camera_input  # noqa: E402
import data_image  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402
import screen  # noqa: E402
from key_log import QEMU_KEYS, qemu_keys  # noqa: E402

SHORT_MS, LONG_MS = 120, 1500
SGOLD_KEYS = {'soft_left': 'SOFT_LEFT', 'soft_right': 'SOFT_RIGHT', 'center': 'NAV_CENTER', 'up': 'NAV_UP',
              'down': 'NAV_DOWN', 'left': 'NAV_LEFT', 'right': 'NAV_RIGHT', 'end': 'END_CALL', 'send': 'SEND',
              'app_switcher': 'BROWSER'}
SHOWN = re.compile(rb'ui: shown (\S+) keys (\d+)\r?\n')


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


REGISTERED = re.compile(rb'telephony: registered ')
# The cell found and camped on without a registration: limited service, with a signal.
CAMPED = re.compile(rb'telephony: unregistered (?!- )[^\r\n]* signal [1-9]')
# Every status telephony publishes (services/telephony/src/status.c).
STATUS = re.compile(rb'telephony: (?:off|searching|unregistered|registered|roaming|pin required|'
                    rb'gsm off) \S+ signal \d+')
# What the boot may do on the air, said once at telephony's start (services/telephony): "on", or
# "off" and "refused (<why>, block <id>, <-errno>)", both receive only (D38).
TRANSMIT = re.compile(rb'telephony: transmit (on|off|refused \([^)\r\n]*\))\r?\n')


def transmits(data):
    """Whether the last boot in serial log bytes may transmit, from its "telephony: transmit"
    line: True, False (receive only: the S68 until its transmit power chain is known, D38), or
    None before that line."""
    last = None
    for last in TRANSMIT.finditer(data):
        pass
    return None if last is None else last.group(1) == b'on'


def emulator_died(name):
    """The emulator's own fatal error, if it ended with one."""
    m = re.search(r'^qemu: fatal: .*$', (ROOT / 'build/run' / name / 'emu.log').read_text(errors='replace'), re.M)
    return f': the emulator ended with "{m[0]}"' if m else ''


def wait_registered(name, timeout=90):
    """Every image registers on the emulator's cell (D66), and the status bar's signal meter is
    dim until it has: a screenshot is taken once the boot's stack ("telephony: start", the last
    one in the log, so a restart is waited for again) has registered and the UI has drawn it: a
    "ui: shown" after it when the UI's trace is on (test-cfg trace=1), else a second for the
    redraw (the status event is drawn at the UI's next frame). A boot that may not transmit
    (transmits()) never registers: for it the cell camped on ("telephony: unregistered <operator>
    signal <n>", n > 0) is waited for instead. It must be the last status published: the stack
    can fall back to searching without starting again (after a settings reset), and the meter
    dims with it. None, or what is missing."""
    log = ROOT / 'build/run' / name / 'serial.log'
    deadline = emu.PhoneDeadline(name, timeout)
    while not deadline.expired():
        data = log.read_bytes() if log.exists() else b''
        start = data.rfind(b'telephony: start ')
        want = CAMPED if transmits(data) is False else REGISTERED
        last = None
        for last in STATUS.finditer(data, max(start, 0)):
            pass
        m = want.match(data, last.start()) if start >= 0 and last else None
        if m and SHOWN.search(data, m.end()):
            return None
        if m and not SHOWN.search(data):
            emu.phone_sleep(name, 1)
            return None
        time.sleep(0.2)
    if transmits(data) is False:
        return f'no cell camped on ("telephony: unregistered ... signal") within {timeout} s'
    return f'no "telephony: registered" within {timeout} s'


KEYS_SEEN = re.compile(rb'ui(?:-state)?: (?:shown )?\S+ keys (\d+)\r?\n')


def boot_screen_gone(name):
    """Waits for the boot screen to go (fw89 ui-state). False if it stays, or if "Battery low" is
    up: the emulated battery is emu.py's BATTERY_MV, above every board's low level."""
    log = ROOT / 'build/run' / name / 'serial.log'
    state = re.compile(rb'ui-state: (\S+) keys \d+')
    deadline = emu.PhoneDeadline(name, 30)
    while not deadline.expired():
        start = log.stat().st_size if log.exists() else 0
        emu_ok('serial', name, '--send', r'fw89 ui-state\r', '--expect',
               r'ui-state: \S+ keys \d+', '--timeout', 10)
        m = state.search(log.read_bytes(), start)
        if m and b'+boot' not in m.group(1):
            if b'+lowbattery' in m.group(1):
                print(f'{name}: "Battery low" is up', flush=True)
                return False
            return True
        time.sleep(0.5)
    print(f'{name}: the boot screen stayed up', flush=True)
    return False


class Phone:
    def __init__(self, name, board):
        self.board = board
        self.name = name
        self.log = ROOT / 'build/run' / name / 'serial.log'
        overlay = ROOT / f'boards/{board}.toml'
        if overlay.exists():
            self.keys = qemu_keys(board, tomllib.loads(overlay.read_text())['keys'])
        else:  # the SGOLD phones: tools/boardgen/boardgen.py's R65
            self.keys = {role: QEMU_KEYS[key] for role, key in SGOLD_KEYS.items()}
        self.keys.update({str(n): str(n) for n in range(10)})
        self.keys.update({'star': QEMU_KEYS['STAR'], 'hash': QEMU_KEYS['HASH']})
        self.releases = 0
        self.path = None
        self.traced = False
        self.bar_aside = False

    def size(self):
        return self.log.stat().st_size if self.log.exists() else 0

    def wait(self, pattern, start, timeout=30):
        """The first match of pattern in the serial log after byte start (polled)."""
        deadline = emu.PhoneDeadline(self.name, timeout)
        while not deadline.expired():
            m = pattern.search(self.log.read_bytes(), start)
            if m:
                return m
            time.sleep(0.1)
        return None

    def command(self, text):
        start = self.size()
        word = text.split()[0]
        if not emu_ok('serial', self.name, '--send', f'fw89 {text}\\r', '--expect',
                      rf'{word}: (OK(?: [^\r\n]*)?|FAIL[^\r\n]*)\r?\n', '--timeout', 30):
            return f'no answer to "fw89 {text}"'
        answer = re.compile(rf'{word}: (OK|FAIL)'.encode()).search(self.log.read_bytes(), start)
        if not answer or answer.group(1) == b'FAIL':
            return f'"fw89 {text}" failed'
        # The UI draws and traces the command's result after its answer; an earlier "ui: shown"
        # (a status event) may come before the change is drawn.
        m = self.wait(SHOWN, answer.end())
        if not m:
            return f'no "ui: shown" after "fw89 {text}"'
        self.path = m.group(1).decode()
        return None

    def key(self, spec):
        name, _, mode = spec.partition(':')
        if name not in self.keys:
            return f'no key for {name} on this board'
        start = self.size()
        hold = LONG_MS if mode == 'long' else int(mode) if mode.isdigit() else SHORT_MS
        if not emu_ok('key', self.name, f'{self.keys[name]}:{hold}'):
            return f'emu.py key {spec} failed'
        self.releases += 1
        m = self.wait(re.compile(rb'ui: shown (\S+) keys %d\r?\n' % self.releases), start)
        if not m:
            return f'no "ui: shown ... keys {self.releases}" after key {spec}'
        self.path = m.group(1).decode()
        return None

    def console(self, args):
        """`fw89 CMD SUB ...` (audio_cmd.c, media_cmd.c), which answers "CMD: SUB <error>"."""
        start = self.size()
        line = 'fw89 ' + ' '.join(args)
        if not emu_ok('serial', self.name, '--send', line + r'\r', '--expect',
                      rf'{args[0]}: {args[1]} -?\d+\r?\n', '--timeout', 30):
            return f'no answer to "{line}"'
        m = re.search(rb'%s: %s (-?\d+)\r?\n' % (args[0].encode(), args[1].encode()),
                      self.log.read_bytes()[start:])
        return None if m and m.group(1) == b'0' else f'"{line}" failed'

    def exists(self, folder, pattern, timeout=10):
        """A file in folder whose name matches pattern, by `fw89 card tree`, within timeout s."""
        deadline = emu.PhoneDeadline(self.name, timeout)
        while True:
            start = self.size()
            if not emu_ok('serial', self.name, '--send', rf'fw89 card tree {folder}\r', '--expect',
                          r'card: (tree done \d+|FAIL[^\r\n]*)\r?\n', '--timeout', 30):
                return f'no answer to "fw89 card tree {folder}"'
            text = self.log.read_bytes()[start:].decode(errors='replace')
            names = re.findall(r'card: tree \d+ [0-9A-Fa-f]{8} (.+?)\r?$', text, re.M)
            if any(re.search(pattern, n.split('/')[-1]) for n in names):
                return None
            if deadline.expired():
                return f'no file like {pattern} in {folder}: {names}'
            emu.phone_sleep(self.name, 1)

    def await_path(self, path, start):
        m = self.wait(re.compile(rb'ui: shown %s keys \d+\r?\n' % re.escape(path.encode())),
                      start, timeout=10)
        if not m:
            return f'no "ui: shown {path}" within 10 s'
        self.path = path
        return None


def shot_settled(name, out, golden, update, timeout=20):
    """A screen that changes by itself for a while (the camera's first frames after it starts):
    it must come to equal the golden within timeout s; with update, the golden is the screen
    once two shots in a row are the same. None, or what failed."""
    deadline = emu.PhoneDeadline(name, timeout)
    last = out.with_name(out.stem + '-last.png')
    diff = out.with_name(out.stem + '-diff.png')
    mask = golden.with_suffix('.mask.png')
    mask_args = ['--mask', mask] if mask.exists() else []
    same = 0
    while not deadline.expired():
        if update:
            if not emu_ok('shot', name, out):
                return f'screenshot {out.name} failed'
            same = same + 1 if last.exists() and emu_ok('compare', out, last) else 0
            if same == 2:
                golden.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(out, golden)
                last.unlink()
                return None
            shutil.copyfile(out, last)
        elif emu_ok('shot', name, out, '--compare', golden, '--diff', diff, *mask_args):
            return None
        time.sleep(0.5)
    return f'{out.name} did not settle on {golden.relative_to(ROOT)} in {timeout} s (diff: {diff})'


def emu_golden(board, name, update=False):
    """test/emu/<board>/goldens/NAME; for the C81, which has the S75's screen, the S75's unless it
    has one of its own (update: always its own path)."""
    own = ROOT / 'test/emu' / board / 'goldens' / name
    return ROOT / 'test/emu/s75/goldens' / name if board == 'c81' and not (update or own.exists()) else own


def host_golden(board, path, name):
    """The host tests' golden of the same step, or None. The S68 and C81 have the S75's screen."""
    golden = ROOT / 'test/host/ui/goldens' / {'s68': 's75', 'c81': 's75'}.get(board, board) / name
    return golden if path.parent.name == 'ui' and golden.exists() else None


def differs(out, golden, frame=False, titled=True, bar_aside=True):
    """None if the screenshot OUT is GOLDEN, or how it differs; the picture of it goes beside OUT."""
    if not golden.exists():
        return f'{out.name} has no golden {golden.relative_to(ROOT)}'
    actual, want = screen.load_rgb(out), screen.load_rgb(golden)
    if frame:
        result = screen.compare_frame(actual, want, titled)
    else:
        file = golden.with_suffix('.mask.png')
        mask = screen.load_mask(file) if file.exists() else None
        result = (screen.below_status if bar_aside else screen.compare)(actual, want, mask)
    if result.ok:
        return None
    err = f'{out.name} differs from {golden.relative_to(ROOT)}: {result.message}'
    if result.diff is not None:
        diff = out.with_name(out.stem + '-diff.png')
        screen.save_png(result.diff, diff)
        err += f' (diff: {diff})'
    return err


def shot_below_bar(name, out, golden, update, frame=False):
    """Takes a screenshot and compares it without the status bar (frame: as "shot-frame"); with
    update, writes the golden if it differs. None, or what failed."""
    if not emu_ok('shot', name, out):
        return f'screenshot {out.name} failed'
    err = differs(out, golden, frame)
    if err and update:
        golden.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(out, golden)
        return None
    return err


def shot(phone, a, out, golden, path, frame, titled):
    """Takes a screenshot and compares it, or updates its golden. None, or what failed."""
    if not emu_ok('shot', phone.name, out):
        return f'screenshot {out.name} failed'
    actual = screen.load_rgb(out)
    host = host_golden(a.board, path, out.name)
    if frame:
        same = lambda g: screen.compare_frame(actual, screen.load_rgb(g), titled)  # noqa: E731
    else:
        same = lambda g: screen.below_status(actual, screen.load_rgb(g))  # noqa: E731
    if host and same(host).ok:
        if a.update_goldens:
            golden.unlink(missing_ok=True)
        return None
    against = golden if golden.exists() or a.update_goldens or not host else host
    err = differs(out, against, frame, titled, phone.bar_aside or against == host)
    if err and a.update_goldens:
        golden.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(out, golden)
        return None
    return err


def walk(phone, a, rundir, failures, path):
    prefix = path.stem
    # The UI counts key releases from its start, those before the walk too: the count goes on from
    # the last one the log shows.
    counts = KEYS_SEEN.findall(phone.log.read_bytes()) if phone.log.exists() else []
    phone.releases = int(counts[-1]) if counts else phone.releases
    mark = phone.size()
    for lineno, raw in enumerate(path.read_text().splitlines(), 1):
        line = raw.split(' #')[0].strip()
        if not line or line.startswith('#'):
            continue
        op, *args = line.split()
        if op == 'host-only':
            continue
        if op == 'emu-only':
            op, *args = args
        where = f'{path.name}:{lineno}'
        err = None
        if op in ('cfg', 'status', 'alert'):
            cmd = {'cfg': 'test-cfg', 'status': 'ui-status', 'alert': 'ui-alert'}[op]
            if op == 'cfg' and not phone.traced:
                args = ['trace=1'] + args
                phone.traced = True
            err = phone.command(' '.join([cmd] + args))
        elif op == 'key':
            mark = phone.size()
            err = phone.key(args[0])
        elif op == 'max-pixels':
            key, limit = args
            frame = re.compile(rb'ui-stats: key (\S+) [^\r\n]* ms px (\d+) ').search(
                phone.log.read_bytes(), mark)
            if not frame or frame[1].decode() != key:
                err = f'no ui-stats frame for {key}'
            elif int(frame[2]) > int(limit):
                err = f'{key} sent {int(frame[2])} pixels, expected at most {limit}'
        elif op == 'max-latency':
            # The key's time from its scan to its frame on screen (queued + total), on the
            # phone's clock.
            key, limit = args
            frame = phone.wait(re.compile(rb'ui-stats: key (\S+) [^\r\n]* total ([\d.]+) ms '
                                          rb'[^\r\n]* queued ([\d.]+) ms'), mark, 10)
            if not frame or frame[1].decode() != key:
                err = f'no ui-stats frame for {key}'
            elif float(frame[2]) + float(frame[3]) > float(limit):
                err = (f'{key} took {float(frame[2]) + float(frame[3]):.1f} ms '
                       f'(queued {frame[3].decode()}), expected at most {limit}')
            else:
                print(f'latency {key} {float(frame[2]) + float(frame[3]):.1f} ms '
                      f'(queued {frame[3].decode()})', flush=True)
        elif op == 'type':
            for d in args[0]:
                err = err or phone.key(d)
        elif op == 'await':
            err = None if phone.path == args[0] else phone.await_path(args[0], mark)
        elif op == 'expect':
            if phone.path != args[0]:
                err = f'front is {phone.path}, expected {args[0]}'
        elif op in ('shot', 'shot-settled', 'shot-frame'):
            if getattr(a, 'keys_only', False):
                continue
            out = rundir / f'{prefix}-{args[0]}.png'
            golden = emu_golden(a.board, f'{prefix}-{args[0]}.png', a.update_goldens)
            if err := wait_registered(phone.name):
                pass
            elif op == 'shot-settled':
                err = shot_settled(phone.name, out, golden, a.update_goldens)
            else:
                err = shot(phone, a, out, golden, path, op == 'shot-frame', 'untitled' not in args)
        elif op == 'status-bar' and args == ['aside']:
            phone.bar_aside = True
        elif op == 'wait':
            pass  # host-only: the emulator's own time passes anyway
        elif op == 'log':
            if not phone.wait(re.compile(' '.join(args).encode()), mark, 60):
                err = f'no "{" ".join(args)}" in the serial log after the last key'
        elif op == 'saw' and args == ['screen', 'off']:
            if not phone.wait(re.compile(rb'powerd: screen off'), mark, 10):
                err = 'powerd did not turn the screen off'
        elif op == 'fw89':
            err = phone.console(args)
        elif op == 'ui':
            err = phone.command(' '.join(args))
        elif op == 'exists':
            err = phone.exists(args[0], args[1])
        elif op == 'sleep':
            emu.phone_sleep(phone.name, float(args[0]))
        else:
            err = f'unknown step {op}'
        if err:
            failures.append(f'{where}: {err}')
            if op not in ('shot', 'shot-frame', 'expect'):
                return


def check(a, base, trace_io=None):
    failures = []
    out = ROOT / 'build' / a.board
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board])
    name = a.name or f'ui-uidemo-{a.board}'
    flash = out / f'flash-test-{Path(name).name}.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base', base,
         '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    data_image.install_default_packages(a.board, flash, out / 'gen/flashmap.json')
    rundir = ROOT / 'build/run' / name
    camera = a.camera and camera_input.resolve(a.camera, out / f'camera-{Path(name).name}')
    run(EMU + ['start', name, '--device', a.device or f'siemens-{a.board}', '--flash', flash, '--serial']
        + (['--trace-io', trace_io] if trace_io else [])
        + (['--camera', camera] if camera else []))
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: bus OK', '--timeout', 90):
            return ['no "fw89_main: bus OK"']
        phone = Phone(name, a.board)
        # END held at power-on (the emulator's ONLINE start) also hides the keys on its input
        # line, NAV_UP and SEND (doc/hw/keypad.md fact 6): start once it is up.
        if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
                re.compile(rb'input: END released\r?\n'), 0, timeout=60):
            return ['no "input: END released"' + emulator_died(name)]
        if not boot_screen_gone(name):
            return ['the boot screen stayed up, or "Battery low" came up']
        for path in a.walk:
            phone.bar_aside = False
            walk(phone, a, rundir, failures, path)
        start = phone.size()
        if emu_ok('serial', name, '--send', r'fw89 ui-bench\r', '--expect',
                  r'ui-bench: heap [^\r\n]*\r?\n', '--timeout', 120):
            text = phone.log.read_bytes()[start:].decode(errors='replace')
            for line in text.splitlines():
                if line.startswith('ui-bench:'):
                    print(line.strip(), flush=True)
        else:
            failures.append('no "ui-bench" result')
    finally:
        emu_ok('stop', name)
    for line in phone.log.read_text(errors='replace').splitlines():
        if line.startswith('ui: FAIL') or line.startswith('fw89_main: ui -'):
            failures.append(line.strip())
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--walk', action='append', type=lambda s: Path(s).resolve(),
                   help='walk file, may be repeated (default: test/ui/shell.walk)')
    p.add_argument('--name', help='emulator instance (default: ui-uidemo-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--camera', help='what the camera sees: image:PNG, video:FILE or webcam; '
                   'image:bars, image:shapes, image:spot and video:clip are made by '
                   'test/emu/camera_input.py')
    p.add_argument('--device', help="emulator board (default siemens-BOARD), e.g. siemens-el71")
    p.add_argument('--memory-timing', action='store_true',
                   help='with the emulator\'s memory cost model: the closest to the handset\'s speed')
    shots = p.add_mutually_exclusive_group()
    shots.add_argument('--keys-only', action='store_true',
                       help='check keys and screen transitions without taking screenshots')
    shots.add_argument('--update-goldens', action='store_true',
                       help='write the screenshots to the goldens instead of comparing')
    a = p.parse_args()
    if a.memory_timing:
        os.environ['PMB887X_MEMORY_TIMING'] = '1'
    a.walk = a.walk or [ROOT / 'test/ui/shell.walk']
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'uidemo: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    walks = ' '.join(w.stem for w in a.walk)
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: {walks}')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
