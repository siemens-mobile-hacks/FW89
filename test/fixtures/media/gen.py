#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generates the media fixtures for the lib/tags and mediad host tests.

  gen.py tags OUTDIR             tagged files of every tag version, encoding and picture type,
                                 broken and hostile files, and OUTDIR/expected.json
  gen.py covers OUTDIR           JPEG and PNG covers for the thumbnailer, OUTDIR/covers.json
  gen.py library OUTDIR [-n N] [--card PATH]
                                 a synthetic card: N tagged tracks in artist/album folders,
                                 covers, playlists, and OUTDIR/library.json

Every container is written byte by byte here, so the expected values come from Python's own
codecs, not from the parser under test. Needs Python 3 and Pillow (tools/requirements.txt).
Nothing is downloaded and nothing generated is committed.
"""

import argparse
import base64
import io
import json
import random
import struct
import sys
from pathlib import Path

from PIL import Image

TEXT_MAX = 255  # bytes of UTF-8 kept per field (TAGS_TEXT_MAX - 1)
GENRE_MAX = 63

# ---------------------------------------------------------------------------------------------
# Images


def quad_image(size, colors=((255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0)), mode="RGB"):
    w, h = size
    img = Image.new(mode, size)
    px = img.load()
    for y in range(h):
        for x in range(w):
            c = colors[(1 if x >= w // 2 else 0) + (2 if y >= h // 2 else 0)]
            px[x, y] = c if mode == "RGB" else c + (255,) if mode == "RGBA" else c[0]
    return img


def jpeg(img, progressive=False, quality=92):
    b = io.BytesIO()
    img.save(b, "JPEG", quality=quality, progressive=progressive, optimize=False)
    return b.getvalue()


def png(img):
    b = io.BytesIO()
    img.save(b, "PNG")
    return b.getvalue()


# ---------------------------------------------------------------------------------------------
# Text


def truncate_utf8(s, limit=TEXT_MAX):
    out = ""
    for ch in s:
        if len((out + ch).encode("utf-8")) > limit:
            break
        out += ch
    return out


def clean(s, limit=TEXT_MAX):
    s = "".join(" " if ord(c) < 0x20 or c == "\x7f" else c for c in s)
    return truncate_utf8(s, limit).strip(" ")


# ---------------------------------------------------------------------------------------------
# ID3


def syncsafe(n):
    return bytes([(n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F])


def unsync(data):
    out = bytearray()
    for i, b in enumerate(data):
        out.append(b)
        nxt = data[i + 1] if i + 1 < len(data) else None
        if b == 0xFF and (nxt is None or nxt >= 0xE0 or nxt == 0):
            out.append(0)
    return bytes(out)


def enc_str(enc, s, bom="le", term=False):
    """Encodes one ID3 string. enc 0 takes str (Latin-1) or bytes (any legacy code page)."""
    if enc == 0:
        b = s if isinstance(s, bytes) else s.encode("latin-1")
        return b + (b"\0" if term else b"")
    if enc == 1:
        if bom == "le":
            b = b"\xff\xfe" + s.encode("utf-16-le")
        elif bom == "be":
            b = b"\xfe\xff" + s.encode("utf-16-be")
        else:
            b = s.encode("utf-16-le")
        return b + (b"\0\0" if term else b"")
    if enc == 2:
        return s.encode("utf-16-be") + (b"\0\0" if term else b"")
    return s.encode("utf-8") + (b"\0" if term else b"")


def frame(ver, fid, body, flags=0, size=None):
    if ver == 2:
        n = len(body) if size is None else size
        return fid.encode() + struct.pack(">I", n)[1:] + body
    n = len(body) if size is None else size
    sz = syncsafe(n) if ver == 4 and size is None else struct.pack(">I", n)
    return fid.encode() + sz + struct.pack(">H", flags) + body


def text_frame(ver, fid, s, enc=0, bom="le"):
    if isinstance(s, list):
        parts = [enc_str(enc, v, bom) for v in s]
        sep = b"\0\0" if enc in (1, 2) else b"\0"
        return frame(ver, fid, bytes([enc]) + sep.join(parts))
    return frame(ver, fid, bytes([enc]) + enc_str(enc, s, bom))


def apic_body(ver, mime, ptype, desc, data, enc=0):
    if ver == 2:
        fmt = b"PNG" if "png" in mime else b"JPG"
        return bytes([enc]) + fmt + bytes([ptype]) + enc_str(enc, desc, term=True) + data
    return (bytes([enc]) + mime.encode() + b"\0" + bytes([ptype]) + enc_str(enc, desc, term=True)
            + data)


def id3v2(ver, frames, flags=0, ext=b"", pad=64, unsync_tag=False, footer=False):
    body = ext + b"".join(frames)
    if unsync_tag:
        body = unsync(body)
        flags |= 0x80
    body += b"\0" * pad
    if footer:
        flags |= 0x10
    hdr = b"ID3" + bytes([ver, 0, flags]) + syncsafe(len(body))
    tag = hdr + body
    if footer:
        tag += b"3DI" + bytes([ver, 0, flags]) + syncsafe(len(body))
    return tag


def id3v1(title=b"", artist=b"", album=b"", year=b"", comment=b"", track=None, genre=255):
    def f(b, n):
        b = b if isinstance(b, bytes) else b.encode("latin-1")
        return b[:n].ljust(n, b"\0")
    if track is not None:
        com = f(comment, 28) + b"\0" + bytes([track])
    else:
        com = f(comment, 30)
    return b"TAG" + f(title, 30) + f(artist, 30) + f(album, 30) + f(year, 4) + com + bytes([genre])


# ---------------------------------------------------------------------------------------------
# MPEG audio, ADTS, AMR


def mp3_frames(n, xing_frames=None, br_index=9, mono=False):
    """MPEG-1 layer III, 44.1 kHz. br_index 9 = 128 kbit/s."""
    rates = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]
    br = rates[br_index]
    flen = 144 * br * 1000 // 44100
    hdr = bytes([0xFF, 0xFB, (br_index << 4), 0xC0 if mono else 0x00])
    fr = hdr + b"\0" * (flen - 4)
    out = bytearray()
    if xing_frames is not None:
        x = bytearray(fr)
        side = 17 if mono else 32
        x[4 + side:4 + side + 12] = b"Xing" + struct.pack(">II", 1, xing_frames)
        out += x
    out += fr * n
    return bytes(out), flen, br


def mp3_cbr_duration_ms(audio_bytes, br_kbps):
    return audio_bytes * 8 // br_kbps


def adts_frames(n, flen=200, sf_index=4, channels=2):
    h = bytearray(7)
    h[0] = 0xFF
    h[1] = 0xF1
    h[2] = (1 << 6) | (sf_index << 2) | (channels >> 2)
    h[3] = ((channels & 3) << 6) | ((flen >> 11) & 3)
    h[4] = (flen >> 3) & 0xFF
    h[5] = ((flen & 7) << 5) | 0x1F
    h[6] = 0xFC
    return (bytes(h) + b"\0" * (flen - 7)) * n


def midi_file(title, beats):
    """A format-0 SMF at 120 bpm, 480 ticks a beat: a track name and one note BEATS long."""
    events = b"\x00\xff\x03" + bytes([len(title)]) + title.encode()
    events += b"\x00\xff\x51\x03\x07\xa1\x20\x00\x90\x3c\x64"
    ticks = 480 * beats
    vlq = bytes([0x80 | (ticks >> 7), ticks & 0x7F])
    events += vlq + b"\x80\x3c\x00\x00\xff\x2f\x00"
    return (b"MThd" + struct.pack(">IHHH", 6, 0, 1, 480) +
            b"MTrk" + struct.pack(">I", len(events)) + events)


def amr_file(n_frames):
    return b"#!AMR\n" + (bytes([0x3C]) + b"\0" * 31) * n_frames


# ---------------------------------------------------------------------------------------------
# Vorbis comments, FLAC, Ogg


def vorbis_comment(fields, vendor="FW89 gen.py"):
    v = vendor.encode()
    out = struct.pack("<I", len(v)) + v + struct.pack("<I", len(fields))
    for name, value in fields:
        b = (name + "=").encode() + (value if isinstance(value, bytes) else value.encode("utf-8"))
        out += struct.pack("<I", len(b)) + b
    return out


def flac_picture(ptype, mime, data, desc="", w=0, h=0):
    m = mime.encode()
    d = desc.encode()
    return (struct.pack(">II", ptype, len(m)) + m + struct.pack(">I", len(d)) + d
            + struct.pack(">IIIII", w, h, 24, 0, len(data)) + data)


def flac_block(btype, body, last=False):
    return bytes([(0x80 if last else 0) | btype]) + struct.pack(">I", len(body))[1:] + body


def streaminfo(rate=44100, channels=2, bps=16, total=441000):
    b = struct.pack(">HH", 4096, 4096) + b"\0\0\0" + b"\0\0\0"
    v = (rate << 44) | ((channels - 1) << 41) | ((bps - 1) << 36) | total
    return b + struct.pack(">Q", v) + b"\0" * 16


def flac_file(blocks, audio=b"\xff\xf8" + b"\0" * 300):
    out = b"fLaC"
    for i, (t, body) in enumerate(blocks):
        out += flac_block(t, body, last=i == len(blocks) - 1)
    return out + audio


def _ogg_crc(data):
    crc = 0
    for b in data:
        crc ^= b << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) if crc & 0x80000000 else crc << 1
            crc &= 0xFFFFFFFF
    return crc


def ogg_page(serial, seq, segments, body, granule=0, flags=0):
    hdr = (b"OggS" + bytes([0, flags]) + struct.pack("<qII", granule, serial, seq) + b"\0\0\0\0"
           + bytes([len(segments)]) + bytes(segments))
    page = bytearray(hdr + body)
    page[22:26] = struct.pack("<I", _ogg_crc(bytes(page)))
    return bytes(page)


def lacing(p):
    return [255] * (len(p) // 255) + [len(p) % 255]


def ogg_stream(packets, serial=0x1234, max_segments=255, last_granule=0):
    """The first packet alone on the first page (as Vorbis wants); the others packed with at
    most max_segments lacing values per page, so long packets span pages."""
    pages = [ogg_page(serial, 0, lacing(packets[0]), packets[0], 0, 0x02)]
    segs, body, seq, cont = [], b"", 1, False
    for p in packets[1:]:
        pos = 0
        for lv in lacing(p):
            if len(segs) == max_segments:
                pages.append(ogg_page(serial, seq, segs, body, 0, 0x01 if cont else 0))
                seq += 1
                cont = segs[-1] == 255
                segs, body = [], b""
            segs.append(lv)
            body += p[pos:pos + lv]
            pos += lv
    pages.append(ogg_page(serial, seq, segs, body, last_granule, 0x04 | (0x01 if cont else 0)))
    return b"".join(pages)


def vorbis_id(channels=2, rate=44100, nominal=128000):
    return (b"\x01vorbis" + struct.pack("<IBIiii", 0, channels, rate, 0, nominal, 0)
            + bytes([0xB8, 1]))


def ogg_vorbis(fields, seconds=5, rate=44100, max_segments=255):
    comment = b"\x03vorbis" + vorbis_comment(fields) + b"\x01"
    setup = b"\x05vorbis" + b"\0" * 40
    audio = b"\0" * 500
    return ogg_stream([vorbis_id(rate=rate), comment, setup, audio], max_segments=max_segments,
                      last_granule=seconds * rate)


# ---------------------------------------------------------------------------------------------
# MP4


def atom(t, body):
    t = t if isinstance(t, bytes) else t.encode("latin-1")
    return struct.pack(">I", 8 + len(body)) + t + body


def data_atom(dtype, payload):
    return atom("data", struct.pack(">II", dtype, 0) + payload)


def mp4_file(items, duration_ms=5000, codec=b"mp4a", qt_meta=False, moov_last=False, mvhd_v1=False,
             big_mdat=False):
    if mvhd_v1:
        mvhd = atom("mvhd", bytes([1, 0, 0, 0]) + struct.pack(">QQIQ", 0, 0, 1000, duration_ms)
                    + b"\0" * 80)
    else:
        mvhd = atom("mvhd", bytes(4) + struct.pack(">IIII", 0, 0, 1000, duration_ms) + b"\0" * 80)
    entry = (b"\0" * 6 + struct.pack(">H", 1) + b"\0" * 8 + struct.pack(">HHHH", 2, 16, 0, 0)
             + struct.pack(">I", 44100 << 16))
    stsd = atom("stsd", bytes(4) + struct.pack(">I", 1) + atom(codec, entry))
    trak = atom("trak", atom("mdia", atom("minf", atom("stbl", stsd))))
    ilst = atom("ilst", b"".join(atom(k, v) for k, v in items))
    hdlr = atom("hdlr", bytes(8) + b"mdirappl" + bytes(9))
    meta = atom("meta", (b"" if qt_meta else bytes(4)) + hdlr + ilst)
    moov = atom("moov", mvhd + trak + atom("udta", meta))
    ftyp = atom("ftyp", b"M4A \0\0\0\0M4A mp42isom")
    if big_mdat:
        payload = b"\0" * 1000
        mdat = struct.pack(">I", 1) + b"mdat" + struct.pack(">Q", 16 + len(payload)) + payload
    else:
        mdat = atom("mdat", b"\0" * 1000)
    return ftyp + (mdat + moov if moov_last else moov + mdat)


def mp4_text(s):
    return data_atom(1, s.encode("utf-8"))


# ---------------------------------------------------------------------------------------------
# WAV


def riff_chunk(cid, body):
    return cid + struct.pack("<I", len(body)) + body + (b"\0" if len(body) & 1 else b"")


def wav_file(info=None, id3=None, seconds=1, rate=8000, channels=1, bits=8):
    byte_rate = rate * channels * bits // 8
    fmt = struct.pack("<HHIIHH", 1, channels, rate, byte_rate, channels * bits // 8, bits)
    chunks = riff_chunk(b"fmt ", fmt)
    if info:
        sub = b"".join(riff_chunk(k, v + b"\0") for k, v in info)
        chunks += riff_chunk(b"LIST", b"INFO" + sub)
    chunks += riff_chunk(b"data", b"\x80" * (byte_rate * seconds))
    if id3:
        chunks += riff_chunk(b"id3 ", id3)
    return b"RIFF" + struct.pack("<I", 4 + len(chunks)) + b"WAVE" + chunks


# ---------------------------------------------------------------------------------------------
# The tag fixtures


class Out:
    def __init__(self, root):
        self.root = Path(root)
        self.root.mkdir(parents=True, exist_ok=True)
        self.entries = []

    def add(self, name, data, expect=None, picture=None, options=None, hostile=False,
            no_picture=False):
        (self.root / name).write_bytes(data)
        e = {"file": name, "expect": expect or {}, "options": options or {}, "hostile": hostile}
        if picture is not None:
            pic_name = name + ".pic"
            (self.root / pic_name).write_bytes(picture["data"])
            e["picture"] = {"file": pic_name, **{k: v for k, v in picture.items() if k != "data"}}
        elif no_picture:
            e["picture"] = None
        self.entries.append(e)

    def write_index(self, name):
        (self.root / name).write_text(json.dumps(self.entries, indent=1, ensure_ascii=False) + "\n",
                                      encoding="utf-8")


def gen_tags(root):
    o = Out(root)
    cover = jpeg(quad_image((300, 300)))
    cover_png = png(quad_image((200, 200)))
    icon = png(quad_image((32, 32), ((9, 9, 9),) * 4))
    back = jpeg(quad_image((64, 64), ((1, 2, 3),) * 4))
    o.cover_jpeg, o.cover_png = cover, cover_png

    audio, flen, br = mp3_frames(100)
    cbr_ms = mp3_cbr_duration_ms(len(audio), br)

    ru = "Привет, мир"
    ja = "日本語のタイトル"
    el = "Ελληνικά"
    emoji = "Song \U0001F3B5 note"

    # ID3v1 and v1.1
    o.add("id3v1.mp3", audio + id3v1("Title v1", "Artist v1", "Album v1", "1999", "c", None, 17),
          {"format": "MP3", "title": "Title v1", "artist": "Artist v1", "album": "Album v1",
           "year": 1999, "genre": "Rock", "track": 0, "tag_types": ["id3v1"],
           "duration_ms": cbr_ms, "bitrate": br * 1000, "sample_rate": 44100, "channels": 2},
          no_picture=True)
    o.add("id3v11.mp3", audio + id3v1("T", "A", "B", "2001", "comment", 7, 13),
          {"title": "T", "track": 7, "genre": "Pop", "year": 2001, "tag_types": ["id3v1"]})
    o.add("id3v1-cp1251.mp3", audio + id3v1(ru.encode("cp1251"), "Кино".encode("cp1251")),
          {"title": ru, "artist": "Кино"}, options={"legacy": "cp1251"})
    o.add("id3v1-latin1.mp3", audio + id3v1(ru.encode("cp1251"), "Café".encode("latin-1")),
          {"title": ru.encode("cp1251").decode("latin-1"), "artist": "Café"},
          options={"legacy": "latin1"})

    # ID3v2.2
    t22 = id3v2(2, [text_frame(2, "TT2", "Title 2.2"), text_frame(2, "TP1", "Artist 2.2"),
                    text_frame(2, "TAL", "Album 2.2"), text_frame(2, "TCO", "(17)"),
                    text_frame(2, "TRK", "3/12"), text_frame(2, "TYE", "1998"),
                    text_frame(2, "TP2", "Band 2.2"),
                    frame(2, "PIC", apic_body(2, "image/jpeg", 3, "", cover))])
    o.add("id3v22.mp3", t22 + audio,
          {"title": "Title 2.2", "artist": "Artist 2.2", "album": "Album 2.2", "genre": "Rock",
           "track": 3, "track_total": 12, "year": 1998, "album_artist": "Band 2.2",
           "tag_types": ["id3v22"], "duration_ms": cbr_ms},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "id3-pic"})

    # ID3v2.3, every text encoding
    for enc, bom, name, title in [(0, None, "latin1", "Café Øresund"),
                                  (1, "le", "utf16le-bom", ja),
                                  (1, "be", "utf16be-bom", el),
                                  (1, None, "utf16-nobom", ru),
                                  (2, None, "utf16be", emoji),
                                  (3, None, "utf8", ja + " " + ru)]:
        ver = 4 if enc in (2, 3) else 3
        t = id3v2(ver, [text_frame(ver, "TIT2", title, enc, bom),
                        text_frame(ver, "TPE1", "Artist " + name, enc, bom),
                        text_frame(ver, "TALB", "Album", enc, bom)])
        o.add(f"id3v2{ver}-{name}.mp3", t + audio,
              {"title": title, "artist": "Artist " + name, "album": "Album",
               "tag_types": [f"id3v2{ver}"]})

    # Latin-1 frame holding cp1251, with and without the legacy setting; and UTF-8 in a
    # Latin-1 frame (detected)
    t = id3v2(3, [text_frame(3, "TIT2", ru.encode("cp1251")),
                  text_frame(3, "TPE1", "Ария".encode("cp1251"))])
    o.add("id3v23-cp1251.mp3", t + audio, {"title": ru, "artist": "Ария"},
          options={"legacy": "cp1251"})
    o.add("id3v23-cp1251-as-latin1.mp3", t + audio,
          {"title": ru.encode("cp1251").decode("latin-1")}, options={"legacy": "latin1"})
    t = id3v2(3, [text_frame(3, "TIT2", ja.encode("utf-8"))])
    o.add("id3v23-utf8-in-latin1.mp3", t + audio, {"title": ja}, options={"legacy": "cp1251"})

    # ID3v2.3 full: pictures of several types (icon first, then front cover, then back)
    t = id3v2(3, [text_frame(3, "TIT2", "Full 2.3"), text_frame(3, "TPE1", "Artist"),
                  text_frame(3, "TPE2", "Album Artist"), text_frame(3, "TALB", "Album"),
                  text_frame(3, "TCON", "(17)Hard Rock"), text_frame(3, "TRCK", "5/9"),
                  text_frame(3, "TPOS", "2/3"), text_frame(3, "TYER", "2003"),
                  text_frame(3, "TLEN", "123456"),
                  frame(3, "APIC", apic_body(3, "image/png", 1, "icon", icon)),
                  frame(3, "APIC", apic_body(3, "image/jpeg", 4, "back", back)),
                  frame(3, "APIC", apic_body(3, "image/jpeg", 3, "Front cover", cover, enc=1))])
    o.add("id3v23-full.mp3", t + audio,
          {"title": "Full 2.3", "artist": "Artist", "album_artist": "Album Artist",
           "album": "Album", "genre": "Hard Rock", "track": 5, "track_total": 9, "disc": 2,
           "disc_total": 3, "year": 2003, "duration_ms": cbr_ms},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "id3-apic"})
    # ID3v2.3 frames of a group: its number is before the frame's data
    t = id3v2(3, [frame(3, "TIT2", b"\x07\0Grouped", 0x0020),
                  frame(3, "APIC", b"\x07" + apic_body(3, "image/jpeg", 3, "", cover), 0x0020)])
    o.add("id3v23-group.mp3", t + audio, {"title": "Grouped"},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "id3-apic"})
    # Only an icon and a PNG "other": the PNG wins
    t = id3v2(3, [frame(3, "APIC", apic_body(3, "image/png", 1, "", icon)),
                  frame(3, "APIC", apic_body(3, "image/png", 0, "", cover_png))])
    o.add("id3v23-png-other.mp3", t + audio, {},
          picture={"data": cover_png, "type": 0, "mime": "png", "source": "id3-apic"})
    # Genre forms
    for i, (g, want) in enumerate([("(17)", "Rock"), ("17", "Rock"), ("Synthwave", "Synthwave"),
                                   ("(RX)", "Remix"), ("(CR)", "Cover"), ("((Weird)", "(Weird)"),
                                   ("(191)", "Psybient"), ("(255)", "")]):
        t = id3v2(3, [text_frame(3, "TCON", g)])
        o.add(f"genre-{i}.mp3", t + audio, {"genre": want})

    # ID3v2.3 with tag-level unsynchronisation (the JPEG has 0xFF 0xE0 pairs)
    t = id3v2(3, [text_frame(3, "TIT2", "Unsync 2.3"),
                  frame(3, "APIC", apic_body(3, "image/jpeg", 3, "", cover))], unsync_tag=True)
    assert b"\xff\x00" in t
    o.add("id3v23-unsync.mp3", t + audio, {"title": "Unsync 2.3", "duration_ms": cbr_ms},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "id3-apic"})
    # ID3v2.3 extended header, compressed and encrypted frames (skipped)
    ext = struct.pack(">I", 6) + b"\0\0" + struct.pack(">I", 0)
    t = id3v2(3, [frame(3, "TIT2", b"\0" + b"zlib-data", flags=0x0080),
                  frame(3, "TPE1", b"\x01" + b"enc", flags=0x0040),
                  text_frame(3, "TIT2", "After ext header"), text_frame(3, "TPE1", "Plain")],
              flags=0x40, ext=ext)
    o.add("id3v23-exthdr.mp3", t + audio, {"title": "After ext header", "artist": "Plain"})

    # ID3v2.4: multiple values, TDRC, extended header, footer, per-frame unsync with a data
    # length indicator, UTF-8
    apic = apic_body(4, "image/jpeg", 3, "", cover)
    apic_u = unsync(apic)
    apic_frame = frame(4, "APIC", syncsafe(len(apic)) + apic_u, flags=0x0003)
    ext4 = syncsafe(6) + b"\x01\x00"
    t = id3v2(4, [text_frame(4, "TIT2", "Multi 2.4", 3),
                  text_frame(4, "TPE1", ["One", "Two", "Three"], 3),
                  text_frame(4, "TCON", ["Jazz", "Funk"], 3),
                  text_frame(4, "TDRC", "2004-05-06", 3),
                  text_frame(4, "TRCK", "1", 3), apic_frame], flags=0x40, ext=ext4, footer=True)
    o.add("id3v24-multi.mp3", t + audio,
          {"title": "Multi 2.4", "artist": "One; Two; Three", "genre": "Jazz", "year": 2004,
           "track": 1, "tag_types": ["id3v24"], "duration_ms": cbr_ms},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "id3-apic"})
    # Per-frame unsync without a data length indicator
    t = id3v2(4, [frame(4, "APIC", apic_u, flags=0x0002)])
    o.add("id3v24-unsync-nodli.mp3", t + audio, {},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "id3-apic"})
    # iTunes: plain 32-bit frame sizes in a v2.4 tag. 212 has a byte >= 0x80; 256 is a valid
    # syncsafe number (128) that leads nowhere, so the plain size is tried.
    for n in (200, 244):
        long_title = "Long title " + "x" * n
        body = bytes([3]) + long_title.encode()
        itunes = (b"TIT2" + struct.pack(">I", len(body)) + b"\0\0" + body
                  + b"TPE1" + struct.pack(">I", 7) + b"\0\0" + b"\x03iTunes")
        o.add(f"id3v24-itunes-sizes-{n}.mp3", id3v2(4, [itunes]) + audio,
              {"title": long_title, "artist": "iTunes"})
    # Appended v2.4 tag with footer, before ID3v1
    tail = id3v2(4, [text_frame(4, "TIT2", "Appended", 3), text_frame(4, "TALB", "Tail album", 3)],
                 pad=0, footer=True)
    o.add("id3v24-appended.mp3", audio + tail + id3v1("V1 title", "V1 artist", "V1 album"),
          {"title": "Appended", "album": "Tail album", "artist": "V1 artist",
           "tag_types": ["id3v1", "id3v24"], "duration_ms": cbr_ms})
    # v2 + v1: v1 fills what v2 lacks
    t = id3v2(3, [text_frame(3, "TIT2", "From v2")])
    o.add("id3v2-plus-v1.mp3", t + audio + id3v1("From v1", "Artist v1", "Album v1", "1990"),
          {"title": "From v2", "artist": "Artist v1", "album": "Album v1", "year": 1990,
           "tag_types": ["id3v1", "id3v23"]})
    # Long values are cut on a code-point boundary
    longv = "é" * 300
    t = id3v2(3, [text_frame(3, "TIT2", longv, 1)])
    o.add("id3v23-long.mp3", t + audio, {"title": truncate_utf8(longv)})
    # Control characters become spaces; blank values stay empty
    t = id3v2(3, [text_frame(3, "TIT2", "Tab\there\nnewline"),
                  text_frame(3, "TPE1", "   ")])
    o.add("id3v23-controls.mp3", t + audio, {"title": "Tab here newline", "artist": ""})

    # VBR MP3 with a Xing header, mono
    vaudio, _, _ = mp3_frames(200, xing_frames=200, mono=True)
    o.add("xing.mp3", id3v2(3, [text_frame(3, "TIT2", "VBR")]) + vaudio,
          {"title": "VBR", "duration_ms": 200 * 1152 * 1000 // 44100, "channels": 1})
    # ADTS AAC
    adts = adts_frames(100)
    o.add("adts.aac", id3v2(3, [text_frame(3, "TIT2", "ADTS")]) + adts,
          {"format": "AAC", "title": "ADTS", "sample_rate": 44100, "channels": 2,
           "duration_ms": 100 * 1024 * 1000 // 44100})
    # AMR
    o.add("speech.amr", amr_file(50), {"format": "AMR", "duration_ms": 1000, "sample_rate": 8000})
    # MIDI: the first track's name and the length of its notes
    o.add("tune.mid", midi_file("Tune", 4), {"format": "MIDI", "title": "Tune", "duration_ms": 2000})
    words = struct.pack("<8H", 0xFFFA, 0, 440, 500, 0xFFFF, 500, 0xFFF9, 3)
    o.add("ring.srt", struct.pack("<4sHH", b"SRTF", 0, len(words)) + words,
          {"format": "SRT", "duration_ms": 2988})  # 6 x 108 ticks of 60/13 ms

    # MP4
    items = [(b"\xa9nam", mp4_text("MP4 title")), (b"\xa9ART", mp4_text("MP4 artist")),
             (b"aART", mp4_text("MP4 album artist")), (b"\xa9alb", mp4_text(ja)),
             (b"\xa9gen", mp4_text("Electronic")), (b"\xa9day", mp4_text("2010-01-02T00:00:00Z")),
             (b"trkn", data_atom(0, struct.pack(">HHHH", 0, 4, 10, 0))),
             (b"disk", data_atom(0, struct.pack(">HHH", 0, 1, 2))),
             (b"covr", data_atom(13, cover)), (b"----", atom("mean", b"\0\0\0\0com.apple.iTunes"))]
    o.add("itunes.m4a", mp4_file(items),
          {"format": "M4A", "title": "MP4 title", "artist": "MP4 artist",
           "album_artist": "MP4 album artist", "album": ja, "genre": "Electronic",
           "year": 2010, "track": 4, "track_total": 10, "disc": 1, "disc_total": 2,
           "duration_ms": 5000, "sample_rate": 44100, "channels": 2, "tag_types": ["mp4"]},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "mp4-covr"})
    items = [(b"\xa9nam", data_atom(2, "UTF-16 title".encode("utf-16-be"))),
             (b"gnre", data_atom(0, struct.pack(">H", 10))), (b"covr", data_atom(14, cover_png))]
    o.add("quicktime.m4a", mp4_file(items, qt_meta=True, moov_last=True, mvhd_v1=True,
                                    big_mdat=True, duration_ms=61000),
          {"title": "UTF-16 title", "genre": "Metal", "duration_ms": 61000},
          picture={"data": cover_png, "type": 3, "mime": "png", "source": "mp4-covr"})
    o.add("alac.m4a", mp4_file([(b"\xa9nam", mp4_text("ALAC"))], codec=b"alac"),
          {"format": "MP4", "title": "ALAC"})

    # FLAC
    vc = vorbis_comment([("TITLE", "FLAC title"), ("ARTIST", "First"), ("artist", "Second"),
                         ("ALBUM", el), ("ALBUMARTIST", "Various"), ("GENRE", "Classical"),
                         ("GENRE", "Baroque"), ("DATE", "1985-03-01"), ("TRACKNUMBER", "2"),
                         ("TRACKTOTAL", "11"), ("DISCNUMBER", "1/2"), ("COMMENT", "x" * 2000)])
    blocks = [(0, streaminfo()), (4, vc),
              (6, flac_picture(3, "image/jpeg", cover, "front", 300, 300)), (1, b"\0" * 100)]
    o.add("tagged.flac", flac_file(blocks),
          {"format": "FLAC", "title": "FLAC title", "artist": "First; Second", "album": el,
           "album_artist": "Various", "genre": "Classical", "year": 1985, "track": 2,
           "track_total": 11, "disc": 1, "disc_total": 2, "duration_ms": 10000,
           "sample_rate": 44100, "channels": 2, "tag_types": ["flac_picture", "vorbis"]},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "flac"})
    # FLAC with a leading ID3v2 tag: Vorbis comments win, ID3 fills the gaps
    t = id3v2(3, [text_frame(3, "TIT2", "ID3 title"), text_frame(3, "TALB", "ID3 album")])
    vc = vorbis_comment([("TITLE", "Native title")])
    o.add("id3-then.flac", t + flac_file([(0, streaminfo()), (4, vc)]),
          {"format": "FLAC", "title": "Native title", "album": "ID3 album"})
    # METADATA_BLOCK_PICTURE in FLAC's Vorbis comment
    mbp = base64.b64encode(flac_picture(3, "image/png", cover_png)).decode()
    vc = vorbis_comment([("METADATA_BLOCK_PICTURE", mbp)])
    o.add("mbp.flac", flac_file([(0, streaminfo()), (4, vc)]), {},
          picture={"data": cover_png, "type": 3, "mime": "png", "source": "vorbis"})

    # Ogg Vorbis, with the picture comment spread over several pages
    mbp = base64.b64encode(flac_picture(3, "image/jpeg", cover, "a description")).decode()
    fields = [("TITLE", "Ogg title"), ("ARTIST", ru), ("ALBUM", "Ogg album"),
              ("TRACKNUMBER", "9/10"), ("DATE", "2020"), ("GENRE", "Ambient"),
              ("METADATA_BLOCK_PICTURE", mbp)]
    o.add("vorbis.ogg", ogg_vorbis(fields, seconds=7, max_segments=16),
          {"format": "Vorbis", "title": "Ogg title", "artist": ru, "album": "Ogg album",
           "track": 9, "track_total": 10, "year": 2020, "genre": "Ambient", "duration_ms": 7000,
           "sample_rate": 44100, "channels": 2, "tag_types": ["vorbis"]},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "vorbis"})
    o.add("vorbis-small.ogg", ogg_vorbis([("title", "lower case names")], seconds=3),
          {"title": "lower case names", "duration_ms": 3000})

    # WAV
    info = [(b"INAM", "Ромашка".encode("cp1251")), (b"IART", b"WAV artist"),
            (b"IPRD", b"WAV album"), (b"IGNR", b"Speech"), (b"ICRD", b"2011-07-01"),
            (b"ITRK", b"4")]
    o.add("info.wav", wav_file(info, seconds=2),
          {"format": "WAV", "title": "Ромашка", "artist": "WAV artist", "album": "WAV album",
           "genre": "Speech", "year": 2011, "track": 4, "duration_ms": 2000, "sample_rate": 8000,
           "channels": 1, "tag_types": ["riff_info"]}, options={"legacy": "cp1251"})
    o.add("info-utf8.wav", wav_file([(b"INAM", ja.encode())]), {"title": ja})
    t = id3v2(3, [text_frame(3, "TIT2", "WAV ID3 title", 1),
                  frame(3, "APIC", apic_body(3, "image/jpeg", 3, "", cover))])
    o.add("id3chunk.wav", wav_file([(b"INAM", b"INFO title"), (b"IART", b"INFO artist")], id3=t),
          {"title": "WAV ID3 title", "artist": "INFO artist", "tag_types": ["id3v23", "riff_info"]},
          picture={"data": cover, "type": 3, "mime": "jpeg", "source": "id3-apic"})

    gen_hostile(o, audio, cover)
    o.write_index("expected.json")
    return o


def gen_hostile(o, audio, cover):
    H = dict(hostile=True)
    rng = random.Random(89)
    le = lambda n: struct.pack("<I", n)  # noqa: E731
    be = lambda n: struct.pack(">I", n)  # noqa: E731
    ftyp = atom("ftyp", b"M4A ")
    v3 = b"ID3\x03\x00\x00"
    o.add("empty.mp3", b"", {"ret": -2}, **H)
    o.add("random.mp3", bytes(rng.getrandbits(8) for _ in range(20000)), {}, **H)
    o.add("zeros.mp3", b"\0" * 5000, {"ret": -2}, **H)
    # ID3v2 declares 200 MB in a 300-byte file
    o.add("id3-truncated.mp3", v3 + syncsafe(200 << 20) + text_frame(3, "TIT2", "Cut") + b"\0" * 50,
          {"title": "Cut", "damaged": True}, **H)
    # A frame that claims 256 MB
    o.add("id3-huge-frame.mp3", id3v2(3, [frame(3, "TIT2", b"\0abc", size=0x0FFFFFFF)]) + audio, {},
          **H)
    apic = apic_body(3, "image/jpeg", 3, "", cover[:100])
    o.add("id3-huge-apic.mp3", id3v2(3, [text_frame(3, "TIT2", "Huge APIC"),
                                         frame(3, "APIC", apic, size=0x7FFFFFF0)]),
          {"title": "Huge APIC"}, no_picture=True, **H)
    # Ten chained ID3v2 headers, each of size 0
    o.add("id3-chain.mp3", (v3 + syncsafe(0)) * 10 + audio, {}, **H)
    # Unsync tag ending in 0xFF, garbage frame IDs
    t = id3v2(3, [b"\x01\x02\x03\x04" + b"\xff" * 30], unsync_tag=True, pad=0)
    o.add("id3-garbage-ids.mp3", t + audio, {"damaged": True}, **H)
    # APIC with no terminator for the MIME type
    t = id3v2(3, [frame(3, "APIC", b"\0image/jpeg-without-end")])
    o.add("id3-apic-noterm.mp3", t + audio, {}, no_picture=True, **H)
    # v2.4 frame size not syncsafe and too large
    t = b"ID3\x04\x00\x00" + syncsafe(30) + b"TIT2\xff\xff\xff\xff\0\0\x03abc" + b"\0" * 13
    o.add("id3v24-badsize.mp3", t + audio, {}, **H)
    # MP4: atom size 4, size 1 with a huge 64-bit size, deep nesting, many tiny atoms
    o.add("mp4-small-atom.m4a", ftyp + be(4) + b"moov" + b"\0" * 64, {}, **H)
    o.add("mp4-largesize.m4a", ftyp + be(1) + b"moov" + struct.pack(">Q", 1 << 62) + b"\0" * 64,
          {"damaged": True}, **H)
    deep = b"\0" * 16
    for _ in range(200):
        deep = atom("moov", deep)
    o.add("mp4-deep.m4a", ftyp + deep, {"damaged": True}, **H)
    ilst = atom("ilst", atom("free", b"") * 6000)
    o.add("mp4-many.m4a", ftyp + atom("moov", atom("udta", atom("meta", bytes(4) + ilst))),
          {"damaged": True}, **H)
    o.add("mp4-size0.m4a", ftyp + be(0) + b"moov" + be(0) + b"udta" + b"\0" * 32, {}, **H)
    covr = be(0x7FFFFFFF) + b"data" + b"\0\0\0\x0d\0\0\0\0" + cover[:64]
    o.add("mp4-covr-huge.m4a", mp4_file([(b"covr", covr)]), {}, no_picture=True, **H)
    # FLAC: 300 empty blocks, never last; huge comment count and length; bad picture
    o.add("flac-blocks.flac", b"fLaC" + b"\x01\0\0\0" * 300, {"format": "FLAC"}, **H)
    vc = le(4) + b"vend" + le(0xFFFFFFFF) + le(0xFFFFFFF0) + b"TITLE=x"
    o.add("flac-vc-huge.flac", flac_file([(0, streaminfo()), (4, vc)]), {"damaged": True}, **H)
    o.add("flac-vc-vendor.flac", flac_file([(4, le(0x7FFFFFFF) + b"x")]), {"damaged": True}, **H)
    pic = struct.pack(">II", 3, 0xFFFFFF00) + b"image/jpeg"
    o.add("flac-pic-bad.flac", flac_file([(0, streaminfo()), (6, pic)]), {"damaged": True},
          no_picture=True, **H)
    pic = flac_picture(3, "image/jpeg", cover)[:-len(cover)] + cover[:500]
    o.add("flac-pic-short.flac", flac_file([(0, streaminfo()), (6, pic)]), {"damaged": True},
          no_picture=True, **H)
    # Ogg: comment packet that never ends (all-255 lacing to the end of the file)
    first = ogg_page(7, 0, [30], vorbis_id(), 0, 0x02)
    body = b"\x03vorbis" + b"\xff" * (255 * 4 - 7)
    endless = first + ogg_page(7, 1, [255] * 4, body, -1, 0)
    for i in range(2, 40):
        endless += ogg_page(7, i, [255] * 4, b"\xff" * 1020, -1, 1)
    o.add("ogg-endless.ogg", endless, {"format": "Vorbis"}, **H)
    # Ogg: picture base64 with garbage and a wrong serial on the continuation page
    o.add("ogg-bad-b64.ogg", ogg_vorbis([("TITLE", "ok"), ("METADATA_BLOCK_PICTURE", "!!!!" * 50)]),
          {"title": "ok"}, no_picture=True, **H)
    good = ogg_vorbis([("TITLE", "serial"), ("ARTIST", "y" * 3000)], max_segments=4)
    bad = bytearray(good)
    second = bad.find(b"OggS", bad.find(b"OggS", 1) + 1)
    bad[second + 14:second + 18] = b"\xde\xad\xbe\xef"
    o.add("ogg-serial.ogg", bytes(bad), {"title": "serial", "damaged": True}, **H)
    # WAV: huge chunk sizes, LIST that claims more than the file
    w = wav_file([(b"INAM", b"wav")])
    w = w[:4] + struct.pack("<I", 0xFFFFFFFF) + w[8:]
    o.add("wav-riff-huge.wav", w, {"title": "wav"}, **H)
    w = (b"RIFF" + le(100) + b"WAVE" + b"LIST" + le(0xFFFFFFF0) + b"INFOINAM" + le(0xFFFFFFF0)
         + b"abc")
    o.add("wav-list-huge.wav", w, {"damaged": True}, **H)
    w = b"RIFF" + le(4 + 8 * 400) + b"WAVE" + (b"junk" + le(0)) * 400
    o.add("wav-chunks.wav", w, {"format": "WAV"}, **H)
    # MP3 with a Xing frame count of 0xFFFFFFFF
    x, _, _ = mp3_frames(3, xing_frames=0xFFFFFFFF)
    o.add("xing-huge.mp3", x, {"format": "MP3"}, **H)
    # Truncated versions of good files
    for name in ("id3v23-full.mp3", "itunes.m4a", "tagged.flac", "vorbis.ogg", "id3chunk.wav"):
        data = (o.root / name).read_bytes()
        for frac in (0.1, 0.5, 0.9):
            o.add(f"trunc-{int(frac * 100)}-{name}", data[:int(len(data) * frac)], {}, **H)


# ---------------------------------------------------------------------------------------------
# Cover images for mediad's thumbnailer


def gen_covers(root):
    root = Path(root)
    root.mkdir(parents=True, exist_ok=True)
    quad = ((255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0))
    half = tuple(c + (128,) for c in quad)
    entries = []

    def add(name, data, expect, colors=quad, bg=None):
        (root / name).write_bytes(data)
        entries.append({"file": name, "expect": expect, "bg": bg,
                        "quadrants": colors if expect == "ok" else None})

    add("quad.jpg", jpeg(quad_image((300, 300))), "ok")
    add("quad-small.jpg", jpeg(quad_image((24, 24))), "ok")
    add("quad-2000.jpg", jpeg(quad_image((2000, 2000), quad), quality=70), "ok")
    # A wide picture is centre-cropped: the outer quarters are cut off.
    wide = Image.new("RGB", (400, 200), (40, 40, 40))
    wide.paste(quad_image((200, 200)), (100, 0))
    add("wide.jpg", jpeg(wide), "ok")
    add("gray.jpg", jpeg(quad_image((96, 96), ((0,), (85,), (170,), (255,)), mode="L")), "ok",
        ((0, 0, 0), (85, 85, 85), (170, 170, 170), (255, 255, 255)))
    add("quad.png", png(quad_image((200, 200))), "ok")
    add("palette.png", png(quad_image((64, 64)).convert("P")), "ok")
    img = Image.new("RGBA", (64, 64))
    px = img.load()
    for y in range(64):
        for x in range(64):
            px[x, y] = half[(1 if x >= 32 else 0) + (2 if y >= 32 else 0)]
    # Half-transparent over a white background.
    add("alpha.png", png(img), "ok",
        tuple(tuple((c * 128 + 255 * 127 + 127) // 255 for c in q) for q in quad), 0xFFFFFF)
    add("progressive.jpg", jpeg(quad_image((64, 64)), progressive=True), "ok")
    add("huge.png", png(Image.new("RGB", (1024, 1024), (9, 9, 9))), "too_big")
    add("truncated.jpg", jpeg(quad_image((300, 300)))[:600], "decode")
    add("truncated.png", png(quad_image((200, 200)))[:300], "decode")
    add("garbage.jpg", b"\xff\xd8\xff" + bytes(range(256)) * 8, "decode")
    (root / "covers.json").write_text(json.dumps(entries, indent=1) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------------------------
# A synthetic card for mediad


def gen_library(root, n, card="/card"):
    root = Path(root)
    music = root / "card" / "Music"
    lists = root / "card" / "Playlists"
    music.mkdir(parents=True, exist_ok=True)
    lists.mkdir(parents=True, exist_ok=True)
    rng = random.Random(8989)
    audio, _, _ = mp3_frames(3)
    genres = ["Rock", "Pop", "Jazz", "Electronic", "Classical", "Folk", "Metal", "Ambient"]
    tracks = []
    per_album = 10
    n_albums = (n + per_album - 1) // per_album
    for a in range(n_albums):
        artist = f"Artist {a // 3:03d}" if a % 7 else f"Исполнитель {a // 3:03d}"
        album = f"Album {a:03d}"
        year = 1970 + a % 50
        genre = genres[a % len(genres)]
        folder = music / artist / album
        folder.mkdir(parents=True, exist_ok=True)
        color = ((a * 37) % 256, (a * 91) % 256, (a * 53) % 256)
        art = None
        if a % 4 == 0:
            art = jpeg(quad_image((120, 120), (color,) * 4), quality=80)
        elif a % 4 == 1:
            folder_art = jpeg(quad_image((120, 120), (color,) * 4), quality=80)
            (folder / "folder.jpg").write_bytes(folder_art)
        for t in range(per_album):
            i = a * per_album + t
            if i >= n:
                break
            title = f"Song {i:04d}" if i % 11 else f"Песня {i:04d}"
            frames = [text_frame(3, "TIT2", title, 1), text_frame(3, "TPE1", artist, 1),
                      text_frame(3, "TALB", album, 1),
                      text_frame(3, "TRCK", f"{t + 1}/{per_album}"),
                      text_frame(3, "TYER", str(year)), text_frame(3, "TCON", genre)]
            if art:
                frames.append(frame(3, "APIC", apic_body(3, "image/jpeg", 3, "", art)))
            name = f"{t + 1:02d} - {title}.mp3"
            (folder / name).write_bytes(id3v2(3, frames, pad=0) + audio)
            tracks.append({"path": f"/card/Music/{artist}/{album}/{name}", "title": title,
                           "artist": artist, "album": album, "track": t + 1, "year": year,
                           "genre": genre, "cover": art is not None or a % 4 == 1})
    # An untagged file and a non-audio file
    (music / "untagged.mp3").write_bytes(audio)
    (music / "notes.txt").write_text("not audio\n")
    tracks.append({"path": "/card/Music/untagged.mp3", "title": "untagged", "artist": "",
                   "album": "", "track": 0, "year": 0, "genre": "", "cover": False})
    # Playlists: relative and absolute paths, a missing entry, comments; M3U in cp1251 with
    # backslashes
    picks = rng.sample(tracks[:-1], min(12, len(tracks) - 1))
    lines = ["#EXTM3U"]
    for k, t in enumerate(picks):
        rel = "../" + t["path"][len("/card/"):]
        lines.append(f"#EXTINF:1,{t['artist']} - {t['title']}")
        lines.append(rel if k % 2 else card + t["path"][len("/card"):])
    lines.append("../Music/missing.mp3")
    lines.append("http://example.invalid/stream.mp3")
    (lists / "Mix.m3u8").write_text("\n".join(lines) + "\n", encoding="utf-8")
    ru = [t for t in tracks if t["artist"].startswith("Исп")][:3]
    m3u = "\r\n".join("..\\" + t["path"][len("/card/"):].replace("/", "\\") for t in ru) + "\r\n"
    (lists / "Old.m3u").write_bytes(m3u.encode("cp1251"))
    meta = {"tracks": tracks, "playlists": {
        "/card/Playlists/Mix.m3u8": [t["path"] for t in picks],
        "/card/Playlists/Old.m3u": [t["path"] for t in ru]}}
    (root / "library.json").write_text(json.dumps(meta, indent=1, ensure_ascii=False) + "\n",
                                       encoding="utf-8")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=["tags", "library", "covers"])
    ap.add_argument("out", type=Path)
    ap.add_argument("-n", type=int, default=200, help="tracks in the library (default 200)")
    ap.add_argument("--card", default="/card",
                    help="absolute path of OUTDIR/card as mediad will see it, for the playlists")
    args = ap.parse_args()
    if args.what == "tags":
        gen_tags(args.out)
    elif args.what == "covers":
        gen_covers(args.out)
    else:
        gen_library(args.out, args.n, args.card)
    return 0


if __name__ == "__main__":
    sys.exit(main())
