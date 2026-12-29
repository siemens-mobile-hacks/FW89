# SPDX-License-Identifier: MIT
"""Decode the screen recorder worker's actual output, including pause and resume."""
import array
import json
import shutil
import subprocess
import sys
from pathlib import Path

if not shutil.which('ffmpeg') or not shutil.which('ffprobe'):
    sys.exit(77)

for audio in range(4):
    avi = audio % 2
    path = Path(sys.argv[2]) / ('screen%d.%s' % (audio, 'avi' if avi else 'mp4'))
    subprocess.run([sys.argv[1], path, str(audio), str(avi)], check=True)
    streams = json.loads(subprocess.check_output([
        'ffprobe', '-v', 'error', '-of', 'json', '-show_streams', path]))['streams']
    assert len(streams) == (2 if audio else 1)
    video = next(s for s in streams if s['codec_type'] == 'video')
    assert (video['width'], video['height']) == ((80, 96) if avi else (144, 176))
    decode = ['ffmpeg', '-v', 'error', '-i', path]
    colors = subprocess.check_output(decode + [
        '-vf', 'scale=1:1', '-fps_mode', 'passthrough', '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-'])
    assert colors[0] > 160 and colors[-1] > 160 and max(colors[1::3]) < 50
    if audio:
        pcm = subprocess.check_output(decode + ['-vn', '-f', 's16le', '-'])
        assert max(array.array('h', pcm)) > 2000
