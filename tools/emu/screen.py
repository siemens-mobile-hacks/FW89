# SPDX-License-Identifier: MIT
"""Screenshot comparison against a golden PNG, with an optional ignore mask."""
from dataclasses import dataclass

import numpy as np
from PIL import Image


@dataclass
class Result:
    ok: bool
    message: str
    differing: int = 0
    compared: int = 0
    max_delta: int = 0
    diff: np.ndarray | None = None


def load_rgb(path):
    with Image.open(path) as im:
        return np.asarray(im.convert('RGB'), dtype=np.uint8)


def load_mask(path):
    """True where a pixel is ignored: any colour but black, unless fully transparent."""
    with Image.open(path) as im:
        rgba = np.asarray(im.convert('RGBA'), dtype=np.uint8)
    return (rgba[..., :3].max(axis=2) > 0) & (rgba[..., 3] > 0)


def save_png(rgb, path):
    Image.fromarray(np.asarray(rgb, dtype=np.uint8), 'RGB').save(path)


def compare(actual, golden, mask=None, tolerance=0):
    """Compares two HxWx3 uint8 arrays. A pixel differs when one channel differs by more than
    TOLERANCE. MASK (HxW bool) marks pixels that are not compared; it may hide at most half of
    them, so a wrong mask can't turn a comparison into a pass."""
    if actual.shape != golden.shape:
        return Result(False, f'size {actual.shape[1]}x{actual.shape[0]} differs from golden '
                             f'{golden.shape[1]}x{golden.shape[0]}')
    if mask is None:
        mask = np.zeros(actual.shape[:2], dtype=bool)
    elif mask.shape != actual.shape[:2]:
        return Result(False, f'mask size {mask.shape[1]}x{mask.shape[0]} differs from image '
                             f'{actual.shape[1]}x{actual.shape[0]}')
    elif 2 * int(mask.sum()) > mask.size:
        return Result(False, f'the mask hides {int(mask.sum())} of {mask.size} pixels, more '
                             'than half')
    delta = np.abs(actual.astype(np.int16) - golden.astype(np.int16)).max(axis=2)
    delta[mask] = 0
    bad = delta > tolerance
    differing = int(bad.sum())
    compared = int((~mask).sum())
    max_delta = int(delta.max()) if delta.size else 0
    if differing == 0:
        return Result(True, 'match', 0, compared, max_delta)

    grey = (actual.astype(np.uint16).mean(axis=2) * 0.4).astype(np.uint8)
    diff = np.stack([grey, grey, grey], axis=2)
    diff[mask] = (0, 0, 96)
    diff[bad] = (255, 0, 0)
    return Result(False, f'{differing} of {compared} pixels differ (max channel delta '
                         f'{max_delta}, tolerance {tolerance})',
                  differing, compared, max_delta, diff)


def compare_files(actual, golden, mask=None, tolerance=0):
    return compare(load_rgb(actual), load_rgb(golden),
                   load_mask(mask) if mask else None, tolerance)
