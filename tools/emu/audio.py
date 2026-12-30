#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""WAV analysis for emulator audio captures.

  audio.py info FILE [--window-ms MS] [--threshold-db DB]
  audio.py silent FILE [--threshold-db DB]               exit 0 if silent, 1 if not
  audio.py tone FILE --freq HZ [--rel-tol R] [--min-duration S] [--max-duration S]
               [--duration S --duration-tol S] [--max-gap-ms MS]
  audio.py correlate FILE REFERENCE [--min NCC]
  audio.py sine OUT --freq HZ --seconds S [--rate R] [--channels C] [--amp A]   16-bit PCM test tone

Levels are in dBFS (a full-scale sine is -3 dBFS RMS).
"""
import argparse
import struct
import sys
from dataclasses import dataclass

import numpy as np

SILENCE_DB = -60.0
ACTIVE_DB = -40.0
WINDOW_MS = 20.0

_PCM, _FLOAT, _EXTENSIBLE = 1, 3, 0xFFFE


def read_wav(path):
    """Returns (rate, samples) with samples as float64 in [-1, 1], shape (frames, channels).

    Reads PCM 8/16/24/32-bit and IEEE float 32/64-bit, plain or WAVE_FORMAT_EXTENSIBLE. A data
    chunk whose size field is 0 or too large (a capture that wasn't closed) is read to the end of
    the file."""
    data = open(path, 'rb').read()
    if data[:4] != b'RIFF' or data[8:12] != b'WAVE':
        raise ValueError(f'{path}: not a RIFF/WAVE file')
    pos, fmt, pcm = 12, None, None
    while pos + 8 <= len(data):
        cid, size = data[pos:pos + 4], struct.unpack('<I', data[pos + 4:pos + 8])[0]
        body = pos + 8
        if cid == b'fmt ':
            fmt = struct.unpack('<HHIIHH', data[body:body + 16])
            if fmt[0] == _EXTENSIBLE and size >= 40:
                fmt = (struct.unpack('<H', data[body + 24:body + 26])[0],) + fmt[1:]
        elif cid == b'data':
            if size == 0 or body + size > len(data):
                size = len(data) - body
            pcm = data[body:body + size]
            break
        pos = body + size + (size & 1)
    if fmt is None or pcm is None:
        raise ValueError(f'{path}: missing fmt or data chunk')
    tag, channels, rate, _, align, bits = fmt
    width = bits // 8
    pcm = pcm[:len(pcm) - len(pcm) % align]
    if tag == _FLOAT and bits in (32, 64):
        x = np.frombuffer(pcm, dtype='<f4' if bits == 32 else '<f8').astype(np.float64)
    elif tag == _PCM and bits == 8:
        x = (np.frombuffer(pcm, dtype=np.uint8).astype(np.float64) - 128) / 128
    elif tag == _PCM and bits in (16, 32):
        x = np.frombuffer(pcm, dtype=f'<i{width}').astype(np.float64) / (1 << (bits - 1))
    elif tag == _PCM and bits == 24:
        b = np.frombuffer(pcm, dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
        x = np.where(v >= 1 << 23, v - (1 << 24), v).astype(np.float64) / (1 << 23)
    else:
        raise ValueError(f'{path}: unsupported format tag {tag}, {bits} bits')
    return rate, x.reshape(-1, channels)


def read_capture(path, failures, label):
    """Record a silent output with no WAV as a failure and let independent checks run."""
    try:
        return read_wav(path)
    except FileNotFoundError:
        failures.append(f'{label}: no audio captured in {path.name}')
        return None


def write_wav(path, rate, samples):
    """Writes float samples, shape (frames,) or (frames, channels), as 16-bit PCM."""
    x = np.asarray(samples, dtype=np.float64)
    if x.ndim == 1:
        x = x[:, None]
    pcm = (np.clip(x, -1, 1) * 32767).round().astype('<i2').tobytes()
    ch = x.shape[1]
    with open(path, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVE')
        f.write(b'fmt ' + struct.pack('<IHHIIHH', 16, _PCM, ch, rate, rate * ch * 2, ch * 2, 16))
        f.write(b'data' + struct.pack('<I', len(pcm)) + pcm)


def mono(samples):
    return samples.mean(axis=1) if samples.ndim == 2 else samples


def to_db(value):
    return 20 * np.log10(max(float(value), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def rms_db(x):
    return to_db(rms(x))


def is_silent(x, threshold_db=SILENCE_DB):
    """True when the RMS of every channel is below THRESHOLD_DB dBFS."""
    x = x if x.ndim == 2 else x[:, None]
    return all(rms_db(x[:, c]) < threshold_db for c in range(x.shape[1]))


def active_segments(x, rate, threshold_db=ACTIVE_DB, window_ms=WINDOW_MS):
    """(start_s, end_s) runs of windows whose RMS is at or above THRESHOLD_DB dBFS."""
    x = mono(x)
    n = max(1, int(rate * window_ms / 1000))
    frames = len(x) // n
    if frames == 0:
        return []
    w = np.sqrt(np.mean(np.square(x[:frames * n].reshape(frames, n)), axis=1))
    on = 20 * np.log10(np.maximum(w, 1e-12)) >= threshold_db
    edges = np.flatnonzero(np.diff(np.concatenate(([0], on.astype(np.int8), [0]))))
    return [(s * n / rate, e * n / rate) for s, e in zip(edges[::2], edges[1::2])]


def dominant_frequency(x, rate):
    """Frequency of the strongest spectral peak, refined by parabolic interpolation."""
    x = mono(x)
    x = x - x.mean()
    if len(x) < 4:
        return 0.0
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x))))
    spec[0] = 0
    k = int(np.argmax(spec))
    if 0 < k < len(spec) - 1:
        a, b, c = np.log(spec[k - 1:k + 2] + 1e-20)
        k = k + 0.5 * (a - c) / (a - 2 * b + c)
    return float(k * rate / len(x))


@dataclass
class Tone:
    frequency: float
    start: float
    duration: float
    level_db: float


def longest_tone(x, rate, threshold_db=ACTIVE_DB):
    """The longest active segment, with its dominant frequency, or None if all is quiet."""
    segs = active_segments(x, rate, threshold_db)
    if not segs:
        return None
    s, e = max(segs, key=lambda se: se[1] - se[0])
    part = mono(x)[int(s * rate):int(e * rate)]
    return Tone(dominant_frequency(part, rate), s, e - s, rms_db(part))


@dataclass
class Span:
    start: float
    end: float
    gaps: list  # (start_s, length_ms) of dropouts inside the tone
    level_db: float


def tone_spans(x, rate, freq, step_ms=1.0, below_db=30.0, split_ms=20.0, edge_db=10.0):
    """The tones of FREQ in X, to STEP_MS, as Spans.

    Slow changes (DC steps, ramps) are taken out by subtracting the mean over one period of the
    tone; the level is the RMS over one period, every STEP_MS. A tone is where the level is
    within BELOW_DB of the loudest step; silence longer than SPLIT_MS separates two tones.
    Inside a tone, a step is a dropout when its level is more than EDGE_DB below the loudest
    step within 25 ms, so slow fades are not dropouts. Edges and gaps are corrected for the
    one-period window (a step counts as on from about a tenth of a period of overlap)."""
    x = mono(x)
    p = max(1, int(round(rate / freq)))
    if len(x) < 2 * p:
        return []
    c = np.concatenate(([0.0], np.cumsum(x)))
    mean = (c[p:] - c[:-p]) / p
    y = x[p // 2:p // 2 + len(mean)] - mean
    c2 = np.concatenate(([0.0], np.cumsum(np.square(y))))
    n = max(1, int(rate * step_ms / 1000))
    level = ((c2[p:] - c2[:-p]) / p)[::n]
    if level.max() <= 1e-20:
        return []
    db = 10 * np.log10(np.maximum(level, 1e-24))
    present = db >= db.max() - below_db
    k = max(1, int(25 / step_ms))
    padded = np.concatenate((np.full(k, -240.0), db, np.full(k, -240.0)))
    local = np.max(np.lib.stride_tricks.sliding_window_view(padded, 2 * k + 1), axis=1)
    on = present & (db >= local - edge_db)
    edges = np.flatnonzero(np.diff(np.concatenate(([0], on.astype(np.int8), [0]))))
    runs = []
    for a, b in zip(edges[::2], edges[1::2]):
        if runs and ((a - runs[-1][1]) * n + 0.8 * p) / rate * 1000 <= split_ms:
            runs[-1][1] = b
        else:
            runs.append([a, b])
    spans = []
    for first, end in runs:
        part = on[first:end]
        ge = np.flatnonzero(np.diff(np.concatenate(([1], part.astype(np.int8), [1]))))
        gaps = [(((first + a) * n + p // 2 + 0.9 * p) / rate, ((b - a) * n + 0.8 * p) / rate * 1000)
                for a, b in zip(ge[::2], ge[1::2])]
        start = first * n + p // 2 + 0.9 * p
        stop = (end - 1) * n + p // 2 + 0.1 * p
        spans.append(Span(start / rate, stop / rate, gaps,
                          rms_db(y[first * n:(end - 1) * n + p])))
    return spans


def tone_span(x, rate, freq, step_ms=1.0, below_db=30.0):
    """All of X's tone of FREQ as one Span, from its first to its last step, with every dropout
    as a gap; None if there is none."""
    spans = tone_spans(x, rate, freq, step_ms, below_db, split_ms=float('inf'))
    return spans[0] if spans else None


def resample(x, rate, new_rate):
    """Linear-interpolation resampling: enough for alignment and correlation, not for listening."""
    x = mono(x)
    if rate == new_rate:
        return x
    n = int(round(len(x) * new_rate / rate))
    return np.interp(np.arange(n) * rate / new_rate, np.arange(len(x)), x)


@dataclass
class Match:
    offset: float
    ncc: float


def correlate(x, rate, ref, ref_rate):
    """Finds where REF fits best inside X and returns that offset (s) with the normalised
    cross-correlation there (1.0 = same waveform up to gain)."""
    x = mono(x)
    ref = resample(ref, ref_rate, rate)
    sign = 1
    if len(x) < len(ref):
        x, ref, sign = ref, x, -1
    m = len(ref)
    if m == 0:
        return Match(0.0, 0.0)
    size = 1 << int(np.ceil(np.log2(len(x) + m)))
    xc = np.fft.irfft(np.fft.rfft(x, size) * np.conj(np.fft.rfft(ref, size)), size)
    xc = xc[:len(x) - m + 1]
    c = np.concatenate(([0.0], np.cumsum(np.square(x))))
    energy = np.maximum(c[m:] - c[:-m], 0) * float(np.dot(ref, ref))
    ncc = np.where(energy > 1e-18, xc / np.sqrt(np.maximum(energy, 1e-18)), 0.0)
    lag = int(np.argmax(ncc))
    return Match(sign * lag / rate, float(ncc[lag]))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('info')
    p.add_argument('file')
    p.add_argument('--threshold-db', type=float, default=ACTIVE_DB)
    p.add_argument('--window-ms', type=float, default=WINDOW_MS)
    p = sub.add_parser('silent')
    p.add_argument('file')
    p.add_argument('--threshold-db', type=float, default=SILENCE_DB)
    p = sub.add_parser('tone')
    p.add_argument('file')
    p.add_argument('--freq', type=float, required=True)
    p.add_argument('--rel-tol', type=float, default=0.01)
    p.add_argument('--min-duration', type=float, default=0.0)
    p.add_argument('--max-duration', type=float)
    p.add_argument('--threshold-db', type=float, default=ACTIVE_DB)
    p.add_argument('--duration', type=float, help='expected length of the tone band (s)')
    p.add_argument('--duration-tol', type=float, default=0.05)
    p.add_argument('--max-gap-ms', type=float, help='longest dropout allowed inside the tone')
    p = sub.add_parser('sine')
    p.add_argument('out')
    p.add_argument('--freq', type=float, required=True)
    p.add_argument('--seconds', type=float, required=True)
    p.add_argument('--rate', type=int, default=16000)
    p.add_argument('--channels', type=int, default=1)
    p.add_argument('--amp', type=float, default=0.5)
    p = sub.add_parser('correlate')
    p.add_argument('file')
    p.add_argument('reference')
    p.add_argument('--min', type=float, default=0.9)
    a = ap.parse_args(argv)

    if a.cmd == 'sine':
        t = np.arange(int(a.seconds * a.rate)) / a.rate
        x = a.amp * np.sin(2 * np.pi * a.freq * t)
        write_wav(a.out, a.rate, np.repeat(x[:, None], a.channels, axis=1))
        return 0
    rate, x = read_wav(a.file)
    if a.cmd == 'info':
        print(f'{a.file}: {rate} Hz, {x.shape[1]} ch, {len(x) / rate:.3f} s')
        for c in range(x.shape[1]):
            peak = to_db(np.abs(x[:, c]).max()) if len(x) else -240
            print(f'  ch{c}: RMS {rms_db(x[:, c]):.1f} dBFS, peak {peak:.1f} dBFS')
        print(f'  silent (< {SILENCE_DB:.0f} dBFS): {is_silent(x)}')
        segs = active_segments(x, rate, a.threshold_db, a.window_ms)
        print(f'  active segments (>= {a.threshold_db:.0f} dBFS): {len(segs)}')
        for s, e in segs[:20]:
            part = mono(x)[int(s * rate):int(e * rate)]
            print(f'    {s:8.3f} - {e:8.3f} s  {dominant_frequency(part, rate):9.1f} Hz  '
                  f'{rms_db(part):6.1f} dBFS')
        return 0
    if a.cmd == 'silent':
        silent = is_silent(x, a.threshold_db)
        print(f'{a.file}: RMS {rms_db(mono(x)):.1f} dBFS, {"silent" if silent else "not silent"}')
        return 0 if silent else 1
    if a.cmd == 'tone':
        t = longest_tone(x, rate, a.threshold_db)
        if t is None:
            print(f'{a.file}: no tone above {a.threshold_db:.0f} dBFS')
            return 1
        print(f'{a.file}: {t.frequency:.1f} Hz for {t.duration:.3f} s from {t.start:.3f} s, '
              f'{t.level_db:.1f} dBFS')
        ok = abs(t.frequency - a.freq) <= a.freq * a.rel_tol and t.duration >= a.min_duration
        if a.max_duration is not None:
            ok = ok and t.duration <= a.max_duration
        if a.duration is not None or a.max_gap_ms is not None:
            s = tone_span(x, rate, a.freq)
            if s is None:
                print(f'{a.file}: no {a.freq:.0f} Hz band')
                return 1
            longest = max((g[1] for g in s.gaps), default=0.0)
            print(f'{a.file}: {a.freq:.0f} Hz band from {s.start:.3f} to {s.end:.3f} s '
                  f'({s.end - s.start:.3f} s), {len(s.gaps)} gaps, longest {longest:.0f} ms')
            if a.duration is not None:
                ok = ok and abs(s.end - s.start - a.duration) <= a.duration_tol
            if a.max_gap_ms is not None:
                ok = ok and longest <= a.max_gap_ms
        return 0 if ok else 1
    ref_rate, ref = read_wav(a.reference)
    m = correlate(x, rate, ref, ref_rate)
    print(f'{a.file}: reference at {m.offset:.3f} s, NCC {m.ncc:.3f} (min {a.min})')
    return 0 if m.ncc >= a.min else 1


if __name__ == '__main__':
    sys.exit(main())
