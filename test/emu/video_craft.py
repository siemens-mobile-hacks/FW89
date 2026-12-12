# SPDX-License-Identifier: MIT
"""Crafted metadata for video_test.py's "deep" part: the probe's stack depth on hostile files.

  deep.flv: onMetaData nesting objects, ECMA arrays and strict arrays 40 levels deep (FFmpeg's
            AMF parser recurses with 1 KB of stack a level and stops at 16).
  keys.flv: onMetaData's "keyframes" with 60,000 times and file positions (flvdec's index).
  deep.mp4: 40 nested 'udta' boxes in 'moov' (mov_read_default recurses; FFmpeg stops at 10).
"""
import struct


def _amf_str(s):
    b = s.encode()
    return struct.pack('>H', len(b)) + b


def _amf_num(x):
    return b'\x00' + struct.pack('>d', x)


def _flv_tags(data):
    """(type, timestamp, body) of each tag of an FLV."""
    at = struct.unpack('>I', data[5:9])[0] + 4
    while at + 11 <= len(data):
        kind, size = data[at], int.from_bytes(data[at + 1:at + 4], 'big')
        ts = int.from_bytes(data[at + 4:at + 7], 'big') | data[at + 7] << 24
        yield kind, ts, data[at + 11:at + 11 + size]
        at += 11 + size + 4


def _flv(header, tags):
    out = bytearray(header[:9] + b'\0\0\0\0')
    for kind, ts, body in tags:
        out += bytes([kind]) + len(body).to_bytes(3, 'big') + (ts & 0xFFFFFF).to_bytes(3, 'big')
        out += bytes([ts >> 24]) + b'\0\0\0' + body + struct.pack('>I', 11 + len(body))
    return bytes(out)


def _with_meta(src, meta):
    tags = [t for t in _flv_tags(src) if t[0] != 18]
    return _flv(src, [(18, 0, b'\x02' + _amf_str('onMetaData') + meta)] + tags)


def deep_flv(src, levels=40):
    inner = _amf_num(1)
    for i in range(levels):
        kind = i % 3
        if kind == 0:
            inner = b'\x03' + _amf_str('a') + inner + b'\0\0\x09'
        elif kind == 1:
            inner = b'\x08' + struct.pack('>I', 1) + _amf_str('b') + inner + b'\0\0\x09'
        else:
            inner = b'\x0a' + struct.pack('>I', 1) + inner
    meta = b'\x08' + struct.pack('>I', 2) + _amf_str('duration') + _amf_num(8)
    meta += _amf_str('deep') + inner + b'\0\0\x09'
    return _with_meta(src, meta)


def keys_flv(src, n=60000):
    first = len(src) + n * 18 + 4096  # beyond the metadata, as flvdec checks
    times = b'\x0a' + struct.pack('>I', n) + b''.join(_amf_num(i * 0.1) for i in range(n))
    pos = b'\x0a' + struct.pack('>I', n) + b''.join(_amf_num(first + i * 100) for i in range(n))
    kf = b'\x03' + _amf_str('filepositions') + pos + _amf_str('times') + times + b'\0\0\x09'
    meta = b'\x08' + struct.pack('>I', 2) + _amf_str('duration') + _amf_num(8)
    meta += _amf_str('keyframes') + kf + b'\0\0\x09'
    return _with_meta(src, meta)


def deep_mp4(src, levels=40):
    """src with its moov last (as ffmpeg writes without faststart)."""
    at = 0
    while at + 8 <= len(src):
        size, kind = struct.unpack('>I4s', src[at:at + 8])
        if kind == b'moov':
            break
        at += size
    else:
        raise ValueError('no moov')
    if at + size != len(src):
        raise ValueError('moov is not last')
    box = b''
    for _ in range(levels):
        box = struct.pack('>I', 8 + len(box)) + b'udta' + box
    moov = src[at + 8:at + size] + box
    return src[:at] + struct.pack('>I', 8 + len(moov)) + b'moov' + moov
