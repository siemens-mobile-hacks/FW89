# SPDX-License-Identifier: MIT
"""Validate and optionally embed the S66 route tables, DSP bootstrap, MIDI bank and SRT tones, and the DSP
streams of the other phones' stocks.

The MIDI bank (instrument table and waves) is the same in every SGOLD stock
(tools/re/stock_midi_sgold.py --check); on the S66 v34 its table sits in initialised data.

The other streams (doc/hw/sgold-s66-dsp.md) come from the backups of any phones that load them, named as
the tests' (FW89_FULLFLASH_<PHONE>); the image picks its phone's by the hash in the board data."""
import hashlib
import os
from pathlib import Path
import runpy
import struct
import tempfile
from types import SimpleNamespace

if __package__:
    from .layout_plan import plan
else:
    from layout_plan import plan

# By path: the callers have tools/, tools/boardgen/ or neither on theirs.
TOOLS = Path(__file__).resolve().parents[1]
dsp_bundle = SimpleNamespace(**runpy.run_path(str(TOOLS / 'dsp_bundle.py')))
R65_DSP_STREAM = runpy.run_path(str(TOOLS / 'boardgen/r65_stock.py'))['R65_DSP_STREAM']

MARKER = b'FW89-S66-AUDIO2\0'
PARTS = (
    ('route', 0x119d838, 0x11a04de, '7a399ec7c11c4d655f1b3e1d5423ebf3fbb0ce1b0ef11db410b86c9d15f10726'),
    ('stream', 0x11a8886, 0x11aac6e, '63b53f6e21d9670d38a3f469e773bbbefae2bc24cb6849e6f74910ff866a6fce'),
    ('midi_table', 0x9bcec, 0x9d708, 'f00b6fc506d72cb606aeb1e658b488c6b5b0ae662b66f289a2ceda861fbd91f0'),
    ('midi_waves', 0x134de38, 0x1350922,
     '2abf5e2f1b103fa2e8fbd23ef5811f89b8fcb2bb7b70dbc0c27d086584673cb4'),
)
# The stock's 42 SRT tones (doc/hw/srt.md facts S2, G9), the same in every stock but in pieces on the S66: the
# head of each one's SHA-256, in the table's order, and that of the whole table.
TONES_MARKER = b'FW89-SGOLD-SRTS\0'
TONES = (
    '8dcdd93e 5b763ed9 f260457e fed0cd64 a5fbc946 06196d92 4604cae2 6b28c23d 43055634 '
    '403018d2 239accad ee68222a ca125ac5 d701d13e 2790ca50 2e9a1190 932369f3 97e5acca '
    'a45e2b60 ceb5e86b b2174ae4 0a34be0f 65a20977 76a932fa 246935c8 c7f1ce4b c7f1ce4b '
    '5f201f97 5f201f97 47293b00 b2174ae4 0a34be0f 68c07884 89d2e869 0a782eb3 13a06c08 '
    '84e94b0e 1af597bb ce929e8d b52a2445 0943d80a ad55f5fa').split()
TONES_SHA = '93800d6c9855a41e5e8bdf3c49275319e3ec59a9b5ffa71e6abdcc27201dd670'
# Then how many streams follow (16 bits), and the streams one behind the other.
STREAMS_MARKER = b'FW89-SGOLD-DSPS\0'
S66_STREAM = R65_DSP_STREAM['s66']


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


def tones(data):
    """The table of the stock's tones, put together from a fullflash; ValueError when one is missing."""
    found, at = {}, data.find(b'SRTF\0\0')
    while at >= 0:
        tone = data[at:at + 8 + struct.unpack_from('<H', data, at + 6)[0]]
        found.setdefault(hashlib.sha256(tone).hexdigest()[:8], tone)
        at = data.find(b'SRTF\0\0', at + 8)
    table = b''.join(found.get(sha, b'') for sha in TONES)
    if hashlib.sha256(table).hexdigest() != TONES_SHA:
        raise ValueError('the stock\'s SRT tones are not all in this fullflash')
    return table


def embedded(image):
    at = image.find(MARKER)
    if at < 0:
        return False
    if image.find(MARKER, at + 1) >= 0:
        raise ValueError('duplicate S66 audio markers')
    resources(image, at + len(MARKER))
    streams(image)
    return True


def streams(image):
    """SHA-256 of each stream an image has beside the S66's; ValueError for one that no phone's stock
    loads."""
    at = image.find(STREAMS_MARKER)
    if at < 0:
        return []
    if image.find(STREAMS_MARKER, at + 1) >= 0:
        raise ValueError('duplicate DSP stream markers')
    at += len(STREAMS_MARKER) + 2
    found = []
    for _ in range(struct.unpack_from('<H', image, at - 2)[0]):
        stream = dsp_bundle.chain(image, at) or b''
        found.append(hashlib.sha256(stream).hexdigest())
        if found[-1] not in R65_DSP_STREAM.values():
            raise ValueError(f'unsupported DSP stream at {at:#x}')
        at += len(stream)
    return found


def warning(found):
    """What to tell the builder about the phones whose own stream is neither the S66's nor in FOUND, or
    None."""
    groups = [[b.upper() for b, sha in R65_DSP_STREAM.items() if sha == want]
              for want in dict.fromkeys(R65_DSP_STREAM.values()) if want != S66_STREAM and want not in found]
    if not groups:
        return None
    return ("WARNING: the DSP of these phones gets the S66's patch stream, not their own stock's: "
            + '; '.join(', '.join(g) for g in groups) + '. Set FW89_FULLFLASH_<PHONE> to a stock backup of '
            'one phone of each group (doc/hw/sgold-s66-dsp.md)')


def collect():
    """{SHA-256: stream} of the other phones' streams in the backups the environment names."""
    wanted = set(R65_DSP_STREAM.values()) - {S66_STREAM}
    found = {}
    for board in R65_DSP_STREAM:
        path = dsp_bundle.source(board)[1]
        if path is None or len(found) == len(wanted):
            continue
        data = path.read_bytes()
        while hit := dsp_bundle.find_stream(data, None, wanted - set(found)):
            found[hashlib.sha256(hit[1]).hexdigest()] = hit[1]
    return found


def _array(name, data):
    return [f'const uint8_t {name}[] __attribute__((aligned(4))) = {{',
            *('\t' + ', '.join(f'0x{x:02x}' for x in data[i:i + 16]) + ',' for i in range(0, len(data), 16)),
            '};']


def generate(base, out, log=lambda line: None):
    """Write OUT/fw89_audio.h with the resources of the owner's backup BASE, without which there is no
    MIDI bank (D118), route or DSP stream, and the other phones' streams that collect() finds."""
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
    found = collect()
    if __package__ == 'tools.sgold':
        from ..stock_resources import vendor
    else:
        from stock_resources import vendor
    for phone in ('s65', 'cx75', 'c6v'):
        digest = R65_DSP_STREAM[phone]
        if digest not in found:
            stream = vendor(f'{phone}.dsp')
            if hashlib.sha256(stream).hexdigest() != digest:
                raise ValueError(f'{phone}: unapproved vendor DSP stream')
            found[digest] = stream
    if text := warning(found):
        log(text)
    others = STREAMS_MARKER + struct.pack('<H', len(found)) + b''.join(found[sha] for sha in sorted(found))
    head = len(STREAMS_MARKER) + 2
    srt = tones(data)
    lines += ['extern const uint8_t fw89_dsp_streams[];',
              f'#define FW89_DSP_STREAMS (fw89_dsp_streams + {head})',
              f'#define FW89_DSP_STREAMS_SIZE {len(others) - head}',
              'extern const uint8_t fw89_srt_tones[];',
              f'#define FW89_SRT_TONES (fw89_srt_tones + {len(TONES_MARKER)})',
              f'#define FW89_SRT_TONES_SIZE {len(srt)}',
              '#ifdef FW89_AUDIO_IMPLEMENTATION', *_array('fw89_s66_audio', payload),
              *_array('fw89_dsp_streams', others), *_array('fw89_srt_tones', TONES_MARKER + srt), '#endif']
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
