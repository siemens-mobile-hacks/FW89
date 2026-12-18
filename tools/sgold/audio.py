# SPDX-License-Identifier: MIT
"""Validate and optionally embed the S66 route tables, DSP bootstrap and MIDI bank.

The MIDI bank (instrument table and waves) is the same in every SGOLD stock
(tools/re/stock_midi_sgold.py --check); on the S66 v34 its table sits in initialised data."""
import hashlib
import os
from pathlib import Path
import tempfile

if __package__:
    from .layout_plan import plan
else:
    from layout_plan import plan

MARKER = b'FW89-S66-AUDIO2\0'
PARTS = (
    ('route', 0x119d838, 0x11a04de, '7a399ec7c11c4d655f1b3e1d5423ebf3fbb0ce1b0ef11db410b86c9d15f10726'),
    ('stream', 0x11a8886, 0x11aac6e, '63b53f6e21d9670d38a3f469e773bbbefae2bc24cb6849e6f74910ff866a6fce'),
    ('midi_table', 0x9bcec, 0x9d708, 'f00b6fc506d72cb606aeb1e658b488c6b5b0ae662b66f289a2ceda861fbd91f0'),
    ('midi_waves', 0x134de38, 0x1350922,
     '2abf5e2f1b103fa2e8fbd23ef5811f89b8fcb2bb7b70dbc0c27d086584673cb4'),
)


def resources(data, offset=None):
    """Use original NOR offsets or contiguous data immediately after the marker."""
    result = bytearray()
    for name, start, end, expected in PARTS:
        size = end - start
        at = start if offset is None else offset + len(result)
        part = data[at:at + size]
        if hashlib.sha256(part).hexdigest() != expected:
            raise ValueError(f'unsupported S66 audio {name} at {at:#x}')
        result.extend(part)
    return bytes(result)


def embedded(image):
    at = image.find(MARKER)
    if at < 0:
        return False
    if image.find(MARKER, at + 1) >= 0:
        raise ValueError('duplicate S66 audio markers')
    resources(image, at + len(MARKER))
    return True


def generate(base, out):
    """Write OUT/fw89_audio.h with the resources of the owner's backup BASE: the image has no other
    MIDI bank (D118) and no other route or DSP stream."""
    if base is None:
        raise ValueError('the S65/S66 image needs the route, DSP stream and MIDI bank of a stock '
                         'S66 fullflash: set FW89_FULLFLASH_S66 (or FW89_AUDIO_S66) to it')
    header = Path(out) / 'fw89_audio.h'
    data = Path(base).read_bytes()
    plan(data)
    payload = MARKER + resources(data)
    lines = ['/* SPDX-License-Identifier: MIT */', '#pragma once', '#include <stdint.h>',
             'extern const uint8_t fw89_s66_audio[];']
    offset = len(MARKER)
    for name, start, end, _ in PARTS:
        lines += [f'#define FW89_AUDIO_{name.upper()} (fw89_s66_audio + {offset})',
                  f'#define FW89_AUDIO_{name.upper()}_SIZE {end - start}']
        offset += end - start
    lines += ['#ifdef FW89_AUDIO_IMPLEMENTATION',
              'const uint8_t fw89_s66_audio[] __attribute__((aligned(4))) = {']
    for i in range(0, len(payload), 16):
        lines.append('\t' + ', '.join(f'0x{x:02x}' for x in payload[i:i + 16]) + ',')
    lines += ['};', '#endif']
    content = ('\n'.join(lines) + '\n').encode()
    if header.is_file() and header.read_bytes() == content:
        return
    header.parent.mkdir(parents=True, exist_ok=True)
    fd, name = tempfile.mkstemp(dir=header.parent)
    try:
        with os.fdopen(fd, 'wb') as handle:
            handle.write(content)
        os.replace(name, header)
    finally:
        Path(name).unlink(missing_ok=True)
