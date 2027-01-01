# SPDX-License-Identifier: MIT
"""Screenshot comparison against a golden PNG: exact, with an ignore mask, or of the frame only."""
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


@dataclass
class Bars:
    """Rows of FW89's screen: the status bar ends at STATUS, the title at TITLE, the soft keys
    start at KEYS. test/host/ui/runner.c has the same numbers."""
    status: int
    title: int
    keys: int


# The 130x130 screens show no status bar over an app.
BARS = {(240, 320): Bars(22, 48, 294), (132, 176): Bars(14, 32, 160), (130, 130): Bars(0, 18, 114)}


def below_status(actual, golden, mask=None):
    """The exact comparison without the status bar, and without what MASK hides."""
    bars = BARS.get((golden.shape[1], golden.shape[0]))
    if bars is None:
        return compare(actual, golden, mask)
    mask = np.zeros(golden.shape[:2], dtype=bool) if mask is None else mask.copy()
    if mask.shape == golden.shape[:2]:
        mask[:bars.status] = True
    return compare(actual, golden, mask)


def ink(body):
    """BODY's most common colour, and how many of its pixels have another."""
    colours, counts = np.unique(body.reshape(-1, 3), axis=0, return_counts=True)
    return tuple(colours[counts.argmax()]), body.shape[0] * body.shape[1] - int(counts.max())


def compare_frame(actual, golden, titled=True):
    """For a screen whose text changes with FW89 (a list of commands, of licences): the title
    without what stands at its right (a count) and the soft keys are the golden's; the body has
    its background and between half and twice its ink."""
    bars = BARS.get((golden.shape[1], golden.shape[0]))
    if bars is None or actual.shape != golden.shape:
        return Result(False, f'no frame to compare: {actual.shape} with {golden.shape}')
    width = golden.shape[1]
    top = bars.title if titled else bars.status
    if titled:
        title = np.s_[bars.status:bars.title, :width * 3 // 5]
        if not np.array_equal(actual[title], golden[title]):
            return Result(False, 'the title differs')
    if not np.array_equal(actual[bars.keys:], golden[bars.keys:]):
        return Result(False, 'the soft keys differ')
    body = np.s_[top:bars.keys]
    (paper, got), (golden_paper, want) = ink(actual[body]), ink(golden[body])
    if paper != golden_paper:
        return Result(False, 'the background differs')
    if not want or 2 * got < want or got > 2 * want:
        return Result(False, f'the body has {got} pixels of text and pictures, the golden {want}')
    return Result(True, 'the frame matches')


ROUGH_BLOCK, ROUGH_LIMIT = 8, 14.0


def compare_rough(actual, golden):
    """Whether two pictures look alike: the mean difference of their ROUGH_BLOCK-pixel blocks' average
    colours (0-255) is at most ROUGH_LIMIT. Texts and lines may change; a shifted or torn picture, a
    wrong colour order or a missing part may not."""
    if actual.shape != golden.shape:
        return Result(False, f'size {actual.shape[1]}x{actual.shape[0]} differs from golden '
                             f'{golden.shape[1]}x{golden.shape[0]}')
    h, w = (n // ROUGH_BLOCK for n in golden.shape[:2])

    def blocks(rgb):
        cut = rgb[:h * ROUGH_BLOCK, :w * ROUGH_BLOCK].astype(np.float64)
        return cut.reshape(h, ROUGH_BLOCK, w, ROUGH_BLOCK, 3).mean(axis=(1, 3))
    apart = float(np.abs(blocks(actual) - blocks(golden)).mean())
    return Result(apart <= ROUGH_LIMIT, f'{apart:.1f} apart (at most {ROUGH_LIMIT:.0f})')
