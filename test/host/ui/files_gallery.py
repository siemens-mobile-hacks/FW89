#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the real gallery decoders on a green PNG and a silent red MPEG-4 clip."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from PIL import Image


def main():
    runner = Path(sys.argv[1])
    with tempfile.TemporaryDirectory(dir=runner.parent) as directory:
        root = Path(directory)
        media = root / 'card/Previews'
        media.mkdir(parents=True)
        (root / 'data').mkdir()
        for name, color, options in [('a.png', 'lime', ['-frames:v', '1']),
                                     ('b.mp4', 'red', ['-an', '-vcodec', 'mpeg4'])]:
            subprocess.run(['ffmpeg', '-loglevel', 'error', '-f', 'lavfi', '-i',
                            f'color=c={color}:s=96x64:d=1', '-threads', '1', *options,
                            media / name], check=True)
        walk = root / 'gallery.walk'
        walk.write_text("""cfg noanim=1 hold=1 clock=14:41 date=2026-12-07 lang=en theme=dark
status batt=76 card=1 play=none charging=0 locked=0
ui files option /card/Previews/a.png ui.select
key soft_right
key 0:long
key down
key down
key center
expect files/folder
wait 1000
shot first
key right
wait 5000
shot second
key 0
key 1
key 1
expect files/folder
""")
        subprocess.run([runner, '--walk', walk, '--out', root],
                       env=dict(os.environ, DISK_MODEL_DIR=directory), check=True)
        with Image.open(root / 'second.png') as screenshot:
            colors = screenshot.convert('RGB').getcolors(1 << 20)
            # Theme colors and the video glyph alone cannot satisfy these checks.
            assert sum(n for n, (r, g, b) in colors if g > 220 and r + b < 30) > 100
            assert sum(n for n, (r, g, b) in colors if r > 220 and g + b < 30) > 100


if __name__ == '__main__':
    main()
