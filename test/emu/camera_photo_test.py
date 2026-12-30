#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The Camera's photos (D138) from the emulated OV9650 or MT9M111 seeing test/emu/camera_input.py's shapes
picture (--camera image:shapes): one photo at every resolution, quality and file format Settings
offers on EL71/E71 (4 sizes x JPEG Low, Normal, High and BMP), taken with the keys as a user does, saved to
the card's Pictures. On the host each file is decoded and compared with what the sensor saw
(camera_input.sensor, its YCbCr as the OV9650 model makes it) in the geometry of its size: the
1280x1024 frame; the 1280x960 window (rows 32 on) halved for 640x480 (siecamera averages 2x2)
and reduced by the CIF for 320x240 (every 4th sample: the emulator's CIF does not filter; the
handset's may); the halved window's 240x320 at 200,80 for the wallpaper. A BMP at each size is
zoomed (Up in the viewfinder): the same shape from a smaller field about the centre, linear. Checked:
- the size, and no shift against the reference (within SHIFT_PX at the photo's scale);
- Y PSNR and SSIM at least PSNR_MIN / SSIM_MIN for the format and quality;
- the colour of flat areas within COLOUR_MEAN on average (99 % within COLOUR_P99);
- a larger file for a higher quality at each size;
- JPEG Exif: APP1 first, Make, Model (the phone), Software "FW89 ...", Orientation 1, the pixel
  dimensions, the date of the phone's clock; exiftool's validation when it is installed.

  S75 takes one photo at each size, including a VGA BMP, and one zoomed.
  test/emu/camera_photo_test.py --board el71|e71|s75 [--name N] [--no-build]
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

import camera_input as ci
import files_test
import uidemo
import video_test as v
from flac_dsp_test import ROOT, run

MODEL = {'el71': 'EL71', 'e71': 'E71', 's75': 'S75', 'c81': 'C81'}
SIZES = [(1280, 1024), (640, 480), (320, 240), (240, 320)]
QUALITIES = ['Low', 'Normal', 'High']  # 60, 80, 92
ZOOMS = [1280, 1120, 960, 800, 640, 480, 320]  # the field's width at each step
# The step for each size's zoomed photo: enlarged, and one to one (640x480 and 320x240).
ZOOM_STEPS = [2, 4, 6, 3]
# (format, quality index): Y PSNR dB, SSIM, about 3 dB under the emulator's worst (38.5, 42.1,
# 48.1, 53.1 dB over the four sizes). A BMP is the camera's own conversion, lossless.
PSNR_MIN = {('jpg', 0): 35.0, ('jpg', 1): 39.0, ('jpg', 2): 45.0, ('bmp', None): 50.0}
SSIM_MIN = {('jpg', 0): 0.98, ('jpg', 1): 0.985, ('jpg', 2): 0.99, ('bmp', None): 0.998}
COLOUR_MEAN, COLOUR_P99 = 4.0, 18.0
SHIFT_PX = 1
PHOTO = r'IMG_\d{8}_\d{6}(?:-[1-9]\d*)?'


def field(full, w, h, step):
    """The zoomed w x h: the size's own field, smaller by the step, sampled linearly."""
    fw, fh = {(1280, 1024): (1280, 1024), (240, 320): (480, 640)}.get((w, h), (1280, 960))
    fw, fh = fw * ZOOMS[step] // 1280, fh * ZOOMS[step] // 1280

    def axis(n, size, whole):
        at = (np.arange(n) + 0.5) * size / n - 0.5 + (whole - size) / 2
        low = np.floor(at).astype(int)
        return np.clip(low, 0, whole - 1), np.clip(low + 1, 0, whole - 1), at - low

    y0, y1, ty = axis(h, fh, full.shape[0])
    x0, x1, tx = axis(w, fw, full.shape[1])
    ty, tx = ty[:, None, None], tx[None, :, None]
    top = full[y0][:, x0] * (1 - tx) + full[y0][:, x1] * tx
    bottom = full[y1][:, x0] * (1 - tx) + full[y1][:, x1] * tx
    return top * (1 - ty) + bottom * ty


def reference(sensor_rgb, w, h, board, zoom=0):
    """What a lossless camera would give at w x h (float RGB)."""
    full = ci.sensor_yuv(sensor_rgb)
    if zoom:
        return field(full, w, h, zoom)
    if (w, h) == (1280, 1024):
        return full
    window = full[32:992]
    if (w, h) == (640, 480):
        return ci.box(window, 640, 480)
    if (w, h) == (320, 240):
        if board in ('s75', 'c81'):
            # The Micron supplies VGA. W2182 halves it with a 1:2:1 horizontal
            # filter centred on even pixels and averages adjacent lines.
            vga = ci.sensor_yuv(ci.box(sensor_rgb[32:992], 640, 480))
            rows = (vga[::2] + vga[1::2]) / 2
            left = np.pad(rows, ((0, 0), (1, 0), (0, 0)), mode='reflect')
            return (left[:, :-1:2] + 2 * rows[:, ::2] + rows[:, 1::2]) / 4
        # The CIF's own reduction, as the emulator models it: the nearest sample, no filter.
        return window[::4, ::4]
    return ci.box(window, 640, 480)[80:400, 200:440]


def flat(ref):
    """Pixels whose 5x5 neighbourhood is one colour (no edge within 2 pixels)."""
    y = ci.luma(ref)
    lo = hi = y
    for dy in (-2, -1, 0, 1, 2):
        for dx in (-2, -1, 0, 1, 2):
            s = np.roll(np.roll(y, dy, 0), dx, 1)
            lo, hi = np.minimum(lo, s), np.maximum(hi, s)
    mask = hi - lo < 3
    mask[:2], mask[-2:], mask[:, :2], mask[:, -2:] = False, False, False, False
    return mask


def walk_lines(board):
    """The keys: per size, JPEG at each quality, then BMP, then that zoomed; each Settings row
    changed only when it must, from the list's first row (where Settings opens)."""
    lines = ['cfg noanim=1 hold=1', 'expect home', 'key center', 'key 4', 'expect camera/viewfinder',
             'log camera: viewfinder ready']
    state = [0, 1, 0]  # size, quality, format (the defaults)
    zoomed = 0
    shots = []
    for size in range(len(SIZES)):
        step = ZOOM_STEPS[size]
        choices = [(size, q, 0, 0) for q in range(3)] + [(size, 2, 1, 0), (size, 2, 1, step)]
        if board in ('s75', 'c81'):
            choices = [(size, 1, int(size == 1), 0)] + [(size, 1, 1, step)] * (size == 1)
        for *want, zoom in choices:
            if want != state:
                lines += ['key soft_left', 'expect camera/settings']
                focus = 0
                for row in range(3):
                    if want[row] == state[row]:
                        continue
                    lines += ['key down'] * (row - focus) + ['key center', 'expect camera/choice']
                    step = 'down' if want[row] > state[row] else 'up'
                    lines += [f'key {step}'] * abs(want[row] - state[row])
                    lines += ['key center', 'expect camera/settings']
                    focus = row
                    state[row] = want[row]
                lines += ['key soft_right', 'expect camera/viewfinder']
            lines += [f'key {"up" if zoom > zoomed else "down"}'] * abs(zoom - zoomed)
            zoomed = zoom
            ext = 'bmp' if want[2] else 'jpg'
            lines += ['key center', rf'log camera: saved /card/Pictures/{PHOTO}\.{ext}',
                      'await camera/viewfinder+toast']  # the next key puts it away
            shots.append((SIZES[size], None if want[2] else want[1], zoom))
    return lines + ['key soft_right', 'expect menu', 'key soft_right', 'expect home'], shots


def check_exif(path, board, w, h):
    data = path.read_bytes()
    if data[2:4] != b'\xff\xe1' or data[6:12] != b'Exif\0\0':
        raise ValueError(f'{path.name}: no Exif APP1 right after SOI')
    with Image.open(path) as im:
        exif = im.getexif()
        sub = exif.get_ifd(0x8769)
    want = {0x010F: 'Siemens', 0x0110: MODEL[board], 0x0112: 1}
    bad = {hex(k): exif.get(k) for k, val in want.items() if exif.get(k) != val}
    if not str(exif.get(0x0131, '')).startswith('FW89 '):
        bad['Software'] = exif.get(0x0131)
    if (sub.get(0xA002), sub.get(0xA003)) != (w, h):
        bad['PixelDimension'] = (sub.get(0xA002), sub.get(0xA003))
    date = exif.get(0x0132)
    if date and not re.fullmatch(r'20\d\d:\d\d:\d\d \d\d:\d\d:\d\d', date):
        bad['DateTime'] = date
    if bad:
        raise ValueError(f'{path.name}: Exif {bad}')
    tool = shutil.which('exiftool')
    if tool:
        got = json.loads(subprocess.run([tool, '-j', '-validate', '-warning', '-a', str(path)],
                                        check=True, capture_output=True, text=True).stdout)[0]
        if got.get('Validate') not in ('OK', None) or 'Warning' in got:
            raise ValueError(f'{path.name}: exiftool {got.get("Validate")} {got.get("Warning")}')
    return date


def check_photo(path, size, quality, zoom, sensor_rgb, board):
    w, h = size
    with Image.open(path) as im:
        got = np.asarray(im.convert('RGB'), np.float64)
    if got.shape[:2] != (h, w):
        raise ValueError(f'{path.name}: {got.shape[1]}x{got.shape[0]}, expected {w}x{h}')
    ref = reference(sensor_rgb, w, h, board, zoom)
    reach = 3 if w >= 640 else 2
    dx, dy = ci.best_shift(got, ref, reach)
    p = ci.psnr(ci.luma(got), ci.luma(ref))
    s = ci.ssim(ci.luma(got), ci.luma(ref))
    mask = flat(ref)
    err = np.abs(got - ref)[mask].mean(axis=1)
    mean, p99 = float(err.mean()), float(np.percentile(err, 99))
    fmt = path.suffix[1:]
    key = (fmt, quality)
    date = check_exif(path, board, w, h) if fmt == 'jpg' else None
    q = QUALITIES[quality] if quality is not None else '-'
    print(f'camera_photo_test: {path.name} {w}x{h} {fmt} {q} zoom {1280 / ZOOMS[zoom]:.1f}: '
          f'{path.stat().st_size} bytes, '
          f'Y PSNR {p:.1f} dB, SSIM {s:.3f}, flat colour {mean:.1f} (99 % {p99:.1f}), shift '
          f'{dx},{dy}' + (f', Exif {date}' if date else ''))
    fails = []
    if abs(dx) > SHIFT_PX or abs(dy) > SHIFT_PX:
        fails.append(f'shifted {dx},{dy}')
    if p < PSNR_MIN[key] or s < SSIM_MIN[key]:
        fails.append(f'PSNR {p:.1f} < {PSNR_MIN[key]} or SSIM {s:.3f} < {SSIM_MIN[key]}')
    if mean > COLOUR_MEAN or p99 > COLOUR_P99:
        fails.append(f'colour {mean:.1f} / {p99:.1f}')
    if fails:
        raise ValueError(f'{path.name}: ' + ', '.join(fails))


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=list(MODEL))
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--name', default='camera-photo')
    a = p.parse_args()
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        return 77
    work = ROOT / f'build/{a.board}' / Path(a.name).name
    shutil.rmtree(work, ignore_errors=True)
    (work / 'empty').mkdir(parents=True)
    flash, card = work / 'flash.bin', work / 'card.img'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board])
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board,
         '--base', Path(base).resolve(), '--out', flash])
    v.make_card(card, work / 'empty')
    picture = ci.write(work / 'input')['shapes']
    lines, shots = walk_lines(a.board)
    walk = work / 'camera-photo.walk'
    walk.write_text('\n'.join(lines) + '\n')
    log = ROOT / 'build/run' / a.name / 'serial.log'
    failures = []
    uidemo.emu_ok('stop', a.name)
    try:
        if not uidemo.emu_ok('start', a.name, '--device', f'siemens-{a.board}', '--flash', flash,
                             '--serial', '--sdcard', card, '--camera', f'image:{picture}'):
            raise ValueError('the emulator did not start')
        if not uidemo.emu_ok('wait', a.name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 240):
            raise ValueError('boot failed')
        if not uidemo.emu_ok('wait', a.name, '--serial', r'storaged: mounted /card', '--timeout',
                             60) or not uidemo.boot_screen_gone(a.name):
            raise ValueError('no card')
        phone = uidemo.Phone(a.name, a.board)
        uidemo.walk(phone, argparse.Namespace(board=a.board, keys_only=True,
                                              update_goldens=False), log.parent, failures, walk)
    finally:
        uidemo.emu_ok('stop', a.name)
    text = log.read_text(errors='replace')
    for line in text.splitlines():
        if line.startswith(('camera: sensor', 'camera: picture')):
            print(f'camera_photo_test: {line.strip()}')
    if failures:
        raise ValueError('; '.join(failures))
    out = work / 'card'
    files_test.card_files(log.parent / 'sdcard.img', out)
    sensor_rgb = ci.sensor(np.asarray(Image.open(picture).convert('RGB')))
    sizes = {}
    errors = []
    names = re.findall(rf'camera: saved /card/Pictures/({PHOTO}\.(?:jpg|bmp))', text)
    if len(names) != len(shots) or len(set(names)) != len(shots):
        raise ValueError(f'expected {len(shots)} distinct photos, got {names}')
    for name, (size, quality, zoom) in zip(names, shots, strict=True):
        path = out / 'Pictures' / name
        try:
            check_photo(path, size, quality, zoom, sensor_rgb, a.board)
        except (ValueError, OSError) as e:
            errors.append(str(e))
        if quality is not None and path.exists():
            sizes.setdefault(size, []).append(path.stat().st_size)
    for size, lengths in sizes.items():
        if lengths != sorted(lengths) or len(set(lengths)) != len(lengths):
            errors.append(f'{size[0]}x{size[1]}: JPEG lengths {lengths} do not grow with quality')
    for e in errors:
        print(f'FAIL {e}')
    if errors:
        return 1
    (log.parent / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as e:
        sys.exit(f'FAIL {e}')
