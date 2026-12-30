#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of audiod (doc/audiod.md, "Tests").

Fixtures are made from synthetic signals (ffmpeg, lame, flac, oggenc and test/host's amrtool),
loaded into /data (tools/fw89.py flash --data-dir), played with `fw89 audio` and captured as WAV.
The reference is test/host's audiod_render: the same player, decoders, resampler and EQ on the
host. Captures and references are compared after alignment (tools/emu/audio.py).

EL71, one instance without the emulator's cell (--gsm off: a packet channel would move MP3 and AAC
off direct output with a gap, D108):
  - headset: a stereo headset is plugged in at run time; audiod must move to it. Its stock graph
    at 32 kHz stereo is flat (doc/hw/dsp-audio-el71.md fact 48), so the pipeline checks run there;
  - pipeline: one fixture per format (WAV, MP3, AAC, Vorbis, FLAC, AMR-NB, AMR-WB) at 8, 16 or
    32 kHz, all played at 32 kHz: correlation >= 0.99 per channel with the host pipeline;
  - info: band-limited noise at 44.1 and 48 kHz, whose stock graphs filter: correlation reported;
  - eq: a noise fixture with the flat and the bass preset: 40-80 Hz raised by 6 dB +-1 dB;
  - seek: a 90 s CBR MP3 opened paused, sought to 60 s and played: lands within 100 ms;
  - pitch: 1 kHz at 22.05 kHz and 1.5 kHz at 48 kHz: dominant frequency within 0.5 %;
  - unplug: the headset pulled during playback: paused, output back on the loudspeaker.
EL71, a second instance (skipped with --quick):
  - underruns: a 3-minute MP3 on the loudspeaker while a key script walks the UI; the count, and
    the counters that tell the cause, are reported. Require MP3 synthesis on the DSP with no
    command errors. GSM can claim its workspace and cause temporary ARM fallback.
S75 (D11): the WAV pipeline only, on the loudspeaker (the headset is checked on the EL71) with
noise inside the stock graph's passband (800-1800 Hz) and the graph's fade-in skipped. That
graph is not flat even there, so the plain correlation is printed and the check is on the
correlation through a 64-tap response fitted on the first half of the capture and tested on the
second (equalised()). The loudspeaker is mono (the PMIC's MONO output), so capture and
reference are compared as mixes.

  test/emu/audiod_test.py --board el71|s75 [--name N] [--no-build] [--quick]
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time
import tomllib
import wave
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import audio  # noqa: E402
from key_log import QEMU_KEYS  # noqa: E402
from emu import PhoneDeadline, phone_sleep  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
HOST = ROOT / 'build/host'
RENDER = HOST / 'audio/audiod_render'
AMRTOOL = HOST / 'audio/amrtool'
FIXTURE_VERSION = 3  # bump when the fixtures change

PIPELINE_MIN = 0.99
PITCH_TOL = 0.005
EQ_BAND = (40.0, 80.0)
EQ_WANT_DB, EQ_TOL_DB = 6.0, 1.0
SEEK_MS, SEEK_TOL_MS = 60000, 100
NL = r'\r?\n'
STATUS = re.compile(r'audio: status state=(\w+) pos=(\d+) dur=(\d+) track=(\d+) format=\d+ '
                    r'rate=(\d+) channels=(\d+) out_rate=(\d+) output=(\w+)')


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], cwd=ROOT, check=True, **kw)


def emu(*args, capture=False):
    r = subprocess.run(EMU + [str(a) for a in args], cwd=ROOT, capture_output=capture, text=True)
    return r if capture else r.returncode == 0


# --- Fixtures --------------------------------------------------------------------------------

def write_wav(path, rate, x):
    s = np.clip(np.round(np.asarray(x) * 32767), -32768, 32767).astype('<i2')
    if s.ndim == 1:
        s = s[:, None]
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(s.shape[1])
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(s.tobytes())


def noise(rng, rate, seconds, channels, lo, hi, peak):
    n = int(rate * seconds)
    x = rng.standard_normal((n, channels))
    spec = np.fft.rfft(x, axis=0)
    f = np.fft.rfftfreq(n, 1 / rate)
    spec[(f < lo) | (f > hi)] = 0
    x = np.fft.irfft(spec, n, axis=0)
    return x / np.max(np.abs(x)) * peak


def tone(rate, seconds, freq, channels):
    t = np.arange(int(rate * seconds)) / rate
    x = 0.4 * np.sin(2 * np.pi * freq * t)
    return np.repeat(x[:, None], channels, axis=1)


def ff(*args):
    run(['ffmpeg', '-nostdin', '-v', 'error', '-y', *args])


def build_host_tools(targets):
    """test/host's tools (in build/host, shared with check.sh's host tier)."""
    if not (HOST / 'CMakeCache.txt').exists():
        run(['cmake', '-S', ROOT / 'test/host', '-B', HOST], stdout=subprocess.DEVNULL)
    run(['cmake', '--build', HOST, '--target', *targets], stdout=subprocess.DEVNULL)


def make_fixtures(board, data, src):
    """The fixtures in DATA (loaded into /data) from the sources in SRC; returns their table."""
    rng = np.random.default_rng(89)
    fx = {}
    if board in ('s75', 's68', 'c81'):  # the S68 and C81 run the S75's DSP stream (D69)
        write_wav(data / 'pipe_s75.wav', 44100, noise(rng, 44100, 8, 2, 800, 1800, 0.5))
        fx['pipeline'] = [('wav', 'pipe_s75.wav')]
        return fx
    # Pipeline: everything plays at 32 kHz (the headset's flat graph).
    write_wav(src / 'p32.wav', 32000, noise(rng, 32000, 4, 2, 100, 7000, 0.5))
    write_wav(src / 'p16.wav', 16000, noise(rng, 16000, 4, 1, 100, 7000, 0.5))
    write_wav(src / 'p8.wav', 8000, noise(rng, 8000, 4, 1, 100, 3400, 0.5))
    shutil.copy(src / 'p32.wav', data / 'pipe.wav')
    run(['lame', '--quiet', '-b', '128', src / 'p32.wav', data / 'pipe.mp3'])
    ff('-i', src / 'p32.wav', '-c:a', 'aac', '-b:a', '128k', data / 'pipe.m4a')
    run(['oggenc', '-Q', '-q', '5', src / 'p32.wav', '-o', data / 'pipe.ogg'])
    run(['flac', '-s', '-f', src / 'p32.wav', '-o', data / 'pipe.flac'])
    fx['pipeline'] = [('wav', 'pipe.wav'), ('mp3', 'pipe.mp3'), ('aac', 'pipe.m4a'),
                      ('vorbis', 'pipe.ogg'), ('flac', 'pipe.flac')]
    if AMRTOOL.exists():
        ff('-i', src / 'p8.wav', '-f', 's16le', src / 'p8.raw')
        ff('-i', src / 'p16.wav', '-f', 's16le', src / 'p16.raw')
        run([AMRTOOL, 'enc-nb', '7', '0', src / 'p8.raw', data / 'pipe_nb.amr'])
        run([AMRTOOL, 'enc-wb', '8', '0', src / 'p16.raw', data / 'pipe_wb.awb'])
        fx['pipeline'] += [('amr-nb', 'pipe_nb.amr'), ('amr-wb', 'pipe_wb.awb')]
    write_wav(data / 'info44.wav', 44100, noise(rng, 44100, 3, 2, 200, 4000, 0.5))
    write_wav(data / 'info48.wav', 48000, noise(rng, 48000, 3, 2, 200, 4000, 0.5))
    fx['info'] = ['info44.wav', 'info48.wav']
    write_wav(data / 'eq.wav', 32000, noise(rng, 32000, 5, 2, 20, 15000, 0.25))
    write_wav(src / 'seek.wav', 32000, noise(rng, 32000, 90, 2, 100, 7000, 0.5))
    run(['lame', '--quiet', '-b', '128', src / 'seek.wav', data / 'seek.mp3'])
    write_wav(data / 'tone22.wav', 22050, tone(22050, 3, 1000.0, 1))
    write_wav(data / 'tone48.wav', 48000, tone(48000, 3, 1500.0, 2))
    fx['pitch'] = [('tone22.wav', 1000.0), ('tone48.wav', 1500.0)]
    # Underruns: 3 minutes of music-like sound (chords and noise bursts), VBR MP3 at 44.1 kHz.
    t = np.arange(44100 * 180) / 44100
    chord = sum(np.sin(2 * np.pi * f * t * (1 + 0.002 * np.sin(0.3 * t))) for f in (220, 277, 330))
    bursts = noise(rng, 44100, 180, 1, 2000, 12000, 1.0)[:, 0] * (np.sin(2 * np.pi * 2 * t) > 0.9)
    x = 0.2 * chord + 0.15 * bursts
    write_wav(src / 'long.wav', 44100, np.stack([x, np.roll(x, 441)], 1))
    run(['lame', '--quiet', '-V', '2', src / 'long.wav', data / 'long.mp3'])
    return fx


def fixtures(board, out):
    """Makes the fixtures and their host renders once per FIXTURE_VERSION."""
    base = out / 'audiod-test'
    data, src, ref = base / 'data', base / 'src', base / 'ref'
    stamp = base / 'fixtures.json'
    if stamp.exists():
        saved = json.loads(stamp.read_text())
        if saved.get('version') == FIXTURE_VERSION:
            return data, ref, saved['fx']
    shutil.rmtree(base, ignore_errors=True)
    for d in (data, src, ref):
        d.mkdir(parents=True)
    fx = make_fixtures(board, data, src)
    for f in sorted(data.iterdir()):
        if f.name != 'long.mp3':
            r = run([RENDER, f, ref / (f.name + '.wav')], capture_output=True, text=True)
            print(r.stdout.strip())
    stamp.write_text(json.dumps({'version': FIXTURE_VERSION, 'fx': fx}))
    return data, ref, fx


# --- The phone --------------------------------------------------------------------------------

class Phone:
    def __init__(self, name, board, roles=None):
        self.name = name
        self.dir = ROOT / 'build/run' / name
        if roles is None:
            roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
        self.keys = {role: QEMU_KEYS[key] for role, key in roles.items()}

    def cmd(self, line, expect, timeout=30):
        """Sends LINE and returns the match of EXPECT (as emu.py prints it, without a final line
        end). EXPECT ends in NL wherever its value is read: emu.py matches serial.log as it
        is written, so without it a line still being written can match."""
        r = emu('serial', self.name, '--send', line + r'\r', '--expect', expect, '--timeout',
                timeout, capture=True)
        if r.returncode != 0:
            return None
        m = re.search(r"serial: '(.*)'", r.stdout)
        return re.sub(r'(\\r)?\\n$', '', m.group(1)) if m else ''

    def audio(self, args, timeout=30):
        out = self.cmd(f'fw89 audio {args}', rf'audio: {args.split()[0]} -?\d+' + NL, timeout)
        m = re.search(r'(-?\d+)$', out or '')
        return int(m.group(1)) if m else None

    def status(self):
        text = self.cmd('fw89 audio status', r'audio: status state=[^\r\n]*' + NL, 15)
        m = STATUS.search(text or '')
        if not m:
            return None
        return {'state': m.group(1), 'pos': int(m.group(2)), 'dur': int(m.group(3)),
                'track': int(m.group(4)), 'rate': int(m.group(5)), 'out_rate': int(m.group(7)),
                'output': m.group(8)}

    def stats(self):
        a = self.cmd('fw89 audio stats', r'audio: stats under[^\r\n]*' + NL, 15) or ''
        b = self.cmd('fw89 audio stats', r'audio: cache [^\r\n]*' + NL, 15) or ''
        return a + ' ' + b

    def play_through(self, path, timeout=60):
        """Plays PATH to its end; returns the error or None."""
        if self.audio(f'play {path}') != 0:
            return f'play {path} failed'
        deadline = PhoneDeadline(self.name, timeout)
        phone_sleep(self.name, 1)
        while not deadline.expired():
            st = self.status()
            if st and st['state'] == 'stopped':
                return None
            time.sleep(0.5)
        return f'{path} did not end within {timeout} s'

    def plug(self, accessory):
        # Or a headset takes the console's lines (doc/hw/accessory.md fact 14).
        emu('serial', self.name, '--send', r'fw89 audio keep-uart\r', '--expect', 'audio: keep-uart',
            '--timeout', 15)
        if not emu('mon', self.name, 'qom-set', '/machine/peripheral/IO_CONNECTOR', 'accessory',
                   accessory):
            return False
        time.sleep(0.5)
        # The console line typed right after a plug is lost (the gap note): send an empty one.
        emu('serial', self.name, '--send', r'\r', '--expect', r'\n', '--timeout', 3)
        return True

    def key(self, role):
        return emu('key', self.name, f'{self.keys[role]}:120')


def start(name, board, flash, gsm=True):
    run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
               '--wav', *([] if gsm else ['--gsm', 'off'])])
    if not emu('wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180):
        return False
    return 'fw89_main: audiod 0' in (ROOT / 'build/run' / name / 'serial.log').read_text(
        errors='replace')


# --- Analysis ---------------------------------------------------------------------------------

def linear(y, rate, new_rate, phase=0.0):
    """Y at NEW_RATE by linear interpolation, as QEMU's capture mixer converts
    (audio/rate_template.h), starting PHASE input frames in."""
    pos = phase + np.arange(int((len(y) - 1 - phase) * new_rate / rate)) * (rate / new_rate)
    return np.stack([np.interp(pos, np.arange(len(y)), y[:, c]) for c in range(y.shape[1])], 1)


def corr(s, t):
    return [float(np.corrcoef(s[:, c], t[:, c])[0, 1]) for c in range(2)]


def equalised(s, t, taps=64):
    """The correlation per channel of S with T through a linear filter (TAPS taps, centred)
    fitted by least squares on the first half and applied to the second: 1 when S is T through
    a linear graph, whatever the graph's response, and lower for anything nonlinear, missing or
    added."""
    half, lag, out = len(s) // 2, taps // 2, []
    for c in range(2):
        def rows(v):
            return np.stack([np.roll(v, k - lag) for k in range(taps)], 1)[taps:-taps]
        h = np.linalg.lstsq(rows(t[:half, c]), s[taps:half - taps, c], rcond=None)[0]
        out.append(float(np.corrcoef(rows(t[half:, c]) @ h, s[half + taps:-taps, c])[0, 1]))
    return out


class Match:
    def __init__(self, at, c, s, t):
        self.at, self.c, self.s, self.t = at, c, s, t


def match(x, rate, ref_dir, name, cursor):
    """Where the host render of NAME plays in X after frame CURSOR: the reference converted like
    the capture, at the best of 8 interpolation phases and +-2 frames around the coarse match."""
    rr, y = audio.read_wav(ref_dir / (name + '.wav'))
    ref = linear(y, rr, rate)
    # The pipeline fixtures share their source, so only the stretch right after CURSOR is searched
    # (tracks follow each other in the capture).
    # The probe leaves out the reference's first and last half second, so it fits a capture that
    # begins or ends a little inside the reference.
    edge = rate // 2
    m = audio.correlate(x[cursor:cursor + len(ref) + 3 * rate], rate,
                        ref[edge:len(ref) - edge].mean(axis=1), rate)
    i = cursor + int(round(m.offset * rate)) - edge
    best = None
    for phase in np.arange(8) / 8 if rr != rate else [0.0]:
        r = linear(y, rr, rate, phase)
        for d in range(-2, 3):
            # A capture can begin a little after the reference does (the S75's first block).
            at = i + d
            cs, rs = max(0, at), max(0, -at)
            k = min(len(r) - rs, len(x) - cs)
            if k < rate:
                continue
            c = corr(x[cs:cs + k], r[rs:rs + k])
            if not best or min(c) > min(best.c):
                best = Match(cs, c, x[cs:cs + k], r[rs:rs + k])
    return best


def band_db(x, rate, lo, hi):
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x))[:, None], axis=0)) ** 2
    f = np.fft.rfftfreq(len(x), 1 / rate)
    return 10 * np.log10(np.sum(spec[(f >= lo) & (f < hi)]))


# --- EL71 -------------------------------------------------------------------------------------

def el71_main(a, flash, ref_dir, fx, failures):
    name = f'{a.name}-main'
    ph = Phone(name, 'el71')
    marks = {}
    try:
        # No cell: a packet channel moves direct output to the ARM path with a gap (D108), which
        # breaks the alignment of the track it lands in; the underruns run keeps the cell.
        if not start(name, 'el71', flash, gsm=False):
            failures.append('main: no "fw89_main: audiod 0" at boot')
            return
        # Headset: audiod polls the accessory lines and moves to the headset.
        ph.plug('headset-stereo')
        phone_sleep(name, 1)
        st = ph.status()
        print(f'headset: output={st and st["output"]}')
        if not st or st['output'] != 'headset':
            failures.append(f'headset: output {st and st["output"]} after plugging a headset')
        print('volume:', ph.audio('vol 20'))
        for fmt, f in fx['pipeline']:
            err = ph.play_through(f'/data/{f}')
            if err:
                failures.append(f'pipeline {fmt}: {err}')
        for f in fx['info']:
            ph.play_through(f'/data/{f}')
        # EQ: flat, then bass, on the same noise.
        for preset in ('flat', 'bass'):
            ph.audio(f'eq {preset}')
            err = ph.play_through('/data/eq.wav')
            if err:
                failures.append(f'eq {preset}: {err}')
        ph.audio('eq flat')
        # Seek: open paused, seek, play 3 s.
        ph.audio('open /data/seek.mp3')
        r = ph.audio(f'seek {SEEK_MS}')
        st = ph.status()
        marks['seek_reported'] = st['pos'] if st else None
        print(f'seek: request {r}, status pos={marks["seek_reported"]}')
        ph.audio('resume')
        phone_sleep(name, 3)
        ph.audio('stop')
        time.sleep(0.5)
        for f, _ in fx['pitch']:
            ph.play_through(f'/data/{f}')
        # Unplug during playback: pause (the default) and back to the loudspeaker.
        ph.audio('play /data/seek.mp3')
        phone_sleep(name, 2)
        ph.plug('data-cable')
        phone_sleep(name, 1.5)
        st = ph.status()
        print(f'unplug: state={st and st["state"]} output={st and st["output"]}')
        if not st or st['state'] != 'paused' or st['output'] != 'speaker':
            failures.append(f'unplug: state {st and st["state"]}, output {st and st["output"]} '
                            f'(want paused, speaker)')
        print('stats:', ph.stats())
        ph.audio('stop')
    finally:
        emu('stop', name)
    analyse_el71(ROOT / 'build/run' / name / 'audio.wav', ref_dir, fx, marks, failures)


def analyse_el71(wav, ref_dir, fx, marks, failures):
    capture = audio.read_capture(wav, failures, 'headset')
    if capture is None:
        return
    rate, x = capture
    print(f'capture: {len(x) / rate:.1f} s at {rate} Hz')
    cursor = 0
    for fmt, f in fx['pipeline']:
        m = match(x, rate, ref_dir, f, cursor)
        print(f'pipeline {fmt}: L {m.c[0]:.4f} R {m.c[1]:.4f} at {m.at / rate:.2f} s '
              f'({audio.rms_db(m.s):.1f} dBFS)')
        if min(m.c) < PIPELINE_MIN:
            failures.append(f'pipeline {fmt}: correlation {min(m.c):.4f} < {PIPELINE_MIN}')
        cursor = m.at + len(m.t) - rate // 2
    for f in fx['info']:
        m = match(x, rate, ref_dir, f, cursor)
        e = equalised(m.s, m.t)
        print(f'info {f} (headset graph at {f[4:6]} kHz): L {m.c[0]:.4f} R {m.c[1]:.4f}, '
              f'equalised L {e[0]:.5f} R {e[1]:.5f}, at {m.at / rate:.2f} s')
        cursor = m.at + len(m.t) - rate // 2
    # EQ: the flat play, then the bass one.
    flat = match(x, rate, ref_dir, 'eq.wav', cursor)
    bass = match(x, rate, ref_dir, 'eq.wav', flat.at + len(flat.t) - rate // 2)
    n = min(len(flat.s), len(bass.s))
    gain = band_db(bass.s[:n], rate, *EQ_BAND) - band_db(flat.s[:n], rate, *EQ_BAND)
    mid = band_db(bass.s[:n], rate, 900, 1100) - band_db(flat.s[:n], rate, 900, 1100)
    print(f'eq: flat at {flat.at / rate:.2f} s, bass at {bass.at / rate:.2f} s: bass vs flat '
          f'{gain:+.2f} dB at {EQ_BAND[0]:.0f}-{EQ_BAND[1]:.0f} Hz, {mid:+.2f} dB at 900-1100 Hz')
    if abs(gain - EQ_WANT_DB) > EQ_TOL_DB:
        failures.append(f'eq: bass raises 40-80 Hz by {gain:.2f} dB '
                        f'(want {EQ_WANT_DB} +-{EQ_TOL_DB})')
    cursor = bass.at + n
    # Seek: the capture skips the time the DSP is stopped, so the seek's playback follows the
    # bass play after the short dip of the stop and start sequences. Its first frame is the
    # end of the last dip of at least 2 ms below -50 dBFS before the matched audio; the
    # reference frame matching the capture 0.3 s after it, less 0.3 s, is where the seek landed.
    rr, y = audio.read_wav(ref_dir / 'seek.mp3.wav')
    ref = linear(y, rr, rate)
    t0 = int(SEEK_MS / 1000 * rate) + int(0.3 * rate)
    m = audio.correlate(x[cursor:], rate, ref[t0:t0 + rate // 2].mean(axis=1), rate)
    at = cursor + int(round(m.offset * rate)) - int(0.3 * rate)
    lo = max(0, cursor - rate // 10)
    env = np.convolve(np.abs(audio.mono(x[lo:at])), np.ones(48) / 48, 'same')
    quiet = np.flatnonzero(np.convolve(env < 10 ** (-50 / 20), np.ones(96), 'valid') >= 96)
    if not len(quiet) or m.ncc < 0.9:
        failures.append(f'seek: playback not found (ncc {m.ncc:.3f}, {len(quiet)} quiet frames)')
    else:
        onset = lo + int(quiet[-1]) + 96
        onset += int(np.argmax(np.abs(audio.mono(x[onset:onset + rate // 10])) > 10 ** (-50 / 20)))
        probe = x[onset + int(0.3 * rate):onset + int(1.3 * rate)]
        mm = audio.correlate(ref, rate, probe.mean(axis=1), rate)
        landed_ms = (mm.offset - 0.3) * 1000
        print(f'seek: landed at {landed_ms:.1f} ms (target {SEEK_MS}, ncc {mm.ncc:.3f}, onset '
              f'{onset / rate:.2f} s), status said {marks.get("seek_reported")} ms')
        if abs(landed_ms - SEEK_MS) > SEEK_TOL_MS or mm.ncc < 0.9:
            failures.append(f'seek: landed at {landed_ms:.1f} ms (want {SEEK_MS} +-{SEEK_TOL_MS})')
        cursor = onset + 2 * rate
    tones = tonal_spans(x[cursor:], rate)
    for f, freq in fx['pitch']:
        span = next((t for t in tones if abs(t[2] - freq) / freq < 0.05), None)
        if not span:
            failures.append(f'pitch {f}: no {freq:.0f} Hz tone in the capture '
                            f'(tones: {[round(t[2]) for t in tones]})')
            continue
        seg = x[cursor + span[0] + rate // 10:cursor + span[1] - rate // 10]
        got = audio.dominant_frequency(seg, rate)
        err = (got - freq) / freq
        print(f'pitch {f}: {got:.2f} Hz (want {freq:.0f}, {err * 100:+.3f} %), '
              f'{(span[1] - span[0]) / rate:.2f} s at {(cursor + span[0]) / rate:.2f} s')
        if abs(err) > PITCH_TOL:
            failures.append(f'pitch {f}: {got:.2f} Hz is {err * 100:+.3f} % off')


def tonal_spans(x, rate, win_ms=50, min_s=1.0):
    """Runs of windows where one spectral peak holds 80 % of the energy, as (start frame,
    end frame, frequency), at least MIN_S long."""
    w = rate * win_ms // 1000
    spans, run = [], None
    f = np.fft.rfftfreq(w, 1 / rate)
    for k in range(0, len(x) - w, w):
        sp = np.abs(np.fft.rfft(audio.mono(x[k:k + w]) * np.hanning(w))) ** 2
        i = int(np.argmax(sp))
        tonal = sp.sum() > 0 and sp[max(0, i - 2):i + 3].sum() > 0.8 * sp.sum()
        if tonal and run and abs(f[i] - run[2]) <= 2 * rate / w:
            run[1] = k + w
        else:
            if run and run[1] - run[0] >= min_s * rate:
                spans.append(tuple(run))
            run = [k, k + w, f[i]] if tonal else None
    if run and run[1] - run[0] >= min_s * rate:
        spans.append(tuple(run))
    return spans


def el71_underruns(a, flash, failures):
    name = f'{a.name}-ui'
    ph = Phone(name, 'el71')
    stop = threading.Event()
    presses = [0]
    screens = set()
    shot = ROOT / 'build/run' / name / 'audiod-ui.png'

    def keys():
        cycle = ['center', 'down', 'down', 'center', 'up', 'right', 'left', 'soft_right',
                 'soft_right', 'down', 'center', 'end']
        while not stop.is_set():
            for role in cycle:
                if stop.is_set():
                    break
                ph.key(role)
                presses[0] += 1
                time.sleep(0.25)
            if emu('shot', name, shot):
                screens.add(hashlib.sha256(shot.read_bytes()).hexdigest())

    try:
        if not start(name, 'el71', flash):
            failures.append('underruns: no "fw89_main: audiod 0" at boot')
            return
        ph.cmd('fw89 audio stats reset', r'audio: stats -?\d+', 15)
        ph.audio('vol 12')
        pattern = r'dsp-info: pcm blocks=(\d+) requests=(\d+)[^\r\n]* underruns=(\d+)[^\r\n]*'
        before = re.search(pattern, ph.cmd('fw89 dsp-info', pattern + NL, 15) or '')
        if ph.audio('play /data/long.mp3') != 0:
            failures.append('underruns: play failed')
            return
        t = threading.Thread(target=keys)
        t.start()
        deadline = PhoneDeadline(name, 400)
        st = None
        while not deadline.expired():
            phone_sleep(name, 5)
            st = ph.status()
            if st and st['state'] == 'stopped':
                break
        stop.set()
        t.join()
        stats = ph.stats()
        dsp = ph.cmd('fw89 dsp-info', r'dsp-info: pcm[^\r\n]*' + NL, 15) or ''
        print(f'underruns: {presses[0]} key presses, {len(screens)} different screens seen; '
              f'{stats}')
        if len(screens) < 2:
            failures.append('underruns: the key script did not change the screen')
        print(f'underruns: {dsp}')
        pcm = re.search(pattern, dsp)
        if not before or not pcm or int(pcm[1]) - int(before[1]) < 20000:
            failures.append('underruns: too few blocks went to the DSP')
        elif pcm[3] != before[3]:
            failures.append(f'underruns: the DSP found no block {int(pcm[3]) - int(before[3])} times')
        if not st or st['state'] != 'stopped':
            failures.append('underruns: the 3-minute MP3 did not play to its end')
        m = re.search(r'underruns=(\d+) underrun_ms=(\d+)', stats)
        if m:
            print(f'underruns: audiod {m.group(1)} ({m.group(2)} ms of silence)')
        if not m or m.group(1) != '0':
            failures.append(f'underruns: audiod {stats}')
    finally:
        stop.set()
        emu('stop', name)


# --- S75 --------------------------------------------------------------------------------------

def s75_main(a, flash, ref_dir, fx, failures):
    name = f'{a.name}-main'
    ph = Phone(name, a.board)
    try:
        if not start(name, a.board, flash):
            failures.append('main: no "fw89_main: audiod 0" at boot')
            return
        ph.audio('vol 20')
        for fmt, f in fx['pipeline']:
            err = ph.play_through(f'/data/{f}')
            if err:
                failures.append(f'pipeline {fmt}: {err}')
        print('stats:', ph.stats())
    finally:
        emu('stop', name)
    capture = audio.read_capture(ROOT / 'build/run' / name / 'audio.wav', failures, 'speaker')
    if capture is None:
        return
    rate, x = capture
    for fmt, f in fx['pipeline']:
        m = match(x, rate, ref_dir, f, 0)
        skip = int(2.5 * rate)  # the stock graph fades in (doc/hw/dsp-audio-s75.md fact 14)
        # One loudspeaker on the PMIC's mono output (the bsp's LOUDSPEAKER, in = "PMIC:MONO"):
        # the capture is the channels' mix, so both sides are compared as mono.
        s, t = (np.repeat(v[skip:].mean(axis=1, keepdims=True), 2, axis=1) for v in (m.s, m.t))
        c = corr(s, t)
        e = equalised(s, t)
        print(f'pipeline {fmt} (800-1800 Hz, after 2.5 s, mono): {c[0]:.4f}; through '
              f'the stock graph\'s fitted response {e[0]:.5f}')
        if min(e) < PIPELINE_MIN:
            failures.append(f'pipeline {fmt}: equalised correlation {min(e):.4f} < {PIPELINE_MIN}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance prefix (default: audiod-test-<board>)')
    p.add_argument('--no-build', action='store_true',
                   help='use the existing image and host tools (build/host)')
    p.add_argument('--quick', action='store_true', help='skip the 3-minute underrun run')
    a = p.parse_args()
    a.name = a.name or f'audiod-test-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'audiod_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / a.board
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board])
        build_host_tools(['audiod_render', 'amrtool'])
    elif not RENDER.exists():
        sys.exit(f'audiod_test: --no-build, but {RENDER.relative_to(ROOT)} does not exist')
    data, ref_dir, fx = fixtures(a.board, out)
    flash = out / 'audiod-test' / 'flash.bin'
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board,
         '--base', Path(base).resolve(), '--data-dir', data, '--no-samples', '--out', flash])
    failures = []
    if a.board == 'el71':
        el71_main(a, flash, ref_dir, fx, failures)
        if not a.quick:
            el71_underruns(a, flash, failures)
    else:
        s75_main(a, flash, ref_dir, fx, failures)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: audiod-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
