#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Makes the JPEG kinds Pillow can't write, for test_pictures.py: arithmetic coding (sequential
and progressive), 12-bit and lossless samples (refused), 4:4:0 and 4:1:1 sampling, one restart
marker per MCU. Each is a 64 x 48 scene (test_pictures.scene) through libjpeg-turbo 3.x's cjpeg.

  make.py CJPEG        (CJPEG: libjpeg-turbo 3.x's cjpeg, e.g. its cjpeg-static)
"""
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from test_pictures import scene  # noqa: E402

KINDS = {
    'arith.jpg': ['-arithmetic'],
    'arith-progressive.jpg': ['-arithmetic', '-progressive'],
    'precision12.jpg': ['-precision', '12'],
    'lossless.jpg': ['-lossless', '1'],
    'sample440.jpg': ['-sample', '1x2,1x1,1x1'],
    'sample411.jpg': ['-sample', '4x1,1x1,1x1'],
    'restart.jpg': ['-restart', '1b'],
}


def main():
    cjpeg = sys.argv[1]
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'scene.ppm'
        scene(64, 48, 3).save(src)
        for name, args in KINDS.items():
            out = HERE / name
            subprocess.run([cjpeg, '-quality', '85', *args, '-outfile', str(out), str(src)],
                           check=True)
            print(f'{name}: {out.stat().st_size} bytes')


if __name__ == '__main__':
    main()
