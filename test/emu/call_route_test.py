#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A call's sound route (doc/audiod.md, "Calls"): earpiece, loudspeaker, headsets and mute.

`fw89 audio call on` makes audiod take the phone for in a call, without a network. The call is then
moved to the loudspeaker, muted, given another level, and headsets are plugged and pulled under it.
Each step's PMIC audio writes and DSP commands are compared with tools/audio_scripts.py's
simulation of the stock's own requests on the base fullflash's script, one simulation for the
whole session (as test/emu/audio_route_test.py). No speech: the emulator has no network here.

  test/emu/call_route_test.py --board el71|s75|s68|c81 [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'test/emu'))
import audio_scripts as A  # noqa: E402
from audio_route_test import (EMU, PY, Oracle, Session, compare, emu, run, script_events,  # noqa: E402
                              serial, trace_events)

FORMAT_CALL, HANDSFREE, HSET_MONO, HSET_ST, UPLINK = 1, 2, 7, 8, 1
STEPS = (2, 5, 9, 13, 16)  # doc/hw/audio-scripts.md fact 64


def selectors(output, level, muted):
    s = dict(format=FORMAT_CALL, volume=STEPS[level - 1] - 1, audiomute=UPLINK if muted else 0)
    if output == 'loudspeaker':
        s['mmiopt'] = HANDSFREE
    elif output != 'earpiece':
        s.update(action=1, wiredacc=HSET_MONO if output == 'mono' else HSET_ST)
    v = [0] * 15
    for k, x in s.items():
        v[A.SEL_INDEX[k] - 1] = x
    return v


class Call:
    """The call as audiod should have it, and the requests that take it there."""

    def __init__(self, oracle, level):
        self.oracle, self.level, self.route = oracle, level, None

    def request(self, entry, route):
        sel = selectors(*route)
        return self.oracle.request(entry, sel, sel[A.SEL_INDEX['action'] - 1])

    def to(self, output, muted):
        before, self.route = self.route, output and (output, self.level, muted)
        if before == self.route:
            return []
        if before and self.route and (before[0], before[2]) == (output, muted):
            return self.request(0x14, self.route)
        return ((self.request(0x11, before) if before else []) +
                (self.request(0x10, self.route) if self.route else []))


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    board, name = a.board, a.name or f'call-route-{a.board}'
    base = os.environ.get(f'FW89_FULLFLASH_{board.upper()}')
    if not base or not Path(base).exists():
        print(f'SKIP {board}: call-route: no FW89_FULLFLASH_{board.upper()}')
        return 0
    failures = []

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)

    if not a.no_build and run([PY, 'tools/fw89.py', 'build', '--board', board]).returncode != 0:
        sys.exit(f'FAIL {board}: call-route: the build failed')
    flash = ROOT / 'build/check' / name / 'flash.bin'
    flash.parent.mkdir(parents=True, exist_ok=True)
    if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--no-samples',
            '--out', flash]).returncode != 0:
        sys.exit(f'FAIL {board}: call-route: the flash failed')
    ses = Session(name)
    log = ROOT / 'build/run' / name / 'serial.log'
    run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
               '--gsm', 'off', '--trace-io', 'DSP,PMIC', '--trace-time'])

    def step(what, action, events, want):
        """action, then the log's last word on the call, then the trace of the step."""
        t0, seen = ses.mark(), len(log.read_bytes())
        action()
        end = emu.PhoneDeadline(name, 60)
        text = ''
        while not end.expired() and want not in text:
            time.sleep(0.2)
            text = log.read_bytes()[seen:].decode(errors='replace').replace('\r', '')
        check(want in text, f'{what}: "{want.strip()}"')
        # The trace can lag the console. Keep this step open until its writes reach the file.
        emu.phone_sleep(name, 1)
        deadline = emu.PhoneDeadline(name, 5)
        expected = len(script_events(events))
        while True:
            recorded = trace_events(ses.trace, t0, ses.mark())
            if len(recorded) >= expected or deadline.expired():
                break
            time.sleep(0.1)
        compare(what, events, recorded, check)

    def console(args):
        return lambda: serial(name, f'fw89 audio {args}', r'audio: call\S* -?\d+\r?\n')

    def plug(accessory):
        return lambda: subprocess.run(EMU + ['mon', name, 'qom-set',
                                             '/machine/peripheral/IO_CONNECTOR', 'accessory',
                                             accessory], cwd=ROOT, stdout=subprocess.DEVNULL)

    try:
        if subprocess.run(EMU + ['wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout',
                                 '180'], cwd=ROOT).returncode != 0:
            sys.exit(f'FAIL {board}: call-route: no boot')
        emu.phone_sleep(name, 3)
        # Or a headset takes the console's lines (doc/hw/accessory.md fact 14).
        serial(name, 'fw89 audio keep-uart', r'audio: keep-uart\r?\n')
        level = int(re.search(r'call_volume=(\d)', serial(
            name, 'fw89 audio status', r'call_volume=\d+\r?\n') or 'call_volume=3').group(1))
        call = Call(Oracle(base), level)
        off = 'audiod: handset call off 0'

        def on(output, muted=False):
            words = {'mono': 'headset', 'stereo': 'headset'}.get(output, output)
            return f'audiod: call on the {words} level {call.level}{" muted" if muted else ""}\n'

        serial(name, 'fw89 audio call 1 0', r'audio: call -\d+\r?\n')  # no call: refused
        step('answered', console('call on'), call.to('earpiece', False), on('earpiece'))
        step('loudspeaker', console('call 1'), call.to('loudspeaker', False), on('loudspeaker'))
        step('muted', console('call -1 1'), call.to('loudspeaker', True), on('loudspeaker', True))
        call.level = 5
        step('louder', console('call-vol 5'), call.to('loudspeaker', True), on('loudspeaker', True))
        step('back to the earpiece', console('call 0'), call.to('earpiece', True),
             on('earpiece', True))
        step('stereo headset', plug('headset-stereo'), call.to('stereo', True), on('stereo', True))
        step('unmuted', console('call -1 0'), call.to('stereo', False), on('stereo'))
        step('headset pulled', plug('data-cable'), call.to('earpiece', False), on('earpiece'))
        step('loudspeaker again', console('call 1'), call.to('loudspeaker', False),
             on('loudspeaker'))
        step('mono headset', plug('headset-mono'), call.to('mono', False), on('mono'))
        step('over', console('call off'), call.to(None, False), off)
        step('the next call', console('call on'), call.to('mono', False), on('mono'))
        step('over again', console('call off'), call.to(None, False), off)
        info = serial(name, 'fw89 dsp-info', r'dsp-info: route [^\r\n]*\r?\n', 15) or ''
        m = re.search(r'dsp-info: route state=(-?\d+)[^\r\n]* errors=(\d+)', info)
        check(m is not None and m.group(1) == '0' and m.group(2) == '0',
              'route: ' + (m.group(0) if m else 'no dsp-info route line'))
    finally:
        run(EMU + ['stop', name])
    print('FAIL' if failures else 'PASS', f'{board}: call-route', '; '.join(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
