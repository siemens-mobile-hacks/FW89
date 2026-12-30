#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A MIDlet killed from the switcher ends, and the next one starts fresh (doc/java.md).

Flashes build/<board>/ with test/java's hello.jar and spin.jar (a MIDlet whose thread and
destroyApp() compute without end), boots it and checks:
  - once the phone has registered on the emulator's cell, six times: spin.jar runs (the first
    time 4 s, longer than the watchdog's lease), the
    switcher (its key, then *) closes Java, and javad stops the VM: "stopped in N ms" by the
    phone's clock, within JAVA_MIDLET_STOP_MS plus a second; the free heap after the first is
    the baseline (a MIDlet's first run leaves its frame buffer), after each of the other five
    it is back there, and the next MIDlet would get the heap the first got ("fw89 free"
    midlet-heap: a block another service allocated during a run must not shrink it);
  - then hello.jar runs and the screen is test/emu/<board>/goldens/java-hello.png exactly;
  - Uninstall in Apps while such a MIDlet runs: Cancel, while the phone waits for its end, keeps
    the program; without Cancel its files go;
  - a run that does not take its stop (the debug images' file /data/fw89var/java/hang: its stop comes
    late) is reported stuck, and Java shows why instead of a MIDlet's screen; once it has
    ended, hello.jar runs and the screen is the golden again.
No "wdt:" line but the registrations in the whole run: no late lease renewal, no switch-off.
The instance is always stopped; the serial log is build/run/<name>/serial.log.

  test/emu/java_kill_test.py --board el71 [--name NAME] [--no-build]
"""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable

sys.path.insert(0, str(Path(__file__).resolve().parent))
from key_log import QEMU_KEYS, qemu_keys  # noqa: E402
from uidemo import boot_screen_gone, emu_golden, wait_registered  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, monitor, phone_sleep  # noqa: E402

CYCLES = 5
STOP_MS = 1000 + 1000  # JAVA_MIDLET_STOP_MS (java/java.h) and the next time slices
SPIN_FIRST_S = 4  # the first spin outlasts the watchdog's 2 s lease (platform/watchdog.h)
HEAP_SLACK = 64 * 1024  # what the other services allocate or free meanwhile
ANSI = re.compile(r'\x1b\[[0-9;]*m')
HEAP = re.compile(r'java: heap free (\d+) largest (\d+)')
MIDLET_HEAP = re.compile(r'fw89: free midlet-heap (\d+)')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name', help='emulator instance (default: java-kill-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    board, name = a.board, a.name or f'java-kill-{a.board}'
    out = ROOT / 'build/check' / f'java-kill-{board}'
    out.mkdir(parents=True, exist_ok=True)
    log_path = ROOT / 'build/run' / name / 'serial.log'
    failures = []

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)

    def emu(*args):
        return run([PY, 'tools/emu/emu.py', *args]).returncode == 0

    def mark():
        return log_path.stat().st_size

    def since(start):
        return [line for line in ANSI.sub('', log_path.read_bytes()[start:].decode(
            'utf-8', 'replace')).splitlines() if line.strip()]

    def wait(regex, start, timeout, interval=0.2):
        # emu.py serial --expect without --send searches the whole log: a line of an earlier
        # cycle would match.
        end = PhoneDeadline(name, timeout)
        while not end.expired():
            if any(re.search(regex, line) for line in since(start)):
                return True
            time.sleep(interval)
        print(f'java-kill: no {regex!r} within {timeout} s', flush=True)
        return False

    def send(line, expect, timeout=10):
        return emu('serial', name, '--send', line + r'\n', '--expect', expect,
                   '--timeout', str(timeout))

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)

    def heap():
        start = mark()
        send('fw89 java status', r'java: (OK|FAIL)')
        found = [m for line in since(start) if (m := HEAP.search(line))]
        return (int(found[-1].group(1)), int(found[-1].group(2))) if found else (0, 0)

    def midlet_heap():
        start = mark()
        send('fw89 free', r'fw89: free midlet-heap \d+')
        found = [m for line in since(start) if (m := MIDLET_HEAP.search(line))]
        return int(found[-1].group(1)) if found else 0

    def golden(what):
        shot = out / f'{what}.png'
        ok = emu('shot', name, shot) and emu('compare', shot,
                                             emu_golden(board, 'java-hello.png'))
        check(ok, f'java-kill: {what}: the screen is hello\'s (goldens/java-hello.png)')

    def uninstall(case):
        cancel = case == 'cancel'
        folder = f'/data/Java/{case}'
        path = f'{folder}/zz-{case}.jar'
        if not send(f'fw89 apps dir {folder}', 'apps: OK dir'):
            return False
        prepared = mark()
        # The previous MIDlet can leave a toast over Apps. Wait for the plain list to be shown.
        if not (send('fw89 apps wait', r'apps: (?:OK|FAIL) wait', 25)
                and 'apps: OK wait' in since(prepared)
                and send(f'fw89 j2me open {path}', 'SpinMIDlet: spinning', 30)
                and send('fw89 app-open apps', 'app-open: OK')
                and send('fw89 ui-state', r'(?:ui-state:|ui: shown) apps/apps keys \d+')
                and emu('key', name, keys['up'], keys['soft_left'])
                and send('fw89 ui-state', r'ui-state: apps/apps\+sheet keys \d+')
                and emu('key', name, keys['center'])
                and send('fw89 ui-state', r'ui-state: apps/program keys \d+')
                and emu('key', name, keys['soft_left'])
                and send('fw89 ui-state', r'ui-state: apps/program\+dialog keys \d+')):
            return False

        progress = mark()
        monitor(name, f'sendkey {keys["soft_left"]} 120')
        if not wait(r'^ui: shown apps/program\+progress keys \d+$', progress, 5, interval=0.02):
            return False
        after = mark()
        stopped = rf'^javad: {re.escape(path)} MIDlet +failed -4 in '
        info = r'^ui: shown apps/program keys \d+$'
        if cancel:
            # The usual key helper waits after the key, using most of the cancel window.
            monitor(name, f'sendkey {keys["soft_right"]} 120')
            if not wait(info, after, 5):
                return False
        if not wait(stopped, progress, 30):
            return False
        if cancel:
            lines = since(progress)
            closed = next(i for i, line in enumerate(lines) if re.match(info, line))
            ended = next(i for i, line in enumerate(lines) if re.match(stopped, line))
            if closed >= ended:
                print('java-kill: the progress screen stayed up until Java stopped', flush=True)
                return False
        elif not wait(r'^ui: shown apps/apps\+toast keys \d+$', progress, 10):
            return False

        at = mark()
        if not send('fw89 fs tree /data/Java', 'fs: tree done'):
            return False
        present = {m[1] for line in since(at) if (m := re.fullmatch(r'fs: tree (\S+) \d+', line))}
        files = {path, f'{folder}/zz-{case}.jad'}
        if cancel:
            # Back from Information and close Apps so the next case starts on the first row.
            if not emu('key', name, keys['soft_right'], keys['soft_right']):
                return False
        return (present & files) == (files if cancel else set())

    if not a.no_build:
        if run([PY, 'tools/fw89.py', 'build', '--board', board]).returncode != 0:
            sys.exit(f'FAIL {board}: java-kill: the build failed')
    roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
    keys = qemu_keys(board, roles)
    switcher = keys['app_switcher']
    left = keys['left']
    hash_key = QEMU_KEYS['HASH']
    data = Path(tempfile.mkdtemp(prefix='java-kill-data-'))
    try:
        (data / 'Java').mkdir()
        for f in ('hello.jar', 'hello.jad', 'spin.jar', 'spin.jad'):
            shutil.copyfile(ROOT / 'test/java' / f, data / 'Java' / f)
        # Each uninstall starts with its own fixture, under a name that Apps lists last.
        for case in ('cancel', 'confirm'):
            folder = data / 'Java' / case
            folder.mkdir()
            shutil.copyfile(ROOT / 'test/java/spin.jar', folder / f'zz-{case}.jar')
            (folder / f'zz-{case}.jad').write_text(
                f'MIDlet-Name: zz-{case}\nMIDlet-1: zz-{case}, , SpinMIDlet\n')
        flash = out / 'flash.bin'
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--data-dir', data,
                '--no-samples', '--out', flash]).returncode != 0:
            sys.exit(f'FAIL {board}: java-kill: the flash failed (is FW89_FULLFLASH_'
                     f'{board.upper()} set?)')
        emu('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial')
        try:
            emu('serial', name, '--expect', 'input: END released', '--timeout', '150')
            phone_sleep(name, 3)
            emu('serial', name, '--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
            check(boot_screen_gone(name), 'java-kill: boot screen gone, no "Battery low"')
            # The registration on the emulator's cell allocates too (about 220 KB on the S68).
            err = wait_registered(name)
            check(err is None, f'java-kill: on the network, registered or camped when receive only ({err or "ok"})')

            free0 = 0
            # Before any run: the MIDlet heap of a phone that has run nothing yet.
            midlet0 = midlet_heap()
            check(midlet0 > 0, f'java-kill: the MIDlet heap before the runs ({midlet0})')
            for i in range(CYCLES + 1):
                start = mark()
                ok = send('fw89 j2me run spin', 'SpinMIDlet: spinning', 30)
                phone_sleep(name, SPIN_FIRST_S if i == 0 else 1)
                emu('key', name, switcher)
                phone_sleep(name, 1)
                emu('key', name, left)
                time.sleep(0.5)
                emu('key', name, hash_key)
                ok = ok and wait(r'javad: stopped in \d+ ms', start, 30)
                lines = since(start)
                took = [int(m.group(1)) for line in lines
                        if (m := re.fullmatch(r'javad: stopped in (\d+) ms', line))]
                ended = any(re.match(r'javad: /data/Java/spin\.jar MIDlet +failed -4 in', line)
                            for line in lines)
                free, largest = heap()
                check(ok and ended and took and took[0] <= STOP_MS,
                      f'java-kill: kill {i} from the switcher ends the VM ({took} ms)')
                if i == 0:
                    free0 = free
                    print(f'java-kill: baseline heap free {free} largest {largest}', flush=True)
                else:
                    check(abs(free - free0) <= HEAP_SLACK,
                          f'java-kill: kill {i}: heap free {free} (baseline {free0}) largest '
                          f'{largest}')
                mh = midlet_heap()
                check(mh == midlet0, f'java-kill: kill {i}: the next MIDlet heap {mh} '
                                     f'(before the runs {midlet0})')

            ok = send('fw89 j2me run hello', 'HelloMIDlet: canvas', 30)
            phone_sleep(name, 2.5)
            check(ok, 'java-kill: hello starts after the kills')
            golden('after-kills')
            send('fw89 java stop', r'java: stop \d+ ms', 10)

            send('fw89 test-cfg trace=1 hold=0', 'test-cfg: OK')
            check(uninstall('cancel'), 'java-kill: cancelling uninstall keeps the running program')
            check(uninstall('confirm'), 'java-kill: confirming uninstall removes the running program')
            send('fw89 test-cfg trace=0 hold=1', 'test-cfg: OK')

            # A stop the VM does not take in time: stuck, and Java says so.
            send('fw89 fs write /data/fw89var/java/hang 1 0', r'fs: write .* ok', 10)
            stuck = mark()
            ok = send('fw89 j2me run spin', 'SpinMIDlet: spinning', 30)
            phone_sleep(name, 1)
            emu('key', name, switcher)
            phone_sleep(name, 1)
            emu('key', name, left)
            time.sleep(0.5)
            emu('key', name, hash_key)
            ok = ok and wait(r'javad: .* does not stop', stuck, 30)
            ok = ok and send('fw89 java status', 'java: status stuck', 5)
            check(ok, 'java-kill: a run that does not take its stop is reported stuck')
            start = mark()
            send('fw89 j2me open /data/Java/hello.jar', 'j2me: opened', 10)
            ok = send('fw89 ui-state', r'ui-state: j2me/run', 5)
            check(ok and not any('HelloMIDlet' in line for line in since(start)),
                  'java-kill: Java refuses to start another, and shows why')
            ok = wait(r'javad: /data/Java/spin\.jar MIDlet +failed', stuck, 30)
            ok = ok and send('fw89 j2me open /data/Java/hello.jar', 'HelloMIDlet: canvas', 30)
            phone_sleep(name, 2.5)
            check(ok, 'java-kill: hello starts once the stuck run has ended')
            golden('after-stuck')
            wdt = [line for line in since(0) if line.startswith('wdt:') and 'registered' not in line]
            check(not wdt, f'java-kill: the watchdog\'s lease kept on time while MIDlets spun {wdt}')
        finally:
            emu('stop', name)
    finally:
        shutil.rmtree(data, ignore_errors=True)
    for f in failures:
        print(f'FAIL {board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {board}: java-kill')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
