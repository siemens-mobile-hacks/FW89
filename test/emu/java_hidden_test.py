#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A minimized MIDlet lets the phone idle at 6.5 MHz (D70), on the image.

Flashes build/<board>/ with test/java's tick.jar (a MIDlet whose own thread ticks every
100 ms and prints every 20 ticks how long they took by the phone's clock), boots it and, once
the phone has registered on the emulator's cell (layer 1 holds 52 MHz until then), checks:
  - shown: "fw89 j2me run tick"; cpu-info shows javad's request java=52 and no wait at 6.5 MHz
    over SHOWN_MS of the phone's time;
  - the open switcher in front of it: the MIDlet's canvas gets hideNotify(), and showNotify()
    when it is closed;
  - minimized (END: the idle screen): the canvas is told, javad logs "hidden", the request is gone (java=-),
    the waits are at 6.5 MHz now (at least HIDDEN_PCT % of HIDDEN_MS, more than at 52 MHz; the
    rest is the emulated VM running), and the MIDlet's ticks go on: every 20 of them took
    TICKS_MS to TICKS_MAX_MS;
  - back (the switcher's key, then its centre key on Java): the canvas is told, javad logs "shown", java=52 again,
    frames are drawn again (two screenshots a second apart differ) and a key reaches the
    MIDlet ("TickMIDlet: key 53") and changes its screen;
  - after "fw89 java stop" the request is gone;
  - paused when minimized, at once and after the delay: the canvas is told before the VM parks,
    the ticks stop, and they go on after the return.
The instance is always stopped; the serial log is build/run/<name>/serial.log.

  test/emu/java_hidden_test.py --board el71|s75|s68|c81 [--name NAME] [--no-build]
"""

import argparse
import re
import shutil
import subprocess
import sys
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cpu_test import Console, show  # noqa: E402
from key_log import QEMU_KEYS, qemu_keys  # noqa: E402
from uidemo import wait_registered  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402

SHOWN_MS, HIDDEN_MS = 4000, 8000
HIDDEN_PCT = 10
TICKS_MS, TICKS_MAX_MS = 1950, 3000
ANSI = re.compile(r'\x1b\[[0-9;]*m')
TICKS = re.compile(r'TickMIDlet: ticks \d+ in (\d+) ms')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name', help='emulator instance (default: java-hidden-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    board, name = a.board, a.name or f'java-hidden-{a.board}'
    out = ROOT / 'build/check' / f'java-hidden-{board}'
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

    def wait(regex, start, timeout):
        end = PhoneDeadline(name, timeout)
        while not end.expired():
            if any(re.search(regex, line) for line in since(start)):
                return True
            time.sleep(0.2)
        print(f'java-hidden: no {regex!r} within {timeout} s', flush=True)
        return False

    def send(line, expect, timeout=10):
        return emu('serial', name, '--send', line + r'\n', '--expect', expect,
                   '--timeout', str(timeout))

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)

    def measure(tag, ms):
        c.reset()
        i = c.after(ms)
        if i:
            show(f'java-hidden: {tag}', i)
        return i

    def differ(x, y):
        return emu('shot', name, x) and (phone_sleep(name, 1) is None) and emu('shot', name, y) and \
            run([PY, 'tools/emu/emu.py', 'compare', x, y]).returncode != 0

    if not a.no_build:
        if run([PY, 'tools/fw89.py', 'build', '--board', board]).returncode != 0:
            sys.exit(f'FAIL {board}: java-hidden: the build failed')
    roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
    keys = qemu_keys(board, roles)
    data = out / 'data'
    shutil.rmtree(data, ignore_errors=True)
    (data / 'Java').mkdir(parents=True)
    for f in ('tick.jar', 'tick.jad'):
        shutil.copyfile(ROOT / 'test/java' / f, data / 'Java' / f)
    flash = out / 'flash.bin'
    if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--data-dir', data,
            '--no-samples', '--out', flash]).returncode != 0:
        sys.exit(f'FAIL {board}: java-hidden: the flash failed (is FW89_FULLFLASH_'
                 f'{board.upper()} set?)')
    emu('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial')
    c = Console(name)
    try:
        emu('serial', name, '--expect', 'input: END released', '--timeout', '150')
        phone_sleep(name, 3)
        emu('serial', name, '--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
        err = wait_registered(name)
        check(err is None, f'java-hidden: on the network, registered or camped when receive only ({err or "ok"})')

        ok = send('fw89 j2me run tick', 'TickMIDlet: ticking', 30)
        check(ok, 'java-hidden: tick.jar runs')
        phone_sleep(name, 2)
        i = measure('shown', SHOWN_MS)
        check(i is not None and i['request'].get('java') == '52' and
              not i['levels'].get('6.5', {}).get('waits'),
              'java-hidden: shown, javad holds 52 MHz: no wait at 6.5 MHz')

        start = mark()
        emu('key', name, keys['app_switcher'])
        ok = wait(r'TickMIDlet: covered', start, 10)
        emu('key', name, keys['soft_right'])
        ok = ok and wait(r'TickMIDlet: seen', start, 10)
        ok = ok and not any('javad: hidden' in line for line in since(start))
        check(ok, 'java-hidden: the MIDlet hears of the switcher in front of it, and of its end')

        start = mark()
        emu('key', name, keys['end'])
        ok = wait(r'javad: hidden', start, 10) and wait(r'TickMIDlet: covered', start, 10)
        ok = ok and send('fw89 ui-state', r'ui-state: home', 5)
        check(ok, 'java-hidden: END leaves the MIDlet running in the background')
        start = mark()
        i = measure('hidden', HIDDEN_MS)
        low = i['levels'].get('6.5', {}).get('pct', 0) if i else 0
        mid = i['levels'].get('52', {}).get('pct', 0) if i else 0
        check(i is not None and i['request'].get('java') == '-' and low >= HIDDEN_PCT and
              low > mid, f'java-hidden: minimized, no java request: {low} % at 6.5 MHz (at least '
              f'{HIDDEN_PCT} %), {mid} % at 52')
        took = [int(m.group(1)) for line in since(start) if (m := TICKS.search(line))]
        check(len(took) >= 2 and all(TICKS_MS <= t <= TICKS_MAX_MS for t in took),
              f'java-hidden: the MIDlet\'s own thread keeps time while minimized: 20 ticks in '
              f'{took} ms')

        start = mark()
        emu('key', name, keys['app_switcher'])
        phone_sleep(name, 1)
        emu('key', name, keys['center'])
        ok = wait(r'javad: shown', start, 10) and wait(r'TickMIDlet: seen', start, 10)
        ok = ok and send('fw89 ui-state', r'ui-state: j2me/run', 5)
        i = c.info()
        if i:
            show('java-hidden: back', i)
        check(ok and i is not None and i['request'].get('java') == '52',
              'java-hidden: back in front, javad holds 52 MHz again')
        phone_sleep(name, 1)
        check(differ(out / 'back-1.png', out / 'back-2.png'),
              'java-hidden: frames are drawn again')
        start = mark()
        emu('shot', name, out / 'before-key.png')
        emu('key', name, '5')
        ok = wait(r'TickMIDlet: key 53', start, 10)
        time.sleep(0.5)
        ok = ok and emu('shot', name, out / 'after-key.png') and run(
            [PY, 'tools/emu/emu.py', 'compare', out / 'before-key.png',
             out / 'after-key.png']).returncode != 0
        check(ok, 'java-hidden: a key reaches the MIDlet and changes its screen')

        send('fw89 java stop', r'java: stop \d+ ms', 10)
        i = c.info()
        check(i is not None and i['request'].get('java') == '-',
              'java-hidden: the run\'s end drops the request')

        for mode in ('pause', 'delay'):
            ok = send(f'fw89 j2me background tick {mode}', f'j2me: background tick {mode} 0', 10)
            ok = ok and send('fw89 j2me run tick', 'TickMIDlet: ticking', 30)
            check(ok, f'java-hidden: launch with {mode}')
            if not ok:
                break
            start = mark()
            emu('key', name, keys['end'])
            if mode == 'delay':
                phone_sleep(name, 3)
                lines = since(start)
                check(any(TICKS.search(line) for line in lines) and
                      not any('javad: parked' in line for line in lines),
                      'java-hidden: the MIDlet runs during the grace period')
            ok = wait(r'javad: parked', start, 12)
            told = '\n'.join(since(start)).partition('javad: parked')[0]
            check(ok and 'TickMIDlet: covered' in told,
                  f'java-hidden: {mode}: the MIDlet hears of it before it is parked')
            start = mark()
            phone_sleep(name, 3)
            check(ok and not any(TICKS.search(line) for line in since(start)),
                  f'java-hidden: {mode} parks the MIDlet')
            if mode == 'pause':
                emu('key', name, keys['app_switcher'])
                phone_sleep(name, 1)
                emu('key', name, keys['center'])
                check(wait(r'javad: unparked', start, 10) and wait(TICKS.pattern, start, 10),
                      'java-hidden: the MIDlet ticks again on return')
            check(send('fw89 java stop', r'java: stop \d+ ms', 10),
                  f'java-hidden: stop after {mode}')
    finally:
        emu('stop', name)
    for f in failures:
        print(f'FAIL {board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {board}: java-hidden')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
