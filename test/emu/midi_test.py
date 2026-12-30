#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""MIDI through the DSP's synth in the emulator (doc/audiod.md "MIDI", doc/java.md "Sound").

The image carries the stock MIDI bank (bundled from FW89_FULLFLASH_<BOARD>, D124) and the flash,
in /data, a MIDI file made here and test/java/midi.jar. On the image:
  - bank: the image's own bank was found ("dsp: MIDI bank at ... (stock) ... in N ms"),
    once, after the first MIDI play and not at start; no wave download failed;
  - player: "fw89 audio play /data/midi_test.mid" (audiod, the Music player's engine): the
    status has the file's duration, the track plays to its end, and the capture has
    the two notes in order (C6, then E6: a window's dominant pitch within 2 %);
  - hold: the same with the CPU taken away for 130 ms four times (fw89 cpu-hold): the DSP never
    asked for a frame that wasn't ready ("dsp: MIDI was late for ...");
  - java: "fw89 j2me run midi" (test/java/midlets/midi): every step's events in order, no
    timeout, and at least 8 s of sound in the capture while it ran.
The instance is always stopped; the serial log is build/run/<name>/serial.log.

  test/emu/midi_test.py --board el71|s75|s68|c81 [--name N] [--no-build] [--gsm MODE]
"""
import argparse
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
import audio  # noqa: E402
import emu  # noqa: E402

PY = sys.executable
EMU = [PY, str(ROOT / 'tools/emu/emu.py')]
# One second each, then a rest; inside the S75 and S68 loudspeaker graphs' passband (800-1800 Hz,
# test/emu/audiod_test.py).
NOTES = ((84, 1046.50), (88, 1318.51))
PITCH_TOL = 0.02
SOUND_DB = -75.0  # a 50 ms window louder than this sounds
JAVA_SOUND_S = 8  # of about 18 s the MIDlet plays
BANK_SEARCH = re.compile(r'dsp: (?:MIDI bank at|no MIDI bank)')
JAVA_EVENTS = [
    'stream duration 2000', 'stream started', 'stream endOfMedia', 'stream endOfMedia',
    'locator started', 'locator endOfMedia', 'tone started', 'tone endOfMedia',
    'stop started', 'stop stopped', 'stop time ok', 'taken started', 'taken stopped',
    'taken endOfMedia', 'melody played', 'audioclip played', 'nokia playing', 'nokia stopped',
    'done']


def test_mid(notes=NOTES):
    """A format-0 SMF at 120 bpm (480 ticks a beat) on a flute: NOTES two beats each."""
    ev = b'\x00\xff\x03\x09MIDI test\x00\xff\x51\x03\x07\xa1\x20\x00\xc0\x49'
    for key, _ in notes:
        ev += bytes([0, 0x90, key, 110, 0x87, 0x40, 0x80, key, 0])  # 960 ticks
    ev += b'\x83\x60\xff\x2f\x00'  # a beat's rest before the end
    return b'MThd' + (6).to_bytes(4, 'big') + bytes([0, 0, 0, 1, 1, 0xE0]) + b'MTrk' + \
        len(ev).to_bytes(4, 'big') + ev


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)


class Phone:
    def __init__(self, name):
        self.name = name
        self.dir = ROOT / 'build/run' / name

    def cmd(self, line, expect, timeout=30):
        r = subprocess.run(EMU + ['serial', self.name, '--send', line + r'\r', '--expect', expect,
                                  '--timeout', str(timeout)], cwd=ROOT, capture_output=True,
                           text=True)
        return r.stdout if r.returncode == 0 else None

    def wait(self, expect, timeout):
        return subprocess.run(EMU + ['wait', self.name, '--serial', expect, '--timeout',
                                     str(timeout)], cwd=ROOT).returncode == 0

    def log(self):
        return (self.dir / 'serial.log').read_bytes().decode('utf-8', 'replace')

    def wav_frames(self):
        p = self.dir / 'audio.wav'
        return 0 if not p.exists() else max(0, (p.stat().st_size - 44) // 4)

    def capture(self, since):
        rate, x = audio.read_wav(self.dir / 'audio.wav')
        return rate, x[since:, 0]


def level_db(x):
    r = np.sqrt(np.mean(x ** 2)) if len(x) else 0.0
    return 20 * np.log10(r) if r > 0 else -200.0


def pitch(x, rate):
    n = len(x)
    spec = np.abs(np.fft.rfft(x * np.hanning(n)))
    f = np.fft.rfftfreq(n, 1 / rate)
    spec[f < 100] = 0
    return f[int(spec.argmax())]


def to_the_end(ph):
    end, state = emu.PhoneDeadline(ph.name, 15), 'playing'
    while not end.expired() and state != 'stopped':
        time.sleep(0.5)
        st = ph.cmd('fw89 audio status', r'audio: status [^\r\n]*\r?\n', 15) or ''
        m = re.search(r'state=(\w+)', st)
        state = m.group(1) if m else state
    return state == 'stopped'


def check_hold(ph, check):
    since = len(ph.log())
    ph.cmd('fw89 audio play /data/midi_test.mid', r'audio: play 0\r?\n')
    held = ph.cmd('fw89 cpu-hold 130 400 4', r'cpu-hold: [^\r\n]*\r?\n', 30)
    check(held is not None and to_the_end(ph), 'hold: played to the end')
    emu.phone_sleep(ph.name, 1)
    late = re.search(r'dsp: MIDI was late[^\r\n]*', ph.log()[since:])
    check(late is None, f'hold: {late.group(0) if late else "no frame late with the CPU held for 130 ms"}')


def check_player(ph, check):
    since = ph.wav_frames()
    out = ph.cmd('fw89 audio play /data/midi_test.mid', r'audio: play -?\d+\r?\n')
    check(out is not None and 'audio: play 0' in out, 'player: play')
    time.sleep(0.5)
    st = ph.cmd('fw89 audio status', r'audio: status [^\r\n]*\r?\n', 15) or ''
    m = re.search(r'state=(\w+) pos=\d+ dur=(\d+) track=\d+ format=(\d+)', st)
    check(m is not None and m.group(1) == 'playing' and abs(int(m.group(2)) - 2500) <= 50,
          f'player: status {m.groups() if m else st.strip()}')
    check(to_the_end(ph), 'player: played to the end')
    emu.phone_sleep(ph.name, 1)
    rate, x = ph.capture(since)
    check(level_db(x) > -90, f'player: capture {level_db(x):.1f} dB')
    # The notes in order: each the dominant pitch of some 0.25 s window of the sound (the S75's
    # capture is quiet and its graph not flat, doc/emu-gaps/2026-12-07-s75-loudspeaker-gain-not-captured.md).
    win = rate // 4
    peak = max(level_db(x[k:k + win]) for k in range(0, max(1, len(x) - win), win))
    found, k = [], 0
    for key, hz in NOTES:
        while k + win <= len(x):
            seg = x[k:k + win]
            k += win // 2
            if level_db(seg) > peak - 30 and abs(pitch(seg, rate) / hz - 1) <= PITCH_TOL:
                found.append(key)
                break
    want = [key for key, _ in NOTES]
    check(found == want, f'player: notes {found} in order (want {want})')


def check_java(ph, check):
    since, mark = ph.wav_frames(), len(ph.log())
    ph.cmd('fw89 j2me run midi', r'j2me: started', 30)
    ok = ph.wait(r'MidiMIDlet: done', 120)
    check(ok, 'java: the MIDlet finished')
    got = [l.split('MidiMIDlet: ', 1)[1].strip() for l in ph.log()[mark:].splitlines()
           if 'MidiMIDlet: ' in l]
    check(got == JAVA_EVENTS, 'java: events ' + ('in order' if got == JAVA_EVENTS else
                                                 f'{got} (want {JAVA_EVENTS})'))
    emu.phone_sleep(ph.name, 1)
    rate, x = ph.capture(since)
    win = rate // 20
    sounding = sum(level_db(x[k:k + win]) > SOUND_DB for k in range(0, len(x) - win, win)) / 20
    check(sounding >= JAVA_SOUND_S, f'java: {sounding:.1f} s of sound (want {JAVA_SOUND_S} s)')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name', help='emulator instance (default: midi-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--gsm', help="emu.py start's --gsm (default: its built-in cell)")
    a = p.parse_args()
    board, name = a.board, a.name or f'midi-{a.board}'
    flash_bin = ROOT / 'build/check' / name / 'flash.bin'
    failures = []

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)

    if not a.no_build and run([PY, 'tools/fw89.py', 'build', '--board', board]).returncode != 0:
        sys.exit(f'FAIL {board}: midi: the build failed')
    data = Path(tempfile.mkdtemp(prefix='midi-data-'))
    try:
        (data / 'midi_test.mid').write_bytes(test_mid())
        (data / 'Java').mkdir()
        for f in ('midi.jar', 'midi.jad'):
            shutil.copyfile(ROOT / 'test/java' / f, data / 'Java' / f)
        flash_bin.parent.mkdir(parents=True, exist_ok=True)
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--data-dir', data,
                '--no-samples', '--out', flash_bin]).returncode != 0:
            sys.exit(f'FAIL {board}: midi: the flash failed (is FW89_FULLFLASH_{board.upper()} set?)')
    finally:
        shutil.rmtree(data, ignore_errors=True)
    run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash_bin, '--serial',
               '--wav'] + (['--gsm', a.gsm] if a.gsm else []))
    ph = Phone(name)
    try:
        if not ph.wait(r'fw89_main: ui -?\d+', 180):
            sys.exit(f'FAIL {board}: midi: no boot')
        # Other console output can split the echoed command during the first play.
        before_play = ph.log()
        check_player(ph, check)
        first_play = ph.log()[len(before_play):]
        check(BANK_SEARCH.search(before_play) is None, 'bank: no lookup before the first MIDI play')
        bank = re.search(r'dsp: MIDI bank at 0x[0-9a-f]+ \(stock\)[^\r\n]*in \d+ ms', first_play)
        check(bank is not None,
              f'bank: first play: {bank.group(0) if bank else "timed stock bank lookup missing"}')
        check_hold(ph, check)
        check_java(ph, check)
        searches = len(BANK_SEARCH.findall(ph.log()))
        check(searches == 1, f'bank: looked for {searches} times (want once)')
        failed = re.search(r'dsp: MIDI wave download failed[^\r\n]*', ph.log())
        check(failed is None, f'bank: {failed.group(0) if failed else "every wave download done"}')
    finally:
        run(EMU + ['stop', name])
    print('FAIL' if failures else 'PASS', f'{board}: midi', '; '.join(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
