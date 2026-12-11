#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Synthesises FW89's built-in sample music (decision D37) and encodes one piece per format.

  .venv/bin/python tools/samples/gen.py [--out DIR] [--amrtool PATH]
  .venv/bin/python tools/samples/gen.py --check [--out DIR] [--tagdump PATH]

Six short original pieces are rendered with numpy from note lists in this file (additive, FM
and plucked voices, drums from filtered noise, a noise-convolution reverb; fixed seeds), then
encoded with the host's encoders: lame (MP3), FFmpeg's native AAC encoder (M4A), flac, oggenc
(Vorbis), opencore-amr through test/host/audio/amrtool.c (AMR-NB), and plain 16-bit PCM WAV
written here. Tags (ID3v2 for MP3 and AMR, RIFF INFO for WAV) and the two cover images
(Pillow, drawn here) are written by this script too. OUT (default assets/samples) gets the six
files and PROVENANCE, which lists the encoder versions and the files.

--check doesn't encode: it checks that each file exists, fits the 512 KiB blob limit and
/data's names (FW89_NAME_MAX_DATA, 126 bytes), and, with FW89's tagdump (test/host/media; default
build/host/media/tagdump, skipped if missing), that lib/tags reads the tags, the duration and
the cover. The same encoder versions reproduce the files byte for byte.

AMR: amrtool is taken from --amrtool, $AMRTOOL, build/host/audio/amrtool, or else compiled into
build/tools/ from test/host/audio/amrtool.c against the system's opencore-amr and vo-amrwbenc
(Ubuntu: libopencore-amrnb-dev, libopencore-amrwb-dev, libvo-amrwbenc-dev). FFmpeg isn't used
for AMR because Ubuntu's build has no AMR-NB encoder.
"""

import argparse
import importlib.metadata
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
MAX_SIZE = 512 * 1024
DATA_NAME_MAX = 126  # sdk/include/fw89/fs.h FW89_NAME_MAX_DATA
ARTIST = 'FW89'
ALBUM = 'FW89 Samples'
YEAR = 2026
TOTAL = 6


# --- Notes ------------------------------------------------------------------------------------

NOTE_RE = re.compile(r'([A-G])([#b]?)(-?\d)$')
STEPS = {'C': 0, 'D': 2, 'E': 4, 'F': 5, 'G': 7, 'A': 9, 'B': 11}


def midi(name):
    m = NOTE_RE.match(name)
    if not m:
        raise ValueError(f'bad note {name}')
    acc = {'#': 1, 'b': -1}.get(m.group(2), 0)
    return 12 * (int(m.group(3)) + 1) + STEPS[m.group(1)] + acc


def hz(note):
    return 440.0 * 2 ** ((note - 69) / 12)


def seq(text, start=0.0):
    """'E5:1 r:0.5 G5:0.5' -> [(beat, midi, beats)], rests left out."""
    out, beat = [], start
    for tok in text.split():
        name, dur = tok.split(':')
        dur = float(dur)
        if name != 'r':
            out.append((beat, midi(name), dur))
        beat += dur
    return out


def chord(names):
    return [midi(n) for n in names.split()]


# --- Voices: each returns a mono float array for one note -------------------------------------

def times(sr, seconds):
    return np.arange(int(round(seconds * sr))) / sr


def release(x, sr, hold, rel):
    """Holds for HOLD seconds, then fades out over REL seconds (and ends there)."""
    n_hold, n_rel = int(hold * sr), max(1, int(rel * sr))
    x = x[:n_hold + n_rel].copy()
    tail = x[n_hold:]
    tail *= np.linspace(1.0, 0.0, len(tail), endpoint=False)
    return x


def attack(x, sr, a):
    n = min(len(x), max(1, int(a * sr)))
    x[:n] *= np.linspace(0.0, 1.0, n, endpoint=False)
    return x


def harmonics(f, sr, limit):
    return [k for k in range(1, limit + 1) if k * f < 0.45 * sr]


def pluck(f, sr, dur, bright=1.0, rng=None):
    t = times(sr, dur + 0.8)
    x = np.zeros_like(t)
    for k in harmonics(f, sr, 16):
        phase = 0.0 if rng is None else rng.uniform(0, 2 * math.pi)
        x += (bright ** k / k ** 1.1) * np.sin(2 * math.pi * k * f * t + phase) * \
            np.exp(-t * (1.2 + 0.9 * k))
    return release(attack(x, sr, 0.003), sr, dur, 0.6)


def koto(f, sr, dur, rng):
    t = times(sr, dur + 1.2)
    bend = 1.0 + 0.012 * np.exp(-t * 25)
    x = np.zeros_like(t)
    for k in harmonics(f, sr, 12):
        w = (0.75 ** k) * (1.6 if k == 3 else 1.0)
        ph = 2 * math.pi * k * f * np.cumsum(bend) / sr + rng.uniform(0, 2 * math.pi)
        x += w * np.sin(ph) * np.exp(-t * (0.9 + 0.7 * k))
    return release(attack(x, sr, 0.002), sr, dur + 0.6, 0.6)


def epiano(f, sr, dur):
    t = times(sr, dur + 0.5)
    index = 1.8 * np.exp(-t * 5) + 0.25
    x = np.sin(2 * math.pi * f * t + index * np.sin(2 * math.pi * f * t))
    x += 0.25 * np.sin(2 * math.pi * 2 * f * t) * np.exp(-t * 3)
    x *= np.exp(-t * 1.6) * (1 + 0.15 * np.sin(2 * math.pi * 4.5 * t))
    return release(attack(x, sr, 0.004), sr, dur, 0.4)


def bell(f, sr, dur):
    t = times(sr, dur + 2.5)
    index = 4.0 * np.exp(-t * 2.2) + 0.4
    x = np.sin(2 * math.pi * f * t + index * np.sin(2 * math.pi * 3.5 * f * t))
    if 2.76 * f < 0.45 * sr:
        x += 0.35 * np.sin(2 * math.pi * 2.76 * f * t) * np.exp(-t * 2.5)
    x *= np.exp(-t * 0.9)
    return release(attack(x, sr, 0.002), sr, dur + 2.0, 0.5)


def flute(f, sr, dur, rng):
    t = times(sr, dur + 0.12)
    vib = 0.004 * np.sin(2 * math.pi * 5.2 * t) * np.clip(t / 0.3, 0, 1)
    ph = 2 * math.pi * f * np.cumsum(1 + vib) / sr
    x = np.sin(ph) + 0.22 * np.sin(2 * ph) + 0.08 * np.sin(3 * ph)
    x += 0.01 * lowpass(rng.standard_normal(len(t)), sr, 3000)
    return release(attack(x, sr, 0.06), sr, dur, 0.1)


def brass(f, sr, dur):
    t = times(sr, dur + 0.1)
    bright = 2.0 + 6.0 * (1 - np.exp(-t * 18)) * np.exp(-t * 1.5) + 2.0
    x = np.zeros_like(t)
    for k in harmonics(f, sr, 14):
        x += (1 / k) * np.exp(-k / bright) * np.sin(2 * math.pi * k * f * t)
    return release(attack(x, sr, 0.03), sr, dur, 0.08)


def pad(notes, sr, dur):
    t = times(sr, dur + 0.8)
    x = np.zeros_like(t)
    for n in notes:
        for cents in (-7, 0, 7):
            f = hz(n) * 2 ** (cents / 1200)
            for k in harmonics(f, sr, 8):
                x += (0.6 ** k / k) * np.sin(2 * math.pi * k * f * t + 0.37 * k * (cents + 7))
    x /= 3 * len(notes)
    return release(attack(x, sr, 0.35), sr, dur, 0.8)


def bass(f, sr, dur):
    t = times(sr, dur + 0.08)
    x = np.sin(2 * math.pi * f * t) + 0.35 * np.sin(4 * math.pi * f * t) + \
        0.12 * np.sin(6 * math.pi * f * t)
    x *= 0.6 + 0.4 * np.exp(-t * 3)
    return release(attack(x, sr, 0.005), sr, dur, 0.06)


def kick(sr):
    t = times(sr, 0.35)
    f = 45 + 95 * np.exp(-t * 30)
    return np.sin(2 * math.pi * np.cumsum(f) / sr) * np.exp(-t * 8)


def snare(sr, rng):
    t = times(sr, 0.22)
    noise = bandpass(rng.standard_normal(len(t)), sr, 900, 5500)
    return (0.9 * noise / (np.abs(noise).max() + 1e-9) * np.exp(-t * 20) +
            0.5 * np.sin(2 * math.pi * 185 * t) * np.exp(-t * 28))


def hat(sr, rng, length=0.06):
    t = times(sr, length)
    noise = highpass(rng.standard_normal(len(t)), sr, min(6500, 0.3 * sr))
    return noise / (np.abs(noise).max() + 1e-9) * np.exp(-t * 70)


def brush(sr, rng):
    t = times(sr, 0.18)
    noise = bandpass(rng.standard_normal(len(t)), sr, 2000, min(9000, 0.45 * sr))
    return noise / (np.abs(noise).max() + 1e-9) * np.exp(-t * 18) * np.clip(t / 0.01, 0, 1)


# --- Filters (FFT, smooth edges) --------------------------------------------------------------

def _shape(x, sr, gain_fn):
    spec = np.fft.rfft(x)
    freqs = np.fft.rfftfreq(len(x), 1 / sr)
    return np.fft.irfft(spec * gain_fn(freqs), len(x))


def lowpass(x, sr, fc):
    return _shape(x, sr, lambda f: 1 / np.sqrt(1 + (f / fc) ** 8))


def highpass(x, sr, fc):
    return _shape(x, sr, lambda f: 1 / np.sqrt(1 + (fc / np.maximum(f, 1e-3)) ** 8))


def bandpass(x, sr, lo, hi):
    return highpass(lowpass(x, sr, hi), sr, lo)


def convolve(x, ir):
    n = 1 << (len(x) + len(ir) - 1).bit_length()
    return np.fft.irfft(np.fft.rfft(x, n) * np.fft.rfft(ir, n), n)[:len(x)]


# --- Mixing -----------------------------------------------------------------------------------

class Mix:
    def __init__(self, sr, seconds, channels, seed):
        self.sr, self.channels = sr, channels
        self.buf = np.zeros((channels, int(round(seconds * sr))))
        self.rng = np.random.default_rng(seed)

    def add(self, at, sig, gain=1.0, pan=0.0):
        start = int(round(at * self.sr))
        end = min(self.buf.shape[1], start + len(sig))
        if end <= start:
            return
        sig = sig[:end - start] * gain
        if self.channels == 1:
            self.buf[0, start:end] += sig
        else:
            angle = (pan + 1) * math.pi / 4
            self.buf[0, start:end] += sig * math.cos(angle) * math.sqrt(2)
            self.buf[1, start:end] += sig * math.sin(angle) * math.sqrt(2)

    def finish(self, wet=0.18, room=1.4, fade_out=1.2):
        sr = self.sr
        t = times(sr, room)
        for ch in range(self.channels):
            ir = self.rng.standard_normal(len(t)) * np.exp(-t * 6.9 / room)
            ir = lowpass(ir, sr, 5000) / math.sqrt(np.sum(ir ** 2))
            self.buf[ch] += wet * convolve(self.buf[ch], ir)
        n_out = int(fade_out * sr)
        self.buf[:, -n_out:] *= np.linspace(1, 0, n_out) ** 2
        self.buf[:, :int(0.005 * sr)] *= np.linspace(0, 1, int(0.005 * sr))
        self.buf -= self.buf.mean(axis=1, keepdims=True)
        self.buf *= 10 ** (-1 / 20) / np.abs(self.buf).max()
        return np.round(self.buf.T * 32767).astype('<i2')


# --- The pieces -------------------------------------------------------------------------------

def morning_waltz(sr, channels):
    """Waltz in G, 3/4 at 144 bpm: flute melody, oom-pah-pah of bass and plucked chords."""
    beat = 60 / 144
    chords = 'G Em C D G Em Am D7 G Em C D7 G'.split()
    shapes = {'G': 'G3 B3 D4', 'Em': 'E3 G3 B3', 'C': 'C4 E4 G4', 'D': 'D4 F#4 A4',
              'Am': 'A3 C4 E4', 'D7': 'D4 F#4 C5'}
    roots = {'G': 'G2', 'Em': 'E2', 'C': 'C3', 'D': 'D3', 'Am': 'A2', 'D7': 'D3'}
    melody = seq('B4:2 D5:1 G5:2 F#5:1 E5:2 C5:1 D5:3 '
                 'B4:1 C5:1 D5:1 E5:2 G5:1 E5:1 D5:1 C5:1 A4:2 F#4:1 '
                 'B4:2 D5:1 G5:2 B5:1 A5:1 G5:1 E5:1 F#5:2 A5:1 G5:3')
    m = Mix(sr, len(chords) * 3 * beat + 1.9, channels, seed=101)
    for bar, name in enumerate(chords):
        t0 = bar * 3 * beat
        m.add(t0, bass(hz(midi(roots[name])), sr, beat * 1.4), 0.55)
        last = bar == len(chords) - 1
        for b in ((1, 2) if not last else (0,)):
            for i, n in enumerate(chord(shapes[name])):
                m.add(t0 + b * beat + 0.012 * i,
                      pluck(hz(n), sr, beat * (0.5 if not last else 2.5), 0.8, m.rng),
                      0.16, -0.35 + 0.35 * i)
    for b, n, d in melody:
        m.add(b * beat, flute(hz(n), sr, d * beat * 0.92, m.rng), 0.42, 0.15)
    return m.finish(wet=0.22)


def sunrise_parade(sr, channels):
    """Bright 4/4 at 116 bpm in C: brass lead, pad, eighth-note bass, kick/snare/hat."""
    beat = 60 / 116
    chords = ['C', 'G', 'Am', 'F', 'C', 'G', 'F G', 'C']
    shapes = {'C': 'C4 E4 G4', 'G': 'B3 D4 G4', 'Am': 'A3 C4 E4', 'F': 'A3 C4 F4'}
    roots = {'C': 'C2', 'G': 'G2', 'Am': 'A2', 'F': 'F2'}
    melody = seq('E5:1 G5:1 C6:1.5 B5:0.5 D6:1 B5:1 G5:2 A5:1 C6:1 E6:1.5 D6:0.5 '
                 'C6:1 A5:1 F5:2 E5:0.5 F5:0.5 G5:1 E5:0.5 G5:0.5 C6:1 B5:1 D6:1 G5:2 '
                 'A5:1 C6:1 B5:1 D6:1 C6:4')
    m = Mix(sr, len(chords) * 4 * beat + 1.6, channels, seed=202)
    k, h = kick(sr), [hat(sr, m.rng) for _ in range(4)]
    s = [snare(sr, m.rng) for _ in range(2)]
    for bar, names in enumerate(chords):
        t0 = bar * 4 * beat
        names = names.split()
        last = bar == len(chords) - 1
        for i, name in enumerate(names):
            span = 4 / len(names)
            m.add(t0 + i * span * beat, pad(chord(shapes[name]), sr, span * beat), 0.22)
            for e in range(int(span * 2) if not last else 1):
                n = midi(roots[name]) + (12 if e % 4 == 3 else 0)
                m.add(t0 + (i * span + e / 2) * beat,
                      bass(hz(n), sr, beat * (0.42 if not last else 2.0)), 0.42)
        if last:
            m.add(t0, k, 0.8)
            m.add(t0, s[0], 0.3)
            continue
        for b in range(4):
            if b in (0, 2):
                m.add(t0 + b * beat, k, 0.8)
            else:
                m.add(t0 + b * beat, s[b // 2], 0.32, 0.1)
            for e in range(2):
                m.add(t0 + (b + e / 2) * beat, h[(b * 2 + e) % 4], 0.12 if e else 0.18, 0.45)
    for b, n, d in melody:
        m.add(b * beat, brass(hz(n), sr, d * beat * 0.9), 0.28, -0.15)
    return m.finish(wet=0.15)


def spring_sea(sr, channels):
    """Calm 72 bpm on the yo scale (D E G A B): koto melody, low arpeggios, waves."""
    beat = 60 / 72
    melody = seq('D5:1 E5:0.5 G5:0.5 A5:2 B5:1 A5:0.5 G5:0.5 E5:2 '
                 'G5:1 A5:1 D6:1.5 B5:0.5 A5:2 G5:0.5 E5:0.5 D5:1')
    arp = ['D3', 'A3', 'D4', 'E4', 'A3', 'D4'] * 6
    seconds = 16 * beat + 2.4
    m = Mix(sr, seconds, channels, seed=303)
    for b, n, d in melody:
        m.add(b * beat, koto(hz(n), sr, d * beat, m.rng), 0.4)
        if d >= 2:
            m.add((b + 0.5) * beat, koto(hz(n + 12), sr, 0.4 * beat, m.rng), 0.12)
    for i, name in enumerate(arp[:33]):
        m.add(i * beat / 2, koto(hz(midi(name)), sr, 0.45 * beat, m.rng), 0.16)
    m.add(16 * beat, koto(hz(midi('D4')), sr, 2.0, m.rng), 0.3)
    m.add(0.0, pad(chord('D3 A3'), sr, seconds - 1.0), 0.16)
    t = times(sr, seconds)
    waves = lowpass(m.rng.standard_normal(len(t)), sr, 700)
    waves *= 0.5 - 0.5 * np.cos(2 * math.pi * t / 6.5)
    m.add(0.0, waves / np.abs(waves).max(), 0.10)
    return m.finish(wet=0.28, room=2.0, fade_out=1.8)


def pocket_march(sr, channels):
    """March in F at 120 bpm: brass tune, oom-pah bass and chords, snare figures."""
    beat = 0.5
    chords = ['F', 'C', 'F', 'Bb', 'F C', 'F']
    shapes = {'F': 'A3 C4 F4', 'C': 'G3 C4 E4', 'Bb': 'Bb3 D4 F4'}
    roots = {'F': 'F2', 'C': 'C2', 'Bb': 'Bb2'}
    melody = seq('C5:1 F5:1 A5:1 F5:1 G5:1.5 F5:0.5 E5:1 C5:1 F5:0.5 G5:0.5 A5:1 C6:1 A5:1 '
                 'Bb5:1 D6:1 Bb5:1 G5:1 A5:1 F5:1 G5:1 E5:1 F5:1 C5:1 F5:2')
    m = Mix(sr, len(chords) * 4 * beat + 1.0, channels, seed=404)
    k = kick(sr)
    s = [snare(sr, m.rng) for _ in range(3)]
    for bar, names in enumerate(chords):
        t0 = bar * 4 * beat
        names = names.split()
        last = bar == len(chords) - 1
        for b in range(4):
            name = names[min(b * len(names) // 4, len(names) - 1)]
            if b % 2 == 0:
                m.add(t0 + b * beat, bass(hz(midi(roots[name])), sr,
                                          beat * (0.8 if not (last and b == 2) else 1.6)), 0.5)
            elif not last or b == 1:
                for n in chord(shapes[name]):
                    m.add(t0 + b * beat, pluck(hz(n), sr, beat * 0.4, 0.7, m.rng), 0.13)
        if not last:
            m.add(t0, k, 0.6)
            m.add(t0 + 2 * beat, k, 0.5)
            for i, off in enumerate((1, 1.5, 1.75, 3, 3.5, 3.75)):
                m.add(t0 + off * beat, s[i % 3], 0.22 if off % 1 == 0 else 0.13)
        else:
            m.add(t0, k, 0.6)
            m.add(t0, s[0], 0.25)
    for b, n, d in melody:
        m.add(b * beat, brass(hz(n), sr, d * beat * 0.88), 0.36)
    return m.finish(wet=0.12, room=1.0, fade_out=0.8)


def night_bells(sr, channels):
    """Slow FM bells in A minor pentatonic at 60 bpm over a soft pad."""
    beat = 1.0
    melody = seq('A4:2 C5:1 E5:1 D5:2 C5:2 G4:2 A4:1 C5:1 E5:2 D5:1 C5:1 A4:3')
    m = Mix(sr, 19.6, channels, seed=505)
    for b, n, d in melody:
        m.add(b * beat, bell(hz(n), sr, d * beat), 0.35)
    for b in range(0, 17, 4):
        m.add(b * beat, bell(hz(midi('A3')), sr, 3.0), 0.2)
    for b, names in ((0, 'A3 C4 E4'), (4, 'F3 A3 C4'), (8, 'C4 E4 G4'), (12, 'G3 B3 D4'),
                     (15, 'A3 C4 E4')):
        m.add(b * beat, pad(chord(names), sr, 4.0 if b < 15 else 3.5), 0.22)
    return m.finish(wet=0.3, room=2.2, fade_out=2.0)


def blue_hour(sr, channels):
    """Mellow ii-V-I at 92 bpm: FM electric piano, walking-ish bass, brushes, melody."""
    beat = 60 / 92
    chords = ['Dm7', 'G7', 'Cmaj7', 'Am7', 'Dm7 G7', 'Cmaj7']
    shapes = {'Dm7': 'F3 A3 C4 E4', 'G7': 'F3 B3 D4 G4', 'Cmaj7': 'E3 G3 B3 D4',
              'Am7': 'G3 C4 E4 A4'}
    roots = {'Dm7': ['D2', 'F2', 'A2', 'C3'], 'G7': ['G2', 'B2', 'D3', 'F2'],
             'Cmaj7': ['C2', 'E2', 'G2', 'B2'], 'Am7': ['A2', 'C3', 'E3', 'G2']}
    melody = seq('F5:1 A5:1 C6:1.5 A5:0.5 B5:1 G5:0.5 F5:0.5 D5:2 E5:1 G5:1 B5:1 C6:1 '
                 'A5:1.5 G5:0.5 E5:1 C5:1 D5:1 F5:1 G5:1 B5:1 C6:4')
    m = Mix(sr, len(chords) * 4 * beat + 1.4, channels, seed=606)
    br = [brush(sr, m.rng) for _ in range(4)]
    for bar, names in enumerate(chords):
        t0 = bar * 4 * beat
        names = names.split()
        last = bar == len(chords) - 1
        for i, name in enumerate(names):
            span = 4 // len(names)
            for j, at in enumerate((0, 1.5) if span == 4 and not last else (0,)):
                dur = (1.5 if j == 0 else 2.5) if span == 4 and not last else span
                for v, n in enumerate(chord(shapes[name])):
                    m.add(t0 + (i * span + at) * beat + 0.008 * v,
                          epiano(hz(n), sr, dur * beat * (1.5 if last else 0.9)), 0.13,
                          -0.4 + 0.25 * v)
            for e in range(span if not last else 1):
                m.add(t0 + (i * span + e) * beat,
                      bass(hz(midi(roots[name][e])), sr, beat * (0.85 if not last else 3)), 0.45)
        for b in range(4 if not last else 1):
            m.add(t0 + b * beat, br[b], 0.10 if b % 2 == 0 else 0.16, 0.35)
            if not last:
                m.add(t0 + (b + 2 / 3) * beat, br[(b + 1) % 4], 0.06, 0.35)
    for b, n, d in melody:
        m.add(b * beat, epiano(hz(n + 12), sr, d * beat * 0.9), 0.06, 0.25)
        m.add(b * beat, flute(hz(n), sr, d * beat * 0.9, m.rng), 0.2, 0.1)
    return m.finish(wet=0.25, room=1.8)


# --- Cover art --------------------------------------------------------------------------------

def cover_sunrise(size):
    """Morning sky: warm vertical gradient, a sun, and three-beat arcs (the waltz cover)."""
    y, x = np.mgrid[0:size, 0:size] / (size - 1)
    top, bottom = np.array([60, 90, 170]), np.array([255, 190, 120])
    img = top + (bottom - top) * y[..., None] ** 0.8
    r = np.hypot(x - 0.5, y - 0.62)
    img = np.where((r < 0.18)[..., None], [255, 240, 170], img)
    for i, rad in enumerate((0.27, 0.34, 0.41)):
        ring = np.abs(r - rad) < 0.012
        img = np.where((ring & (y < 0.62))[..., None], [255, 250 - 20 * i, 220], img)
    ground = np.array([70, 120, 90]) * (1 - 0.8 * (y[..., None] - 0.74))
    img = np.where((y > 0.74)[..., None], ground, img)
    return Image.fromarray(np.clip(img, 0, 255).astype(np.uint8), 'RGB')


def cover_sea(size):
    """Spring sea: blue gradient, layered sine waves and a pink blossom sun."""
    y, x = np.mgrid[0:size, 0:size] / (size - 1)
    img = np.array([235, 225, 240]) + (np.array([120, 170, 230]) - [235, 225, 240]) * \
        y[..., None]
    r = np.hypot(x - 0.68, y - 0.3)
    img = np.where((r < 0.14)[..., None], [240, 140, 170], img)
    for i in range(5):
        level = 0.5 + 0.1 * i + 0.025 * np.sin(2 * math.pi * (x * (2 + i * 0.5) + 0.2 * i))
        shade = np.array([40, 90 + 15 * i, 160 + 15 * i])
        img = np.where((y > level)[..., None], shade, img)
    return Image.fromarray(np.clip(img, 0, 255).astype(np.uint8), 'RGB')


# --- Tag writers ------------------------------------------------------------------------------

def syncsafe(n):
    return bytes([(n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F])


def id3v23(tags, picture=None):
    """ID3v2.3 with UTF-16 text (BOM), and an APIC front cover if PICTURE=(mime, bytes)."""
    frames = b''
    for fid, text in tags:
        data = b'\x01' + text.encode('utf-16')
        frames += fid.encode() + struct.pack('>I', len(data)) + b'\0\0' + data
    if picture:
        mime, data = picture
        data = b'\x00' + mime.encode() + b'\x00' + b'\x03' + b'\x00' + data
        frames += b'APIC' + struct.pack('>I', len(data)) + b'\0\0' + data
    frames += bytes(256)
    return b'ID3\x03\x00\x00' + syncsafe(len(frames)) + frames


def id3v24_appended(tags):
    """ID3v2.4 with UTF-8 text and a footer, to be appended to a file (lib/tags reads it)."""
    frames = b''
    for fid, text in tags:
        data = b'\x03' + text.encode('utf-8')
        frames += fid.encode() + syncsafe(len(data)) + b'\0\0' + data
    size = syncsafe(len(frames))
    return b'ID3\x04\x00\x10' + size + frames + b'3DI\x04\x00\x10' + size


def riff_info(tags):
    body = b'INFO'
    for cid, text in tags:
        data = text.encode('latin-1') + b'\0'
        body += cid.encode() + struct.pack('<I', len(data)) + data + (b'\0' if len(data) & 1
                                                                     else b'')
    return b'LIST' + struct.pack('<I', len(body)) + body


def write_wav(path, pcm, sr, channels, info=b''):
    """Plain PCM WAV: fmt, data, then LIST/INFO after the samples."""
    data = pcm.tobytes()
    fmt = struct.pack('<HHIIHH', 1, channels, sr, sr * channels * 2, channels * 2, 16)
    body = b'WAVE' + b'fmt ' + struct.pack('<I', len(fmt)) + fmt + \
        b'data' + struct.pack('<I', len(data)) + data + (b'\0' if len(data) & 1 else b'') + info
    Path(path).write_bytes(b'RIFF' + struct.pack('<I', len(body)) + body)


# --- Encoding ---------------------------------------------------------------------------------

@dataclass
class Sample:
    file: str
    fmt: str
    title: str
    script: str
    genre: str
    track: int
    rate: int
    channels: int
    render: object
    settings: str
    cover: str = ''
    seconds: float = 0.0
    extra: dict = field(default_factory=dict)


SAMPLES = [
    Sample('01-morning-waltz.mp3', 'MP3', 'Утренний вальс', 'Cyrillic', 'Classical', 1, 44100, 2,
           morning_waltz, 'LAME VBR -V 5, ID3v2.3 (UTF-16) with APIC', cover='JPEG'),
    Sample('02-sunrise-parade.m4a', 'M4A', 'Sunrise Parade', 'Latin', 'Pop', 2, 44100, 2,
           sunrise_parade, 'AAC-LC 112 kbit/s, FFmpeg native encoder, -aac_pns 0, faststart'),
    Sample('03-spring-sea.flac', 'FLAC', '春の海', 'Japanese, CJK', 'New Age', 3, 22050, 1,
           spring_sea, 'FLAC -8, 16-bit, Vorbis comments, PICTURE block', cover='PNG'),
    Sample('04-pocket-march.wav', 'WAV', 'Pocket March', 'Latin', 'March', 4, 16000, 1,
           pocket_march, 'PCM 16-bit, RIFF LIST/INFO after the data chunk'),
    Sample('05-night-bells.amr', 'AMR', 'Night Bells', 'Latin', 'Ambient', 5, 8000, 1,
           night_bells, 'AMR-NB 12.2 kbit/s (MR122), no DTX, appended ID3v2.4 with footer'),
    Sample('06-blue-hour.ogg', 'OGG', 'Blue Hour', 'Latin', 'Jazz', 6, 44100, 2,
           blue_hour, 'Vorbis, oggenc -q 3, stream serial 89'),
]


def run(cmd, **kw):
    subprocess.run([str(c) for c in cmd], check=True, **kw)


def ff(*args):
    run(['ffmpeg', '-nostdin', '-v', 'error', '-y', '-threads', '1', *args])


def find_amrtool(given):
    for cand in (given, os.environ.get('AMRTOOL'), ROOT / 'build/host/audio/amrtool'):
        if cand and Path(cand).is_file() and os.access(cand, os.X_OK):
            return Path(cand)
    out = ROOT / 'build/tools/amrtool'
    src = ROOT / 'test/host/audio/amrtool.c'
    if out.exists() and out.stat().st_mtime >= src.stat().st_mtime:
        return out
    flags = subprocess.run(['pkg-config', '--cflags', '--libs', 'opencore-amrnb', 'opencore-amrwb',
                            'vo-amrwbenc'], check=True, capture_output=True, text=True).stdout
    out.parent.mkdir(parents=True, exist_ok=True)
    run(['cc', '-std=c17', '-O2', src, '-o', out, *flags.split()])
    return out


def tool_version(cmd, line=0):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True)
    except FileNotFoundError:
        return 'missing'
    return (r.stdout or r.stderr).strip().splitlines()[line].strip()


def versions():
    return [
        ('lame', tool_version(['lame', '--version'])),
        ('FFmpeg', tool_version(['ffmpeg', '-version'])),
        ('flac', tool_version(['flac', '--version'])),
        ('oggenc', tool_version(['oggenc', '--version'])),
        ('AMR-NB encoder', 'opencore-amr ' + tool_version(
            ['pkg-config', '--modversion', 'opencore-amrnb']) +
         ' (libopencore-amrnb, through test/host/audio/amrtool.c)'),
        ('numpy', np.__version__),
        ('Pillow', importlib.metadata.version('pillow')),
        ('Python', sys.version.split()[0]),
    ]


def common_tags(s):
    return dict(title=s.title, artist=ARTIST, album=ALBUM, track=s.track, year=YEAR,
                genre=s.genre)


def encode(s, pcm, work, out, amrtool):
    wav = work / f'{s.track}.wav'
    write_wav(wav, pcm, s.rate, s.channels)
    dest = out / s.file
    tmp = work / s.file
    t = common_tags(s)
    if s.fmt == 'MP3':
        run(['lame', '--quiet', '--nohist', '-V', '5', wav, tmp])
        jpeg = work / 'cover.jpg'
        cover_sunrise(300).save(jpeg, 'JPEG', quality=88, progressive=False, optimize=False)
        tag = id3v23([('TIT2', t['title']), ('TPE1', t['artist']), ('TALB', t['album']),
                      ('TRCK', f'{s.track}/{TOTAL}'), ('TYER', str(YEAR)), ('TCON', t['genre'])],
                     ('image/jpeg', jpeg.read_bytes()))
        dest.write_bytes(tag + tmp.read_bytes())
    elif s.fmt == 'M4A':
        ff('-i', wav, '-c:a', 'aac', '-aac_pns', '0', '-b:a', '112k', '-movflags', '+faststart',
           '-fflags', '+bitexact', '-flags:a', '+bitexact', '-map_metadata', '-1',
           '-metadata', f'title={t["title"]}', '-metadata', f'artist={ARTIST}',
           '-metadata', f'album={ALBUM}', '-metadata', f'track={s.track}/{TOTAL}',
           '-metadata', f'date={YEAR}', '-metadata', f'genre={t["genre"]}', dest)
    elif s.fmt == 'FLAC':
        png = work / 'cover.png'
        cover_sea(200).save(png, 'PNG', optimize=False)
        run(['flac', '--silent', '--force', '-8', '--no-padding',
             f'--tag=TITLE={t["title"]}', f'--tag=ARTIST={ARTIST}', f'--tag=ALBUM={ALBUM}',
             f'--tag=TRACKNUMBER={s.track}', f'--tag=TRACKTOTAL={TOTAL}', f'--tag=DATE={YEAR}',
             f'--tag=GENRE={t["genre"]}', f'--picture=3|image/png|||{png}', wav, '-o', dest])
    elif s.fmt == 'WAV':
        write_wav(dest, pcm, s.rate, s.channels,
                  riff_info([('INAM', t['title']), ('IART', ARTIST), ('IPRD', ALBUM),
                             ('ITRK', f'{s.track}/{TOTAL}'), ('ICRD', str(YEAR)), ('IGNR', t['genre'])]))
    elif s.fmt == 'AMR':
        raw = work / 'amr.raw'
        raw.write_bytes(pcm.tobytes())
        run([amrtool, 'enc-nb', '7', '0', raw, tmp])
        tag = id3v24_appended([('TIT2', t['title']), ('TPE1', ARTIST), ('TALB', ALBUM),
                               ('TRCK', f'{s.track}/{TOTAL}'), ('TDRC', str(YEAR)),
                               ('TCON', t['genre'])])
        dest.write_bytes(tmp.read_bytes() + tag)
    elif s.fmt == 'OGG':
        run(['oggenc', '--quiet', '-q', '3', '--serial', '89', '-t', t['title'], '-a', ARTIST,
             '-l', ALBUM, '-N', str(s.track), '-d', str(YEAR), '-G', t['genre'],
             '-c', f'TRACKTOTAL={TOTAL}', wav, '-o', dest])
    else:
        raise ValueError(s.fmt)


PROVENANCE_HEAD = """\
  What:    FW89's built-in sample music (decision D37): six short original pieces, one per
           supported format, preloaded into /data/music/samples/ by tools/fw89.py flash and run
           (--no-samples leaves them out).
  Status:  FW89's own work. The music is synthesised by tools/samples/gen.py from note lists
           written for FW89 (additive, FM and plucked voices, drums from filtered noise; no
           recordings, samples or downloads), and so are the two cover images.
  License: MIT (LICENSE at the top of the repository). The pieces and covers are also
           dedicated to the public domain under CC0 1.0: use them for anything, no attribution
           needed.
  Regenerate: .venv/bin/python tools/samples/gen.py [--out DIR]
           (--check verifies the committed files without encoding; with the encoder versions
           below the files come out byte for byte the same.)
  Tags:    artist "{artist}", album "{album}", year {year}, track n/{total}, the title and
           genre below. MP3: ID3v2.3 (UTF-16) at the start; AMR: ID3v2.4 with a footer
           appended after the frames (AMR has no tag format; lib/tags and audiod bound the
           stream before it); WAV: LIST/INFO after the data chunk; M4A: ilst; FLAC and Ogg:
           Vorbis comments. Covers: a 300x300 baseline JPEG (APIC, front cover) and a 200x200
           RGB PNG (FLAC PICTURE, front cover).

Encoders:
"""


def write_provenance(out, rows):
    text = PROVENANCE_HEAD.format(artist=ARTIST, album=ALBUM, year=YEAR, total=TOTAL)
    text += ''.join(f'  {name + ":":16s} {ver}\n' for name, ver in versions())
    text += '\nFiles:\n\n'
    head = ('File', 'Format', 'Settings', 'Rate/ch', 'Duration', 'Bytes', 'Title (script)',
            'Genre', 'Cover')
    text += '| ' + ' | '.join(head) + ' |\n|' + '---|' * len(head) + '\n'
    for s, size in rows:
        text += (f'| {s.file} | {s.fmt} | {s.settings} | {s.rate} Hz '
                 f'{"stereo" if s.channels == 2 else "mono"} | {s.seconds:.2f} s | {size} | '
                 f'{s.title} ({s.script}) | {s.genre} | {s.cover or "no"} |\n')
    (out / 'PROVENANCE').write_text(text)


def generate(out, amrtool):
    out.mkdir(parents=True, exist_ok=True)
    amrtool = find_amrtool(amrtool)
    (ROOT / 'tmp').mkdir(exist_ok=True)
    rows = []
    with tempfile.TemporaryDirectory(prefix='samples-', dir=ROOT / 'tmp') as work:
        work = Path(work)
        for s in SAMPLES:
            pcm = s.render(s.rate, s.channels)
            s.seconds = len(pcm) / s.rate
            encode(s, pcm, work, out, amrtool)
            size = (out / s.file).stat().st_size
            rows.append((s, size))
            print(f'{s.file}: {size} bytes, {s.seconds:.2f} s')
            if size > MAX_SIZE:
                sys.exit(f'gen.py: {s.file} is over {MAX_SIZE} bytes')
    write_provenance(out, rows)


def check(out, tagdump):
    """Checks the committed files without encoding; returns the number of problems."""
    durations = {}
    prov = out / 'PROVENANCE'
    if prov.exists():
        for line in prov.read_text().splitlines():
            cells = [c.strip() for c in line.strip('|').split('|')]
            if len(cells) == 9 and cells[4].endswith(' s'):
                durations[cells[0]] = float(cells[4][:-2]), int(cells[5])
    tagdump = Path(tagdump) if tagdump else ROOT / 'build/host/media/tagdump'
    if not tagdump.exists():
        print(f'check: {tagdump} missing; tags not checked (build test/host first)')
        tagdump = None
    bad = 0
    for s in SAMPLES:
        path = out / s.file
        problems = []
        if not path.exists():
            print(f'FAIL {s.file}: missing')
            bad += 1
            continue
        size = path.stat().st_size
        if size > MAX_SIZE:
            problems.append(f'{size} bytes is over {MAX_SIZE}')
        if len(s.file.encode()) > DATA_NAME_MAX:
            problems.append(f'name longer than {DATA_NAME_MAX} bytes')
        want_s, want_size = durations.get(s.file, (None, None))
        if want_size is not None and want_size != size:
            problems.append(f'{size} bytes, PROVENANCE says {want_size}')
        if tagdump:
            r = subprocess.run([tagdump, path], capture_output=True, text=True)
            got = json.loads(r.stdout) if r.stdout else {}
            for key, want in common_tags(s).items():
                if got.get(key) != want:
                    problems.append(f'{key} {got.get(key)!r}, want {want!r}')
            if got.get('track_total') != TOTAL:
                problems.append(f'track_total {got.get("track_total")}')
            pic = got.get('picture')
            want_kind = s.cover.lower() or None
            if (pic or {}).get('mime') != want_kind or (pic and pic.get('type') != 3):
                problems.append(f'picture {pic}, want a {want_kind} front cover')
            if want_s and abs(got.get('duration_ms', 0) / 1000 - want_s) > 0.1:
                problems.append(f'duration {got.get("duration_ms")} ms, want {want_s:.2f} s')
            if got.get('damaged'):
                problems.append('tags damaged')
        print(f'{"FAIL" if problems else "ok  "} {s.file} ({size} bytes)'
              + ''.join(f'\n     {p}' for p in problems))
        bad += bool(problems)
    return bad


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                formatter_class=argparse.RawDescriptionHelpFormatter,
                                epilog='\n'.join(__doc__.splitlines()[2:]))
    p.add_argument('--out', default=str(ROOT / 'assets/samples'),
                   help='output directory (default: assets/samples)')
    p.add_argument('--check', action='store_true', help='check the files in OUT, no encoding')
    p.add_argument('--amrtool', help='amrtool binary (test/host/audio)')
    p.add_argument('--tagdump', help='tagdump binary for --check (test/host/media)')
    a = p.parse_args()
    out = Path(a.out).resolve()
    if a.check:
        sys.exit(1 if check(out, a.tagdump) else 0)
    for tool in ('lame', 'ffmpeg', 'flac', 'oggenc'):
        if not shutil.which(tool):
            sys.exit(f'gen.py: {tool} not found')
    generate(out, a.amrtool)


if __name__ == '__main__':
    main()
