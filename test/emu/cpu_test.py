#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The CPU clock governor in the emulator (D70, doc/hw/clocks.md "Idle"), for one board.

FW89's debug flash with the sample music, booted with the serial console:
  1. idle: once the phone has registered on the emulator's cell, "fw89 cpu-info reset", then
     IDLE_MS of the phone's own time on the home screen. cpu-info must show at least
     IDLE_PCT % of that time waiting at 6.5 MHz, switches, and no switch slower than
     MAX_SWITCH_US.
  2. off: "fw89 governor off", OFF_MS: no switch, every wait at 208 MHz.
  3. on: "fw89 governor on", OFF_MS: switching again.
  4. audio: a sample through audiod ("fw89 audio play"): cpu-info shows audiod's request
     (audio=52) while it plays, with waits at 52 MHz and none at 6.5 MHz; after "audio stop" the
     request is gone; audiod counts no underrun.
Time is the phone's (cpu-info's ms), not the host's. The instance is always stopped.

  test/emu/cpu_test.py --board el71|s75|s68|c81 [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import wait_registered  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]

IDLE_MS, OFF_MS, PLAY_MS = 10000, 3000, 3000
IDLE_PCT = 50
MAX_SWITCH_US = 200
SAMPLE = '/data/music/samples/04-pocket-march.wav'

HEAD = re.compile(r'cpu-info: governor=(\w+) ms=(\d+) switches=(\d+) worst_down_us=(\d+) '
                  r'worst_up_us=(\d+)')
LEVEL = re.compile(r'cpu-info: level=([\d.]+) mhz=[\d.]+ waits=(\d+) ms=(\d+) pct=(\d+)')
REQUEST = re.compile(r'cpu-info: request (.*)')


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


class Console:
    def __init__(self, name):
        self.name = name
        self.log = ROOT / 'build/run' / name / 'serial.log'

    def send(self, line, expect, timeout=30):
        """The text after the command up to its last expected line, or None."""
        start = self.log.stat().st_size if self.log.exists() else 0
        if not emu_ok('serial', self.name, '--send', line + r'\r', '--expect', expect,
                      '--timeout', timeout):
            return None
        return self.log.read_bytes()[start:].decode(errors='replace')

    def info(self):
        text = self.send('fw89 cpu-info', r'cpu-info: request [^\r\n]*\r?\n')
        if text is None:
            return None
        h = HEAD.search(text)
        r = REQUEST.search(text)
        if not h or not r:
            return None
        levels = {m.group(1): {'waits': int(m.group(2)), 'ms': int(m.group(3)),
                               'pct': int(m.group(4))} for m in LEVEL.finditer(text)}
        return {'on': h.group(1) == 'on', 'ms': int(h.group(2)), 'switches': int(h.group(3)),
                'down': int(h.group(4)), 'up': int(h.group(5)), 'levels': levels,
                'request': dict(kv.split('=') for kv in r.group(1).split())}

    def reset(self):
        return self.send('fw89 cpu-info reset', r'cpu-info: reset\r?\n') is not None

    def after(self, ms):
        """cpu-info once the counts span ms of the phone's time."""
        for _ in range(600):
            i = self.info()
            if i is None or i['ms'] >= ms:
                return i
            time.sleep(0.5)
        return None


def show(tag, i):
    lv = ' '.join(f'{k}:{v["pct"]}%/{v["waits"]}' for k, v in i['levels'].items())
    print(f'{tag}: ms={i["ms"]} switches={i["switches"]} worst_down_us={i["down"]} '
          f'worst_up_us={i["up"]} {lv} request {i["request"]}', flush=True)


def check(a, base):
    failures = []
    flash = ROOT / 'build' / f'{a.board}-debug' / 'flash-test-cpu.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    audio_dir = flash.parent / 'cpu-data'
    tracks = audio_dir / 'music/samples'
    run([sys.executable, ROOT / 'tools/samples/gen.py', '--out', tracks])
    (tracks / 'PROVENANCE').unlink()
    run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--data-dir', audio_dir, '--out', flash])
    name = a.name or f'cpu-test-{a.board}'
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'])
    c = Console(name)
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: ui 0', '--timeout', 90):
            return ['no "fw89_main: ui 0"']
        err = wait_registered(name)
        if err:
            return [err]

        if not c.reset():
            return ['no answer to "cpu-info reset"']
        i = c.after(IDLE_MS)
        if i is None:
            return ['idle: no cpu-info']
        show('idle', i)
        low = i['levels'].get('6.5', {'pct': 0})
        if not i['on'] or low['pct'] < IDLE_PCT:
            failures.append(f'idle: {low["pct"]} % at 6.5 MHz, expected at least {IDLE_PCT} %')
        if i['switches'] == 0:
            failures.append('idle: no switch')
        if max(i['down'], i['up']) > MAX_SWITCH_US:
            failures.append(f'idle: a switch took more than {MAX_SWITCH_US} us')

        if c.send('fw89 governor off', r'governor: off\r?\n') is None or not c.reset():
            return failures + ['off: no answer']
        i = c.after(OFF_MS)
        if i is None:
            return failures + ['off: no cpu-info']
        show('off', i)
        waits_low = sum(v['waits'] for k, v in i['levels'].items() if k != '208')
        if i['on'] or i['switches'] or waits_low:
            failures.append('off: waits below 208 MHz')

        if c.send('fw89 governor on', r'governor: on\r?\n') is None or not c.reset():
            return failures + ['on: no answer']
        i = c.after(OFF_MS)
        if i is None:
            return failures + ['on: no cpu-info']
        show('on', i)
        if not i['on'] or not i['switches']:
            failures.append('on: no switch')

        if c.send('fw89 audio stats reset', r'audio: [^\r\n]*\r?\n') is None:
            return failures + ['audio: no answer to "audio stats reset"']
        text = c.send(f'fw89 audio play {SAMPLE}', r'audio: play -?\d+\r?\n')
        if text is None or not re.search(r'audio: play 0', text):
            return failures + [f'audio: "audio play {SAMPLE}" failed']
        if c.send('fw89 audio status', r'audio: status state=playing') is None:
            return failures + ['audio: not playing']
        c.reset()
        i = c.after(PLAY_MS)
        if i is None:
            return failures + ['audio: no cpu-info']
        show('audio', i)
        if i['request'].get('audio') != '52':
            failures.append(f'audio: request {i["request"].get("audio")} while playing, not 52')
        if i['levels'].get('6.5', {}).get('waits') or not i['levels'].get('52', {}).get('waits'):
            failures.append('audio: waits at 6.5 MHz or none at 52 MHz while playing')
        text = c.send('fw89 audio stats', r'audio: stats [^\r\n]*\r?\n')
        m = re.search(r'audio: stats underruns=(\d+)', text or '')
        print(m.group(0) if m else 'audio: no stats line', flush=True)
        if not m or int(m.group(1)):
            failures.append('audio: underruns while the governor ran')
        c.send('fw89 audio stop', r'audio: stop -?\d+\r?\n')
        for _ in range(20):
            i = c.info()
            if i and i['request'].get('audio') == '-':
                break
            time.sleep(0.5)
        if not i or i['request'].get('audio') != '-':
            failures.append('audio: the request stays after "audio stop"')
    finally:
        emu_ok('stop', name)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: cpu-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'cpu_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: cpu governor')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
