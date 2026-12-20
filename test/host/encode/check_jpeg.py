# SPDX-License-Identifier: MIT
"""Decodes the JPEGs and BMPs test_encode wrote and compares them with its reference pictures,
and reads the Exif of exif-*.jpg with Pillow and, if installed, exiftool.

python3 test/host/encode/check_jpeg.py DIR    (needs Pillow; exits 77, "skipped", without it)
"""
import json
import math
import shutil
import subprocess
import sys
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    print('check_jpeg: Pillow missing, skipped')
    sys.exit(77)

# The JPEG's own error at each quality, in PSNR (dB) against the 4:2:0 reference.
FLOOR = {'q50': 40.0, 'q100': 48.0}
DEFAULT = 42.0


def psnr(a, b):
    pa, pb = a.tobytes(), b.tobytes()
    err = sum((x - y) ** 2 for x, y in zip(pa, pb)) / len(pa)
    return 99.0 if not err else 10 * math.log10(255 * 255 / err)


# test_encode's exif_example.
EXIF_IFD0 = {0x010F: 'Siemens', 0x0110: 'EL71', 0x0112: 1, 0x011A: 72.0, 0x011B: 72.0,
             0x0128: 2, 0x0131: 'FW89 0.1.0-dev 0000000', 0x0132: '2026:12:19 21:07:05',
             0x0213: 1}
EXIF_SUB = {0x9000: b'0232', 0x9003: '2026:12:19 21:07:05', 0x9004: '2026:12:19 21:07:05',
            0x9010: '-06:00', 0x9011: '-06:00', 0x9012: '-06:00', 0x9101: b'\x01\x02\x03\x00',
            0xA000: b'0100', 0xA001: 1}
EXIFTOOL = {'EXIF:Make': 'Siemens', 'EXIF:Model': 'EL71', 'EXIF:Orientation': 1,
            'EXIF:Software': 'FW89 0.1.0-dev 0000000', 'EXIF:ModifyDate': '2026:12:19 21:07:05',
            'EXIF:DateTimeOriginal': '2026:12:19 21:07:05', 'EXIF:CreateDate': '2026:12:19 21:07:05',
            'EXIF:OffsetTime': '-06:00', 'EXIF:OffsetTimeOriginal': '-06:00',
            'EXIF:OffsetTimeDigitized': '-06:00', 'EXIF:ColorSpace': 1, 'EXIF:ExifVersion': '0232',
            'EXIF:XResolution': 72, 'EXIF:YResolution': 72, 'EXIF:ResolutionUnit': 2,
            'EXIF:YCbCrPositioning': 1, 'JFIF:JFIFVersion': '1 1'}


def check_exif(path, jpeg):
    data = path.read_bytes()
    assert data[2:4] == b'\xff\xe1' and data[6:12] == b'Exif\0\0', 'APP1 right after SOI'
    assert jpeg.info.get('jfif') == 0x0101, 'JFIF APP0 still read'
    exif = jpeg.getexif()
    sub = exif.get_ifd(0x8769)
    w, h = jpeg.size
    for tag, want in EXIF_IFD0.items():
        assert exif.get(tag) == want, (hex(tag), exif.get(tag), want)
    for tag, want in {**EXIF_SUB, 0xA002: w, 0xA003: h}.items():
        assert sub.get(tag) == want, (hex(tag), sub.get(tag), want)
    assert 0x8825 not in exif, 'no GPS'
    print(f'{path.name}: Exif {len(exif)} + {len(sub)} tags, Pillow agrees')
    tool = shutil.which('exiftool')
    if not tool:
        print('  exiftool not installed: skipped')
        return
    out = subprocess.run([tool, '-j', '-n', '-G0', '-a', '-all', '-validate', str(path)], check=True,
                         capture_output=True, text=True).stdout
    got = json.loads(out)[0]
    for tag, want in {**EXIFTOOL, 'EXIF:ExifImageWidth': w, 'EXIF:ExifImageHeight': h}.items():
        assert str(got.get(tag)) == str(want), (tag, got.get(tag), want)
    problems = {k: v for k, v in got.items() if k.endswith(('Warning', 'Error'))}
    assert got.get('ExifTool:Validate') == '0 0 0' and not problems, (got.get('ExifTool:Validate'),
                                                                       problems)
    assert not any(k.startswith('GPS') for k in got), 'no GPS'
    print(f'  exiftool: {len(got)} tags, validate {got["ExifTool:Validate"]}')


def main():
    folder = Path(sys.argv[1])
    names = sorted(p.stem for p in folder.glob('*.jpg'))
    assert len(names) >= 7 and any(n.startswith('exif-') for n in names), names
    for name in names:
        jpeg = Image.open(folder / f'{name}.jpg')
        jpeg.load()
        ref = Image.open(folder / f'{name}.ppm').convert('RGB')
        assert jpeg.format == 'JPEG' and jpeg.mode == 'RGB', (name, jpeg.format, jpeg.mode)
        assert jpeg.size == ref.size, (name, jpeg.size, ref.size)
        assert 'progressive' not in jpeg.info, name
        db = psnr(jpeg.convert('RGB'), ref)
        floor = next((v for k, v in FLOOR.items() if name.endswith(k)), DEFAULT)
        print(f'{name}: {jpeg.size[0]}x{jpeg.size[1]} {(folder / (name + ".jpg")).stat().st_size} '
              f'bytes, {db:.1f} dB (floor {floor})')
        assert db >= floor, name
        if name.startswith('exif-'):
            check_exif(folder / f'{name}.jpg', jpeg)
    bmps = sorted(p.stem for p in folder.glob('*.bmp'))
    assert len(bmps) >= 5, bmps
    for name in bmps:
        bmp = Image.open(folder / f'{name}.bmp')
        bmp.load()
        ref = Image.open(folder / f'{name}-bmp.ppm').convert('RGB')
        assert bmp.format == 'BMP' and bmp.mode == 'RGB', (name, bmp.format, bmp.mode)
        assert bmp.size == ref.size, (name, bmp.size, ref.size)
        assert bmp.tobytes() == ref.tobytes(), name
        print(f'{name}.bmp: {bmp.size[0]}x{bmp.size[1]} {(folder / (name + ".bmp")).stat().st_size} '
              f'bytes, identical to the reference')


if __name__ == '__main__':
    main()
