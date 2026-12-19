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
    return 0


if __name__ == '__main__':
    sys.exit(main())
