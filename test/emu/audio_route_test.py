#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Audio routing acceptance (D85): FW89's script requests against the stock's script.

FW89's debug image runs in the emulator with `--trace-io DSP,PMIC --trace-time` and plays:
  - tones through the PCM player ("fw89 tone"), on the loudspeaker: every rate family (32, 44.1
    and 48 kHz) in mono and stereo, and volume changes halfway (up, down, to the mute step);
  - a MIDI file through audiod and the synth (the stock switch-on melody's request: Format
    SSE160 on the loudspeaker);
  - EL71: the headset tone (the play/pause key; the console is gone) on a stereo and on a mono
    headset, which have routes of their own (doc/hw/audio-scripts.md fact 65).
For each one the trace's PMIC audio writes (0x40-0x5C) and pipe 1/2 DSP commands are compared
with tools/audio_scripts.py's simulation of the same requests on the base fullflash's script
(its Sim), as two ordered streams (doc/hw/audio-scripts.md
fact 26). The player's own commands (DCONF_PCMA with word 2 set, the synth's waves) are left
out of both. One simulation runs through a session, so the state the stock keeps between
requests (the ASP rule's last result, JTAB counters 6 and 7) carries over as on the phone.

Without a fullflash (FW89_FULLFLASH_<BOARD>) it prints SKIP and exits 0. Nothing it reads or
prints from the fullflash may be committed; the trace stays in build/run/<name>/.

  test/emu/audio_route_test.py --board el71|s75|s68|c81 [--name N] [--no-build] [--only tones|midi|headset]
"""
import argparse
import copy
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'test/emu'))
import audio_scripts as A  # noqa: E402
from midi_test import test_mid  # noqa: E402
from key_log import qemu_keys  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

PY = sys.executable
EMU = [PY, str(ROOT / 'tools/emu/emu.py')]
PLAY_PAUSE_BOARDS = ('el71',)


def play_pause_key(board):
    """The key with boards/BOARD.toml's play_pause role, by the emulator's name for its contact."""
    roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
    return qemu_keys(board, {'play_pause': roles['play_pause']})['play_pause']
SCRIPT_DSP = {25, 36, 37, 40, 41, 42, 43, 44, 45, 49, 50, 52}
FREQ = 1000  # inside every loudspeaker graph's passband
# (rate, channels, step, step halfway or 0)
TONES = [(32000, 1, 10, 0), (32000, 2, 10, 0), (44100, 1, 10, 0), (44100, 2, 2, 16),
         (48000, 1, 16, 1), (48000, 2, 10, 5)]
MIDI_CHANNELS = {"el71": 2, "s75": 1, "s68": 1, "c81": 1}  # platform/dsp/personality.c, dsp-midi.md fact 6
ACTION, WIRED, HSET_MONO, HSET_ST, FORMAT_PCM0, FORMAT_SSE160 = 2, 5, 7, 8, 10, 4
SM_VOICE = {32000: 6, 44100: 7, 48000: 8}
# The PCM player's stop starts with its own DCONF_PCMA on pipe 2 (doc/hw/dsp-audio-el71.md
# fact 11), which looks like the script's: expected here, before "off".
PCM_STOP = [('dsp', 45, 2, [0x0280, 0xD6DB, 0x0000, 0x0400])]


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)


def serial(name, line, expect, timeout=60):
    r = subprocess.run(EMU + ['serial', name, '--send', line + r'\r', '--expect', expect,
                              '--timeout', str(timeout)], cwd=ROOT, capture_output=True, text=True)
    return r.stdout if r.returncode == 0 else None


class Oracle:
    """The stock's requests as FW89 makes them (platform/dsp/routing.c): the selectors of
    fact 24 and the ASP rule of fact 16, on one Sim for the session."""

    def __init__(self, fullflash):
        self.sim = A.Sim(A.load(fullflash)[0], [0] * 15)
        self.last_zero = False

    def sel(self, fmt, rate, channels, step, headset):
        """headset: False, True (stereo) or HSET_MONO."""
        s = [0] * 15
        s[A.SEL_INDEX['format'] - 1] = fmt
        s[ACTION - 1] = 1 if headset else 0
        if headset:
            s[WIRED - 1] = HSET_ST if headset is True else headset
        s[A.SEL_INDEX['volume'] - 1] = step - 1
        s[A.SEL_INDEX['smvoice'] - 1] = SM_VOICE[rate]
        s[A.SEL_INDEX['samplechn'] - 1] = 1 if channels == 2 else 0
        return s

    def request(self, entry, sel, device):
        sim = self.sim
        sim.sel = list(sel)
        if entry != 0x14:
            dry = copy.deepcopy(sim)
            dry.events = []
            d = list(sel)
            d[A.SEL_INDEX['asp'] - 1] = 2
            dry.counters[:6] = [0] * 6
            dry.bank, dry.absolute, dry.asp_value = 0, False, 0
            dry.walk(0x14, d, dry=True)
            zero = dry.asp_value == 0
            asp = 1 if device in (1, 2, 3, 7, 8) else 2 if zero and not self.last_zero else 0
            self.last_zero = zero
            sim.sel[A.SEL_INDEX['asp'] - 1] = asp
        start = len(sim.events)
        sim.request(entry)
        return sim.events[start:]

    def gain(self, headset, step):
        """The gain code a PCM user gets at a step (platform/dsp/routing.c audio_route_gain)."""
        sim = copy.deepcopy(self.sim)
        sim.events = []
        sim.sel = self.sel(FORMAT_PCM0, 44100, 2, step, headset)
        sim.request(0x14)
        reg = 0x53 if headset else 0x50
        writes = [e[2] for e in sim.events if e[0] == 'pmic' and e[1] == reg]
        return writes[-1] & 0x3F if writes else 0x39

    def audiod_step(self, headset, level):
        """audiod's step for a volume level (services/audiod/src/pipeline.c audiod_volume_map,
        out_dsp.c's dB per step)."""
        if level == 0:
            return 1
        top = self.gain(headset, 16)
        db10 = [0, -1000, -1000] + [0] * 14
        for s in range(2, 17):
            db10[s] = -15 * (self.gain(headset, s) - top)
        lo, hi = db10[2], db10[16]
        target = lo + ((hi - lo) * (level - 1) * 2 + 19) // 38
        s = 2
        while s < 16 and db10[s] < target:
            s += 1
        return s

    def play(self, sel, device, step2=0, player_stop=()):
        ev = self.request(0x10, sel, device)
        if step2:
            sel = list(sel)
            sel[A.SEL_INDEX['volume'] - 1] = step2 - 1
            ev += self.request(0x14, sel, device)
        return ev + list(player_stop) + self.request(0x11, sel, device)


def script_events(events):
    return [e for e in events if e[0] in ('pmic', 'dsp')]


def trace_events(path, start, end):
    """The routing part of the trace between two byte offsets."""
    with open(path, 'rb') as f:
        f.seek(start)
        part = f.read(end - start)
    with tempfile.NamedTemporaryFile('wb', suffix='.log', delete=False) as t:
        t.write(part)
    try:
        ev = A.read_trace(t.name)
    finally:
        os.unlink(t.name)
    out = []
    for _, e in ev:
        if e[0] == 'pmic' and 0x40 <= e[1] <= 0x5C:
            out.append((0, e))
        elif e[0] == 'dsp' and e[1] in SCRIPT_DSP:
            out.append((0, e))
    return out


def compare(what, sim_ev, trace_ev, check):
    ok, lines = A.compare(script_events(sim_ev), trace_ev)
    counts = [l for l in lines if l.startswith(('dsp:', 'pmic:'))]
    check(ok, f'{what}: ' + '; '.join(counts))
    if not ok:
        for l in lines:
            if l.startswith('  '):
                print('   ', l.strip())


class Session:
    def __init__(self, name):
        self.name = name
        self.trace = ROOT / 'build/run' / name / 'trace.log'

    def mark(self):
        return self.trace.stat().st_size if self.trace.exists() else 0


def tones(board, ses, oracle, check):
    for rate, ch, step, step2 in TONES:
        what = f'tone {rate} Hz {ch} ch step {step}' + (f' -> {step2}' if step2 else '')
        t0 = ses.mark()
        out = serial(ses.name, f'fw89 tone {FREQ} 1 {step} speaker {rate} {ch}'
                     + (f' {step2}' if step2 else ''), r'tone: (done|FAIL)[^\r\n]*\r?\n', 30)
        time.sleep(0.5)
        check(out is not None and 'tone: done' in out,
              f'{what}: played' + ('' if out and 'tone: done' in out else f' ({out})'))
        sel = oracle.sel(FORMAT_PCM0, rate, ch, step, False)
        compare(what, oracle.play(sel, 0, step2, PCM_STOP), trace_events(ses.trace, t0, ses.mark()), check)


def midi(board, ses, oracle, check):
    t0 = ses.mark()
    out = serial(ses.name, 'fw89 audio play /data/route_test.mid', r'audio: play -?\d+\r?\n')
    check(out is not None and 'audio: play 0' in out, 'midi: play')
    step = None
    end = emu.PhoneDeadline(ses.name, 20)
    state = 'playing'
    while not end.expired() and state != 'stopped':
        time.sleep(0.5)
        st = serial(ses.name, 'fw89 audio status', r'audio: status [^\r\n]*\r?\n', 15) or ''
        m = re.search(r'state=(\w+).*? volume=(\d+)', st)
        if m:
            state, step = m.group(1), int(m.group(2))
    time.sleep(0.5)
    check(state == 'stopped' and step is not None, f'midi: played to the end at volume {step}')
    step = oracle.audiod_step(False, step or 0)
    sel = oracle.sel(FORMAT_SSE160, 32000, MIDI_CHANNELS[board], step, False)
    compare('midi', oracle.play(sel, 0), trace_events(ses.trace, t0, ses.mark()), check)


def headset(board, flash, base_name, kind, oracle, check):
    name = f'{base_name}-{kind}'
    ses = Session(name)
    run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--gsm', 'off',
               '--accessory', f'headset-{kind}', '--trace-io', 'DSP,PMIC', '--trace-time'])
    try:
        # No console: wait for the boot's PMIC audio set-up, then a quiet second.
        end = emu.PhoneDeadline(name, 120)
        while not end.expired() and not (ses.trace.exists() and
                                              b'WRITE[1] 5A: 03' in ses.trace.read_bytes()):
            emu.phone_sleep(name, 1)
        emu.phone_sleep(name, 15)
        t0 = ses.mark()
        subprocess.run(EMU + ['key', name, play_pause_key(board) + ':1000'], cwd=ROOT)
        emu.phone_sleep(name, 8)
        # The debug build's headset tone: 440 Hz, 3 s, 44.1 kHz mono at the start step.
        step = 10
        sel = oracle.sel(FORMAT_PCM0, 44100, 1, step, HSET_MONO if kind == 'mono' else True)
        compare(f'{kind} headset tone', oracle.play(sel, 1, 0, PCM_STOP), trace_events(ses.trace, t0, ses.mark()),
                check)
    finally:
        run(EMU + ['stop', name])


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name', help='emulator instance (default: route-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--only', choices=('tones', 'midi', 'headset'))
    a = p.parse_args()
    board, name = a.board, a.name or f'route-{a.board}'
    fullflash = os.environ.get(f'FW89_FULLFLASH_{board.upper()}')
    if not fullflash or not Path(fullflash).exists():
        print(f'SKIP {board}: audio-route: no FW89_FULLFLASH_{board.upper()}')
        return 0
    failures = []

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)

    if not a.no_build and run([PY, 'tools/fw89.py', 'build', '--board', board,
                               '--debug']).returncode != 0:
        sys.exit(f'FAIL {board}: audio-route: the build failed')
    flash = ROOT / 'build/check' / name / 'flash.bin'
    flash.parent.mkdir(parents=True, exist_ok=True)
    data = Path(tempfile.mkdtemp(prefix='route-data-'))
    try:
        (data / 'route_test.mid').write_bytes(test_mid())
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--debug', '--data-dir', data,
                '--no-samples', '--out', flash]).returncode != 0:
            sys.exit(f'FAIL {board}: audio-route: the flash failed')
    finally:
        shutil.rmtree(data, ignore_errors=True)
    oracle = Oracle(fullflash)
    if a.only in (None, 'tones', 'midi'):
        ses = Session(name)
        run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
                   '--gsm', 'off', '--trace-io', 'DSP,PMIC', '--trace-time'])
        try:
            if subprocess.run(EMU + ['wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout',
                                     '180'], cwd=ROOT).returncode != 0:
                sys.exit(f'FAIL {board}: audio-route: no boot')
            emu.phone_sleep(name, 3)
            if a.only in (None, 'tones'):
                tones(board, ses, oracle, check)
            if a.only in (None, 'midi'):
                midi(board, ses, oracle, check)
            info = serial(name, 'fw89 dsp-info', r'dsp-info: route [^\r\n]*\r?\n', 15) or ''
            m = re.search(r'dsp-info: route state=(-?\d+)[^\r\n]* errors=(\d+)', info)
            check(m is not None and m.group(1) == '0' and m.group(2) == '0',
                  'route: ' + (m.group(0) if m else 'no dsp-info route line'))
        finally:
            run(EMU + ['stop', name])
    if a.only in (None, 'headset') and board in PLAY_PAUSE_BOARDS:
        for kind in ('stereo', 'mono'):
            headset(board, flash, name, kind, Oracle(fullflash), check)
    print('FAIL' if failures else 'PASS', f'{board}: audio-route', '; '.join(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
