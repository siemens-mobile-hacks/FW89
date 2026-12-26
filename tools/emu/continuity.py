#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Whether a capture plays its reference without a break.

  continuity.py noise OUT --seconds S [--rate R] [--band LO,HI] [--seed N]   16-bit stereo test file
  continuity.py check FILE REFERENCE [--allow N]                             exit 1 with more events

The capture is followed through the reference by correlation in steps of 10 ms, so a break shows
whatever the player's counters say: silence put in, sound skipped, sound played twice, a stretch that
isn't the reference's, and the speed. Works through lossy codecs and the DSP's filters. A reference
that repeats itself (a tone) can't be followed: use noise or music.
"""
import argparse
import sys
from dataclasses import dataclass, field

import numpy as np

import audio

STEP_MS = 10
QUIET_MS = 1.0    # noise is never this long near zero
QUIET = 0.02      # of the capture's RMS
SEARCH_S = 0.5    # how far a break is looked for at first
DRIFT = 2         # samples per step


@dataclass
class Event:
    at: float        # s in the capture
    kind: str        # silence, inserted, skipped, repeated, damaged, quiet, lost
    ms: float        # how much was put in or left out
    span_ms: float   # how long the capture didn't follow the reference


@dataclass
class Report:
    start: float = 0.0    # s in the capture
    first: float = 0.0    # s in the reference
    played: float = 0.0   # s of the capture that follow it
    ncc: float = 0.0
    ppm: float = 0.0      # speed against the reference
    events: list = field(default_factory=list)

    def __str__(self):
        text = (f'{self.played:.1f} s from {self.start:.2f} s, reference from {self.first:.2f} s, '
                f'ncc {self.ncc:.3f}, speed {self.ppm:+.0f} ppm, {len(self.events)} breaks')
        return text + ''.join(f'\n  {e.at:9.3f} s {e.kind} {e.ms:.2f} ms (over {e.span_ms:.1f} ms)'
                              for e in self.events)


def noise(seconds, rate=44100, band=(300, 6000), seed=1, level=0.12):
    """Band-limited noise, stereo with different channels; no part of it repeats."""
    rng, n = np.random.default_rng(seed), int(seconds * rate)
    out = []
    size = 1 << 18
    ramp = np.sin(np.linspace(0, np.pi / 2, 2048))
    f = np.fft.rfftfreq(size, 1 / rate)
    keep = (f >= band[0]) & (f <= band[1])
    for _ in range(2):
        x, at = np.zeros(n + size), 0
        while at < n:  # blocks that fade into each other keep long files cheap
            part = np.fft.irfft(np.fft.rfft(rng.standard_normal(size)) * keep, size)
            part[:2048] *= ramp
            part[-2048:] *= ramp[::-1]
            x[at:at + size] += part
            at += size - 2048
        x = x[:n]
        out.append(x * level / np.sqrt(np.mean(np.square(x))))
    return np.clip(np.stack(out, axis=1), -0.99, 0.99)


def _ncc(a, b):
    e = float(np.dot(a, a) * np.dot(b, b))
    return float(np.dot(a, b)) / np.sqrt(e) if e > 1e-18 else 0.0


def _search(part, ref, lo, hi):
    """The best (ncc, start) of PART in REF[lo:hi]."""
    lo, hi = max(0, lo), min(len(ref), hi)
    if hi - lo < len(part):
        return 0.0, 0
    m = audio.correlate(ref[lo:hi], 1, part, 1)
    return m.ncc, lo + int(round(m.offset))


def _quiet_runs(x, rate, rms):
    low = np.concatenate(([0], (np.abs(x) < QUIET * rms).astype(np.int8), [0]))
    edges = np.flatnonzero(np.diff(low))
    return [(a, b) for a, b in zip(edges[::2], edges[1::2]) if (b - a) * 1000 >= QUIET_MS * rate]


def follow(x, rate, ref, ref_rate, end_s=0.0):
    """Follows X through REF. The capture ends where the reference does or, with END_S, where the
    last END_S seconds before a stop are left out."""
    x, ref = audio.mono(x), audio.resample(ref, ref_rate, rate)
    step, r = rate * STEP_MS // 1000, Report()
    active = np.flatnonzero(np.abs(x) > 10 ** (audio.ACTIVE_DB / 20))
    if not len(active):
        r.events.append(Event(0.0, 'lost', 0.0, len(x) * 1000 / rate))
        return r
    last = active[-1] + 1 - int(end_s * rate)
    # The lock leaves out the start, where the DSP's graph may fade in.
    probe = active[0] + rate // 5
    lock, at = _search(x[probe:probe + rate // 2], ref, 0, len(ref))
    if lock < 0.3:
        r.events.append(Event(active[0] / rate, 'lost', 0.0, (last - active[0]) * 1000 / rate))
        return r
    lag = at - probe
    levels = [_ncc(x[i:i + step], ref[i + lag:i + lag + step])
              for i in range(probe, min(probe + rate // 2, last - step), step)]
    normal = float(np.median(levels))
    floor = 0.6 * normal
    r.ncc = normal
    i = max(active[0], -lag)
    while i < probe and _ncc(x[i:i + step], ref[i + lag:i + lag + step]) < floor:
        i += step
    r.start, r.first = i / rate, (i + lag) / rate
    rms = np.sqrt(np.mean(np.square(x[probe:probe + rate // 2])))
    begin, drift, good = i, 0, 0
    while i + step <= last and i + lag + step + DRIFT <= len(ref):
        part = x[i:i + step]
        near = [(_ncc(part, ref[i + lag + d:i + lag + d + step]) - 1e-6 * abs(d), d)
                for d in range(-DRIFT, DRIFT + 1) if i + lag + d >= 0]
        best, d = max(near)
        if best >= floor:
            lag += d
            drift += d
            good += step
            i += step
            continue
        # Look for the place where the capture follows the reference again, near first.
        j, found = i, None
        while found is None and j + 3 * step <= last:
            j += step
            wide = int((SEARCH_S + (j - i) / rate) * rate)
            ncc, where = _search(x[j:j + 2 * step], ref, j + lag - wide, j + lag + wide)
            if ncc >= max(floor, 0.5 * normal + 0.2):
                found = where - j
        if found is None:
            r.events.append(Event(i / rate, 'lost', 0.0, (last - i) * 1000 / rate))
            break
        delta = found - lag
        quiet = sum(b - a for a, b in _quiet_runs(x[max(0, i - step):j + step], rate, rms))
        if abs(delta) <= DRIFT:
            kind = 'damaged'
        elif delta > 0:
            kind = 'skipped'
        else:
            kind = 'silence' if quiet >= -delta // 2 else 'repeated'
        r.events.append(Event(i / rate, kind, abs(delta) * 1000 / rate, (j - i) * 1000 / rate))
        lag, i = found, j
    r.played = good / rate
    r.ppm = drift * 1e6 / max(good, 1)
    for a, b in _quiet_runs(x[begin:i], rate, rms):
        t = (begin + a) / rate
        if not any(e.at - 0.02 <= t <= e.at + e.span_ms / 1000 + 0.02 for e in r.events):
            r.events.append(Event(t, 'quiet', (b - a) * 1000 / rate, (b - a) * 1000 / rate))
    r.events.sort(key=lambda e: e.at)
    return r


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    q = sub.add_parser('noise')
    q.add_argument('out')
    q.add_argument('--seconds', type=float, required=True)
    q.add_argument('--rate', type=int, default=44100)
    q.add_argument('--band', default='300,6000')
    q.add_argument('--seed', type=int, default=1)
    q = sub.add_parser('check')
    q.add_argument('file')
    q.add_argument('reference')
    q.add_argument('--allow', type=int, default=0)
    a = p.parse_args(argv)
    if a.cmd == 'noise':
        audio.write_wav(a.out, a.rate, noise(a.seconds, a.rate, tuple(map(float, a.band.split(','))), a.seed))
        return 0
    rate, x = audio.read_wav(a.file)
    ref_rate, ref = audio.read_wav(a.reference)
    r = follow(x, rate, ref, ref_rate)
    print(r)
    return len(r.events) > a.allow


if __name__ == '__main__':
    sys.exit(main())
