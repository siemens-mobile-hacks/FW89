# SPDX-License-Identifier: MIT
"""The recordings' AAC encoder (services/audiod/encoder over vo-aacenc, D140): a sine at the
recording rates and bitrates, decoded back by FFmpeg; its frequency, level and length must
survive.

python3 test_aacenc.py AACENC_TOOL DIR     (exits 77 without ffmpeg)"""
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np


def run(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True).stdout


def frame_sizes(path):
    data = path.read_bytes()
    pos = 0
    while pos < len(data):
        assert data[pos:pos + 2] == b'\xff\xf1'
        n = (int.from_bytes(data[pos + 3:pos + 6], 'big') >> 5) & 8191
        assert 7 < n <= 7 + 651, (pos, n)
        yield n - 7
        pos += n
    assert pos == len(data)


def bluetooth(tool, folder, rate):
    """Changes to the frame ceiling must keep the MDCT overlap and sample clock."""
    rng = np.random.default_rng(832)
    x = (rng.uniform(-0.6, 0.6, (rate, 2)) * 32767).astype('<i2')
    raw, aac = folder / f'stereo{rate}.raw', folder / f'stereo{rate}.aac'
    # Abrupt phase changes in one channel expose discarded audible bands.
    t = np.arange(2 * rate) / rate
    wave = np.sin(2 * np.pi * (200 * t + 3900 * t * t))
    pair = np.column_stack((wave * np.sign(np.sin(23 * t)), np.roll(wave, 43)))
    sweep = np.rint(31000 * pair).astype('<i2')
    peaks = [651, 315, 651, 651, 651, 651]
    np.concatenate([x, x, x, np.zeros_like(x), sweep]).tofile(raw)
    run(tool, raw, rate, 2, 128000, aac, *peaks)
    sizes = [[] for _ in peaks]
    frames = 0
    for n in frame_sizes(aac):
        second = frames * 1024 // rate
        assert n <= peaks[second], (rate, frames, n)
        sizes[second].append(n)
        frames += 1
    assert min(np.mean(sizes[i]) for i in (0, 2)) > 400, list(map(np.mean, sizes))
    assert max(sizes[3][3:-1]) < 32, sizes[3]  # no fill on silence
    pcm = run('ffmpeg', '-nostdin', '-v', 'error', '-xerror', '-i', aac, '-f', 's16le', '-')
    out = np.frombuffer(pcm, '<i2').reshape(-1, 2)
    assert len(out) == frames * 1024
    ref = x.astype(float)
    levels = []
    for i in range(3):
        y = out[1600 + i * rate:1600 + (i + 1) * rate]  # stereo AAC delay
        levels.append(10 * np.log10(np.sum(ref ** 2) / np.sum((ref - y) ** 2)))
    assert min(levels[0], levels[2]) > levels[1] + 1 and levels[1] > 0, levels
    start, end = rate // 5, 2 * rate - rate // 5
    ref = sweep[start:end].astype(float)
    y = out[1600 + 4 * rate + start:1600 + 4 * rate + end]
    snr = 10 * np.log10(np.sum(ref ** 2) / np.sum((ref - y) ** 2))
    assert snr > 35, (rate, snr)
    print(f'Bluetooth AAC {rate} Hz, frame maxima {list(map(max, sizes))}, '
          f'SNR {np.round(levels, 1)}, sweep {snr:.1f} dB')

    # 216 kbit/s at 44.1 kHz needs a remainder that exceeds signed 16 bits.
    for bps in (192000, 216000, 224000):
        run(tool, raw, rate, 2, 128000, aac, '--fixed', bps)
        lengths = list(frame_sizes(aac))
        assert len(lengths) == frames and max(lengths) - min(lengths) <= 1
        assert abs(sum(lengths) - frames * 128 * bps / rate) < 1, (rate, bps)
        pcm = run('ffmpeg', '-nostdin', '-v', 'error', '-xerror', '-i', aac, '-f', 's16le', '-')
        out = np.frombuffer(pcm, '<i2').reshape(-1, 2)
        assert len(out) == frames * 1024
        y = out[1600 + 4 * rate + start:1600 + 4 * rate + end]
        snr = 10 * np.log10(np.sum(ref ** 2) / np.sum((ref - y) ** 2))
        assert snr > 35, (rate, bps, snr)

    def decode():
        return np.frombuffer(run('ffmpeg', '-nostdin', '-v', 'error', '-xerror', '-i', aac,
                                 '-f', 'f32le', '-'), '<f4')

    run(tool, raw, rate, 2, 128000, aac)
    original = aac.read_bytes()
    full = decode()
    for gain, factor in ((32768, 1), (5194, 2**(-11/4)), (412, 2**(-25/4)), (0, 0)):
        run(tool, raw, rate, 2, 128000, aac, '--gain', gain)
        if gain == 32768:
            assert aac.read_bytes() == original
        scaled = decode()
        assert len(scaled) == len(full)
        assert np.max(np.abs(scaled - full * factor)) < 1e-5, (rate, gain)
        if gain == 0:
            assert not np.any(scaled)


def main():
    if not shutil.which('ffmpeg'):
        print('test_aacenc: ffmpeg missing, skipped')
        return 77
    tool, folder = sys.argv[1], Path(sys.argv[2])
    folder.mkdir(parents=True, exist_ok=True)
    for rate, bitrate in ((8000, 16000), (16000, 24000), (16000, 32000)):
        seconds, freq = 3, 1000
        t = np.arange(seconds * rate) / rate
        pcm = (0.25 * 32767 * np.sin(2 * np.pi * freq * t)).astype('<i2')
        raw, aac = folder / f'sine{rate}.raw', folder / f'sine{rate}-{bitrate}.aac'
        pcm.tofile(raw)
        info = run(tool, raw, rate, 1, bitrate, aac).decode().strip()
        dec = np.frombuffer(run('ffmpeg', '-v', 'error', '-xerror', '-i', aac, '-f', 's16le',
                                '-ac', '1', '-ar', str(rate), '-'), '<i2').astype(float)
        assert abs(len(dec) - len(pcm)) <= 2048 + 1024, (len(dec), len(pcm))
        mid = dec[rate // 2: rate // 2 + rate]
        spectrum = np.abs(np.fft.rfft(mid * np.hanning(len(mid))))
        peak = np.argmax(spectrum) * rate / len(mid)
        level = 20 * np.log10(np.sqrt(np.mean(mid ** 2)) / 32767 * np.sqrt(2))
        purity = spectrum[np.argmax(spectrum) - 3:np.argmax(spectrum) + 4].sum() / spectrum.sum()
        assert abs(peak - freq) < 5, peak
        assert abs(level - 20 * np.log10(0.25)) < 1, level
        assert purity > 0.9, purity
        kbit = aac.stat().st_size * 8 / seconds / 1000
        print(f'test_aacenc: {rate} Hz at {bitrate // 1000} kbit/s: {info}; '
              f'{kbit:.1f} kbit/s with ADTS, {peak:.0f} Hz at {level:.1f} dBFS, purity {purity:.3f}')
    for rate in (44100, 48000):
        bluetooth(tool, folder, rate)
    return 0


if __name__ == '__main__':
    sys.exit(main())
