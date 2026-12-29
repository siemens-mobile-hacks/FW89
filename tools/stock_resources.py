# SPDX-License-Identifier: MIT
"""Validate SGOLD2 firmware, board maps and embedded stock resources."""
import hashlib
import json
import re
import struct
from pathlib import Path

VENDOR = Path(__file__).resolve().parents[1] / 'third_party/stock-resources'
BASE = 0xa0000000
SIZE = 0x4000000
ENTRY = 0x80000
SLOT = 0x40000
HEADER_VERSION = 2
# Pin all safety-relevant boardgen fields, independent of paths and JSON
# whitespace. Updating the maps requires checking the resource tests again. flash.image_into_apps
# is left out: debug builds set it on every board (D114), and check_image checks the placement.
FIELDS = ('board', 'image', 'hardware_id', 'flash', 'bootcore', 'dsp', 'audio', 'stock_ffs')
MAPS = {
    'e71': '1d8d504be9caa43e1e372d4210bde30187954ddd4f4f976197ad0aab06bb0a46',
    'el71': '7cc89947d9db04049407bfb19193781e0d01cc3617cf098996f9cb30a2b22f5e',
    's75': '78a0f2f0c764badce077ccf198873631251fe5e6c06d107001fbadde036ec438',
    's68': '6951ae73f88f67f79badcb104ef7400f433600d812bf6089e0979b3200d89760',
    'c81': '00c2313a875705cddf0275643fc737a77c956ba82d054b5663a08dc5a07d2096',
}
REGION_ID = {'BCORE': 1, 'EELITE': 2, 'EEFULL': 3, 'fw': 16, 'data': 19, 'spare': 20, 'apps': 21}
MIDI = '970e27689d1e70b62a21d001fcfc1fd3a45f4d87796e0bb7d42302a7edfc7532'
NTC = '35f5e64a3c8952a882040a7abca08eddd4715461f82bfae17d07b7954aaaa154'
SRT = '93800d6c9855a41e5e8bdf3c49275319e3ec59a9b5ffa71e6abdcc27201dd670'  # doc/hw/srt.md fact S2
DRUM_PANS = '438e2060fb072db9dc3b3c69fed7b4cec91415b3ed78f0b7f735630ca0000a51'  # doc/hw/dsp-midi.md fact 11


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def vendor(name):
    manifest = VENDOR / 'sha256.json'
    if not manifest.is_file():
        raise ValueError('missing FW89-stock-resources submodule. Run scripts/worktree-setup.sh')
    digest = json.loads(manifest.read_bytes()).get(name)
    data = (VENDOR / name).read_bytes()
    require(sha(data) == digest, f'invalid vendor resource: {name}')
    return data


# The shared image each phone's installed map names (boards/images.toml); a RAM payload's map,
# built per phone, names none and is otherwise the same.
IMAGE = {'e71': '240x320', 'el71': '240x320', 's75': '132x176', 's68': '132x176', 'c81': '132x176'}


def check_map(board, m):
    require(isinstance(m, dict) and m.get('format') == 1 and board in MAPS, 'unsupported board or map')
    fields = {k: m.get(k) for k in FIELDS}
    if fields['image'] is None:
        fields['image'] = IMAGE[board]
    if isinstance(fields['flash'], dict):
        fields['flash'] = {k: v for k, v in fields['flash'].items() if k != 'image_into_apps'}
    require(sha(json.dumps(fields, sort_keys=True).encode()) == MAPS[board],
            f'unexpected {board} map or resource hashes')


def bootcore_model(base, at):
    tag = base[at:at + 8].split(b'\0')[0]
    return tag.decode() if re.fullmatch(rb'[A-Z][A-Z0-9]{1,7}', tag) else None


def check_base(board, base, m):
    require(len(base) == SIZE, 'expected a complete 64 MiB original stock backup')
    name, version, model = (0x870, 0x200, 0x210) if board == 's75' else (0xc70, 0x1200, 0x3e000)
    core = m['bootcore']
    tag = board.upper().encode().ljust(8, b'\0')
    # fw89img's checkBase rule: some E71s have no bootcore model tag (doc/hw/board-e71.md fact 4),
    # so a missing tag defers to the stock model record, which must name the board below.
    require(base[name:name + 4] == core['name'].encode() and
            base[version:version + 4] == struct.pack('<H2s', core['version'], b'LS') and
            bootcore_model(base, model) in (None, board.upper()),
            'bootcore, version or phone model mismatch')
    ptr = BASE + (ENTRY if board == 's75' else 0x90000)
    vendor = b'BENQ-SIEMENS\0' if board == 'e71' else b'SIEMENS\0'
    require(base[ENTRY + 56:ENTRY + 64] == struct.pack('<I4s', ptr, b'CJKT') and
            base[ENTRY + 64:ENTRY + 68] != b'FW89' and
            base[0x8fc70:0x8fc78] == tag and base[0x8fc80:0x8fc80 + len(vendor)] == vendor,
            'expected original matching stock firmware')
    for region in m['flash']['region']:
        if region['kind'] == 'kept':
            start, size = region['start'] - BASE, region['size']
            data = base[start:start + size]
            require(data.count(255) != size and data.count(0) != size,
                    'blank protected region ' + region['name'])


def image_room(m):
    """The most bytes an image may have: the fw region, and with image_into_apps the apps region
    after it (fw89img's imageRoom)."""
    regions = m['flash']['region']
    fw = next(r for r in regions if r['kind'] == 'fw')
    after = [r['size'] for r in regions if r['kind'] == 'apps' and r['start'] == fw['start'] + fw['size']]
    return fw['size'] + (after[0] if after and m['flash'].get('image_into_apps') else 0)


def check_image(img, m):
    require(SLOT < len(img) <= image_room(m), 'invalid firmware image size')
    require(img[:8] == struct.pack('<II', 0xe51ff004, BASE + ENTRY + 0x110) and
            img[56:69] == struct.pack('<I', BASE + ENTRY) + b'CJKT' + b'FW89' + bytes([HEADER_VERSION]),
            'expected an installed FW89 image (header version 2, flash map 5) with the flash entry point')
    shared = m.get('image')
    hwid = 0 if shared else m['hardware_id']
    name = (shared or m['board']).encode()
    require(img[0x52:0x64] == struct.pack('<H8sII', hwid, name, len(img), 0xFFFFFFFF),
            'image hardware ID, board or length mismatch')
    regions = bytearray()
    for r in sorted(m['flash']['region'], key=lambda r: r['start']):
        if r['kind'] not in ('fw', 'apps'):
            continue
        kept = r['kind'] == 'kept'
        key = r['name'] if kept else r['kind']
        regions += struct.pack('<BBHII', REGION_ID[key], kept, 0, r['start'], r['size'])
    require(img[0x45:0x48] == struct.pack('<BH', len(regions) // 12, m['flash']['map_version'])
            and img[0x84:0x84 + len(regions)] == regions, 'image layout mismatch')
    digest = hashlib.sha256(img[:0x64] + bytes(32))
    digest.update(memoryview(img)[0x84:])
    require(img[0x64:0x84] == digest.digest(), 'firmware SHA-256 mismatch')


def install_bytes(img, m):
    """Check the firmware header before rounding up to one whole erase block."""
    check_image(img, m)
    return img + b'\xff' * (-len(img) % m['flash']['block'])


def candidates(data, signature, hint=None, delta=0):
    if hint is not None:
        yield hint
    pos = delta
    while True:
        pos = data.find(signature, pos)
        if pos < 0:
            break
        if pos % 2 == 0 and pos - delta != hint:
            yield pos - delta
        pos += 1


def dsp_stream(base, dsp):
    hint = dsp['stream'] - BASE
    for start in candidates(base, bytes(4), hint):
        if start + 6 > len(base):
            continue
        if start != hint and not 0 < struct.unpack_from('<H', base, start + 4)[0] <= 0x1000:
            continue
        at = start
        for _ in range(256):
            if at + 4 > len(base):
                break
            kind, dest = struct.unpack_from('<HH', base, at)
            if kind == 2:
                stream = base[start:at + 4]
                if sha(stream) in dsp['stream_sha256']:
                    return b'dsp-stream', 1, dsp['mask'], start, stream
                break
            if kind not in (0, 1) or at + 6 > len(base):
                break
            words = struct.unpack_from('<H', base, at + 4)[0]
            if words > 0x1000 or words + dest > 0x10000:
                break
            at += 6 + words * 2
    raise ValueError('no supported DSP stream in backup')


def audio_script(base, audio):
    for at in candidates(base, struct.pack('<4H', 2, 22, 1, 4), audio['script'] - BASE, 42):
        for words, digest in zip(audio['script_words'], audio['script_sha256']):
            script = base[at:at + 2 * words]
            if sha(script) == digest:
                version = struct.unpack_from('<H', script)[0]
                return b'audio-script', 4, version, at, script
    raise ValueError('no supported audio routing script in backup')


def temperature_table(base):
    # All firmware versions accepted here have the same hashed 110-point table.
    for at in candidates(base, struct.pack('<H', 3751)):
        table = base[at:at + 220]
        if sha(table) == NTC:
            return b'ntc-table', 3, 110, at, table
    raise ValueError('no supported temperature table in backup')


def marker(board):
    return ('FW89-RES1-' + board).encode().ljust(16, b'\0')


def index_size(data):
    require(len(data) >= 12, 'truncated built-in resource index')
    magic, version, count, index_end = struct.unpack_from('<4sHHI', data)
    require(len(data) >= index_end and (magic, version) == (b'F89S', 1) and count in (4, 5, 6),
            'unexpected built-in resource index')
    end = index_end
    for i in range(count):
        start, size = struct.unpack_from('<II', data, 16 + i * 64 + 20)
        require(start == (end + 255) & ~255 and size >= 2, 'invalid built-in resource bounds')
        end = start + size
        require(end <= len(data), 'truncated built-in resources')
    return end


def embedded(img, board, m):
    tag = marker(board)
    at = img.find(tag)
    if at < 0:
        return False
    require(img.find(tag, at + 1) == -1, 'duplicate built-in resource index')
    bank = img[at + 16:at + 16 + SLOT]
    index_size(bank)
    roles = [(1, m['dsp']['mask'], m['dsp']['stream_sha256']), (3, 110, [NTC]),
             (4, None, m['audio']['script_sha256']), (2, 0x112d, [MIDI])]
    extra = {5: (5, 42, [SRT]), 6: (6, 35, [DRUM_PANS])}
    for i in range(4, struct.unpack_from('<H', bank, 6)[0]):
        kind = struct.unpack_from('<H', bank, 16 + i * 64 + 16)[0]
        require(kind in extra, 'unexpected built-in resource type or parameter')
        roles.append(extra.pop(kind))
    for i, (kind, param, accepted) in enumerate(roles):
        entry = 16 + i * 64
        actual, extra, start, size = struct.unpack_from('<HHII', bank, entry + 16)
        if param is None:
            param = struct.unpack_from('<H', bank, start)[0]
        require((actual, extra) == (kind, param), 'unexpected built-in resource type or parameter')
        digest = hashlib.sha256(bank[start:start + size]).digest()
        require(digest == bank[entry + 32:entry + 64] and digest.hex() in accepted,
                'invalid built-in resource hash')
    return True


def srt_tones(base):
    # doc/hw/srt.md fact S2: the stock's 42 SRT tones, the same bytes in every EL71, E71 and S75
    # firmware checked; found by shape and hash.
    for pos in candidates(base, b'SRTF'):
        table = base[pos:pos + 1272]
        if sha(table) == SRT:
            return b'srt-tones', 5, 42, pos, table
    raise ValueError('no accepted SRT tone table in backup')


def drum_pans(base):
    # doc/hw/dsp-midi.md fact 11: the pans of the drum keys 35-81, the same bytes in every EL71,
    # E71, S75 and S68 firmware checked; key 35's and the next three are the centre.
    for pos in candidates(base, b'\x40' * 4):
        table = base[pos:pos + 47]
        if sha(table) == DRUM_PANS:
            return b'drum-pans', 6, 35, pos, table
    raise ValueError('no accepted drum pan table in backup')


def stock_area(base, m, midi=False):
    blobs = [dsp_stream(base, m['dsp']), temperature_table(base), audio_script(base, m['audio'])]
    if midi:
        # doc/hw/dsp-midi.md, stock instrument and wave tables.
        for pos in candidates(base, bytes.fromhex('000907090e091509')):
            bank = base[pos:pos + (0x112d + 0x155d) * 2]
            if sha(bank) == MIDI:
                blobs.append((b'midi-bank', 2, 0x112d, pos, bank))
                break
        else:
            raise ValueError('no accepted MIDI bank in backup')
    for find in (srt_tones, drum_pans) if midi else (srt_tones,):
        try:
            blobs.append(find(base))
        except ValueError:
            pass
    area = bytearray(b'\xff' * SLOT)
    index_end = 16 + 64 * len(blobs)
    struct.pack_into('<4sHHI', area, 0, b'F89S', 1, len(blobs), index_end)
    offset = (index_end + 255) & ~255
    for i, (name, kind, param, source, data) in enumerate(blobs):
        require(offset + len(data) <= SLOT, 'stock resources exceed reserved space')
        struct.pack_into('<16sHHIII32s', area, 16 + 64 * i, name, kind, param, offset,
                         len(data), BASE + source, hashlib.sha256(data).digest())
        area[offset:offset + len(data)] = data
        offset = (offset + len(data) + 255) & ~255
    return bytes(area)
