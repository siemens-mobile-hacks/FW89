#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""DSP hang recovery in the emulator (D123), on one board.

Builds the debug image (unless --no-build), makes a flash from the user's fullflash with a 30 s
1 kHz WAV in /data, boots it with the serial console and the audio captured, and checks, each step
after the one before:
  camped:   layer 1 started and services/telephony reports the cell ("telephony: registered" or,
            on a board that may not transmit, "unregistered <operator> signal <n>");
  playing:  "fw89 audio play /data/hang.wav" plays (audiod's status "playing");
  hang:     "fw89 dsp-hang" makes the DSP stop answering: interrupts off in a loop over its idle
            loop's first words (platform/dsp/manager.c dsp_debug_hang()). The manager must take
            it for hung ("dsp: hung (<why>): ..." and "dsp: at the hang ...", what was running:
            the PCM player among it) and boot the stream again ("dsp: restarted after hang
            (<why>) in <us> us, restart 1");
  audio:    the PCM player sets itself up again ("dsp: PCM player set up again after the DSP's
            restart (0)"), audiod's position goes on, the track plays to its end, and the capture
            after the restart holds the 1 kHz tone for at least 5 s;
  gsm:      services/telephony restarts layer 1 ("telephony: dsp <hung|restarted> (<why>), layer 1
            restarts", then "telephony: layer 1 restarted after the DSP's: off <n> on 0"); layer 1
            finds the cell again (its FBSB indications grow past the count before the hang) and
            camps (its data indications keep growing);
  info:     "fw89 dsp-info" says hangs=1 restarts=1, and the DSP answers its commands;
  logged:   after "fw89 logs flush" the system log /data/fw89var/logs/dmesg.log (D101, D113)
            holds the hang's and the restart's lines.
No assertion or panic on the console. The instance is stopped; its log is
build/run/<name>/serial.log.

  test/emu/dsp_hang_test.py --board el71|s75|s68 [--name N] [--no-build]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import audio  # noqa: E402
import emu  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
NL = rb'\r?\n'
RATE, SECONDS, FREQ = 32000, 30, 1000.0
CAMPED = re.compile(rb'telephony: (registered|unregistered) (?!- )[^\r\n]* signal [1-9]')
STATUS = re.compile(rb'audio: status state=(\w+) pos=(\d+) dur=(\d+)')
REPORT = re.compile(rb'telephony: l1 requests [^|\r\n]*\| indications ([^\r\n]*)')
CRASH = re.compile(rb'up_assert|PANIC|Assertion failed')


class Failed(Exception):
    pass


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


class Phone:
    def __init__(self, name):
        self.name = name
        self.dir = ROOT / 'build/run' / name

    def log(self):
        p = self.dir / 'serial.log'
        return p.read_bytes() if p.exists() else b''

    def wait(self, pattern, start, timeout=30):
        deadline = emu.PhoneDeadline(self.name, timeout)
        while not deadline.expired():
            m = re.compile(pattern).search(self.log(), start)
            if m:
                return m
            time.sleep(0.2)
        return None

    def need(self, pattern, start, what, timeout=60):
        m = self.wait(pattern, start, timeout)
        if not m:
            raise Failed(what)
        return m

    def command(self, text, answer, timeout=20):
        """Sends "fw89 TEXT"; the match of ANSWER after it, or None."""
        start = len(self.log())
        emu_ok('serial', self.name, '--send', f'fw89 {text}\\r')
        return self.wait(answer, start, timeout)

    def status(self):
        m = self.command('audio status', rb'audio: status state=\w+ pos=\d+ dur=\d+[^\r\n]*' + NL, 15)
        m = m and STATUS.search(m.group(0))
        return (m.group(1).decode(), int(m.group(2))) if m else (None, None)

    def indications(self):
        """Layer 1's indication counters from a report now: {name: count}."""
        m = self.command('telephony report', REPORT.pattern + NL, 20)
        m = m and REPORT.search(m.group(0))
        if not m:
            return None
        return {k.decode(): int(v) for k, v in re.findall(rb'(\w+)=(\d+)', m.group(1))}

    def wav_frames(self):
        p = self.dir / 'audio.wav'
        return max(0, (p.stat().st_size - 44) // 4) if p.exists() else 0


def fixture(data):
    t = np.arange(RATE * SECONDS) / RATE
    tone = 0.5 * np.sin(2 * np.pi * FREQ * t)
    audio.write_wav(data / 'hang.wav', RATE, np.stack([tone, tone], axis=1))


def camped(ph):
    ph.need(rb'telephony: l1 start 0' + NL, 0, 'camped: layer 1 did not start', 180)
    m = ph.need(CAMPED, 0, 'camped: telephony never reported the cell', 240)
    print(f'camped: "{m.group(0).decode()}"', flush=True)


def playing(ph):
    if not ph.command('audio vol 12', rb'audio: vol -?\d+' + NL):
        raise Failed('playing: no answer to "fw89 audio vol 12"')
    m = ph.command('audio play /data/hang.wav', rb'audio: play (-?\d+)' + NL)
    if not m or m.group(1) != b'0':
        raise Failed(f'playing: "fw89 audio play" answered {m and m.group(1).decode()}')
    deadline = emu.PhoneDeadline(ph.name, 60)
    while not deadline.expired():
        state, pos = ph.status()
        if state == 'playing' and pos >= 2000:
            print(f'playing: at {pos} ms', flush=True)
            return pos
        emu.phone_sleep(ph.name, 1)
    raise Failed('playing: audiod did not reach 2 s of the track')


def hang(ph):
    start = len(ph.log())
    m = ph.command('dsp-hang', rb'dsp-hang: (-?\d+)' + NL)
    if not m or m.group(1) != b'0':
        raise Failed(f'hang: "fw89 dsp-hang" answered {m and m.group(1).decode()}')
    hung = ph.need(rb'dsp: hung \(([^)]*)\): [^\r\n]*' + NL, start, 'hang: never taken for hung')
    print(f'hang: {hung.group(0).decode().strip()}', flush=True)
    ph.need(rb'dsp: at the hang pcm=1 [^\r\n]*' + NL, start, 'hang: what was running not logged', 5)
    done = ph.need(rb'dsp: restarted after hang \(([^)]*)\) in (\d+) us, restart 1' + NL, start,
                   'hang: the DSP was not restarted')
    print(f'hang: {done.group(0).decode().strip()}', flush=True)
    return done.end(), ph.wav_frames()


def audio_back(ph, at, frames, pos_before):
    ph.need(rb"dsp: PCM player set up again after the DSP's restart \(0\)" + NL, at - 200,
            'audio: the PCM player was not set up again', 30)
    deadline = emu.PhoneDeadline(ph.name, 120)
    state, pos, seen = None, None, []
    while not deadline.expired():
        state, pos = ph.status()
        seen.append((state, pos))
        if state == 'stopped':
            break
        emu.phone_sleep(ph.name, 2)
    moving = [p for s, p in seen if s == 'playing' and p is not None and p > pos_before + 3000]
    if not moving:
        raise Failed(f'audio: the position did not go on after the restart ({seen[:4]})')
    if state != 'stopped':
        raise Failed(f'audio: the track did not play to its end ({state} at {pos} ms)')
    rate, x = audio.read_wav(ph.dir / 'audio.wav')
    span = audio.tone_span(x[frames:], rate, FREQ)
    secs = span.end - span.start if span else 0
    print(f'audio: played to its end; {secs:.1f} s of the tone captured after the restart',
          flush=True)
    if secs < 5:
        raise Failed(f'audio: only {secs:.1f} s of the tone after the restart')


def gsm_back(ph, start, before):
    ph.need(rb'telephony: dsp (hung|restarted) \([^)]*\), layer 1 restarts' + NL, start,
            'gsm: telephony did not restart layer 1')
    m = ph.need(rb"telephony: layer 1 restarted after the DSP's: off (-?\d+) on (-?\d+)" + NL,
                start, 'gsm: layer 1 did not come back', 60)
    print(f'gsm: {m.group(0).decode().strip()}', flush=True)
    if m.group(2) != b'0':
        raise Failed('gsm: layer 1 did not start again')
    deadline = emu.PhoneDeadline(ph.name, 240)
    first = None
    while not deadline.expired():
        now = ph.indications()
        if now and now.get('fbsb', 0) > before.get('fbsb', 0):
            if first is None:
                first = now
            elif now.get('data_ind', 0) > first.get('data_ind', 0):
                print(f'gsm: fbsb {before.get("fbsb")} -> {now.get("fbsb")}, data_ind '
                      f'{first.get("data_ind")} -> {now.get("data_ind")}', flush=True)
                return
        emu.phone_sleep(ph.name, 5)
    raise Failed(f'gsm: layer 1 did not find the cell again and camp ({before} -> {first})')


def info(ph):
    m = ph.command('dsp-info', rb'dsp-info: hang hung=(\d) hangs=(\d+) restarts=(\d+) reason=([^\r\n]*)' + NL)
    if not m:
        raise Failed('info: no hang line from "fw89 dsp-info"')
    print(f'info: {m.group(0).decode().strip()}', flush=True)
    if m.group(1) != b'0' or m.group(2) != b'1' or m.group(3) != b'1':
        raise Failed('info: expected hung=0 hangs=1 restarts=1')
    if not ph.command('dsp-mem read 0 1', rb'dsp-mem: [^\r\n]*' + NL):
        raise Failed('info: the DSP does not answer READ_DSP after the restart')


def logged(ph):
    if not ph.command('logs flush', rb'logs: flush 0' + NL, 60):
        raise Failed('logged: "fw89 logs flush" failed')
    start = len(ph.log())
    emu_ok('serial', ph.name, '--send', 'cat /data/fw89var/logs/dmesg.log\\r')
    if not ph.command('logs flush', rb'logs: flush -?\d+' + NL, 120):
        raise Failed('logged: no end to "cat /data/fw89var/logs/dmesg.log"')
    text = ph.log()[start:]
    for line in (rb'dsp: hung \(', rb'dsp: at the hang pcm=1', rb'dsp: restarted after hang \('):
        if not re.search(line, text):
            raise Failed(f'logged: dmesg.log has no "{line.decode()}" line')
    print('logged: the hang and the restart are in /data/fw89var/logs/dmesg.log', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: dsp-hang-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'dsp_hang_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    name = a.name or f'dsp-hang-{a.board}'
    data = out / f'{name}-data'
    shutil.rmtree(data, ignore_errors=True)
    data.mkdir()
    fixture(data)
    flash = out / f'flash-{name}.bin'
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
         '--base', Path(base).resolve(), '--data-dir', data, '--out', flash])
    ph = Phone(name)
    failures = []
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--wav'])
    try:
        camped(ph)
        before = ph.indications()
        if not before:
            raise Failed('camped: no layer 1 report')
        pos = playing(ph)
        start = len(ph.log())
        at, frames = hang(ph)
        audio_back(ph, at, frames, pos)
        gsm_back(ph, start, before)
        info(ph)
        logged(ph)
    except Failed as e:
        failures.append(str(e))
    finally:
        emu_ok('stop', name)
    crash = CRASH.search(ph.log())
    if crash:
        failures.append(f'{crash.group(0).decode()} on the console')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: dsp-hang')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
