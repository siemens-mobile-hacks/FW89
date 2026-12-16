#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build private Siemens web-tools Flasher buffers or check a complete readback.

Python 3.9+ and the firmware kit only. No serial connection or direct flashing.
See tools/fw89img/README.md for the firmware and stock resource formats.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct

BASE = 0xa0000000
SIZE = 0x4000000
ENTRY = 0x80000
STOCK = 0xf80000
SLOT = 0x40000
HOOK = 0xfe00
HOOK_MAGIC = 0x534c0200
# Pin all safety-relevant boardgen fields, independent of paths and JSON
# whitespace. Updating the maps requires checking the range tests again.
FIELDS = ('board', 'image', 'hardware_id', 'flash', 'bootcore', 'dsp', 'audio', 'stock_ffs')
MAPS = {
    'e71': '5fcb14f0563434afb6efffd2d3d79f3ad89bd358a48d44bdea62278c97c658a2',
    'el71': '77c9be4e0e2630730bb208bc3cf36d646251d81465ac9af1994c665e0a645cd6',
    's75': 'f32ef41484e36050852447bdfee55aa9d151d921b544f41ba0e643ab88fd626d',
    's68': '13b8d0bd2d80891a3423275bc5d2eb40c2fcd10df7b721e6be9b223678708678',
}
REGION_ID = {'BCORE': 1, 'EELITE': 2, 'EEFULL': 3, 'fw': 16, 'stock': 17,
             'crashlog': 18, 'data': 19, 'spare': 20, 'apps': 21}
MIDI = '970e27689d1e70b62a21d001fcfc1fd3a45f4d87796e0bb7d42302a7edfc7532'
NTC = '35f5e64a3c8952a882040a7abca08eddd4715461f82bfae17d07b7954aaaa154'
SRT = '93800d6c9855a41e5e8bdf3c49275319e3ec59a9b5ffa71e6abdcc27201dd670'  # doc/hw/srt.md fact S2


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def check_map(board, m):
    require(isinstance(m, dict) and m.get('format') == 1 and board in MAPS, 'unsupported board or map')
    fields = {k: m.get(k) for k in FIELDS}
    require(sha(json.dumps(fields, sort_keys=True).encode()) == MAPS[board],
            f'unexpected {board} map or resource hashes, use the matching kit')


def check_base(board, base, m):
    require(len(base) == SIZE, 'expected a complete 64 MiB original stock backup')
    name, version, model = (0x870, 0x200, 0x210) if board == 's75' else (0xc70, 0x1200, 0x3e000)
    core = m['bootcore']
    tag = board.upper().encode().ljust(8, b'\0')
    require(base[name:name + 4] == core['name'].encode() and
            base[version:version + 4] == struct.pack('<H2s', core['version'], b'LS') and
            base[model:model + 8] == tag, 'bootcore, version or phone model mismatch')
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


def check_image(img, m):
    require(SLOT < len(img) <= STOCK - ENTRY, 'invalid firmware image size')
    require(img[:8] == struct.pack('<II', 0xe51ff004, BASE + ENTRY + 256) and
            img[56:69] == struct.pack('<I', BASE + ENTRY) + b'CJKT' + b'FW89\x01',
            'expected an installed FW89 image with the flash entry point')
    shared = m.get('image')
    hwid = 0 if shared else m['hardware_id']
    name = (shared or m['board']).encode()
    require(img[0x52:0x64] == struct.pack('<H8sII', hwid, name, len(img), BASE + STOCK),
            'image hardware ID, board, length or stock address mismatch')
    regions = bytearray()
    for r in m['flash']['region']:
        if shared and r['kind'] not in ('fw', 'stock', 'crashlog', 'apps'):
            continue
        kept = r['kind'] == 'kept'
        key = r['name'] if kept else r['kind']
        regions += struct.pack('<BBHII', REGION_ID[key], kept, 0, r['start'], r['size'])
    require(img[0x45:0x48] == struct.pack('<BH', len(regions) // 12, m['flash']['map_version'])
            and img[0x84:0x84 + len(regions)] == regions, 'image layout mismatch')
    digest = hashlib.sha256(img[:0x64] + bytes(32))
    digest.update(memoryview(img)[0x84:])
    require(img[0x64:0x84] == digest.digest(), 'firmware SHA-256 mismatch')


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
    require(len(data) >= index_end and (magic, version) == (b'F89S', 1) and count in (4, 5),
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
    if struct.unpack_from('<H', bank, 6)[0] == 5:
        roles.append((5, 42, [SRT]))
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
    try:
        blobs.append(srt_tones(base))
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


def install_order(ranges, image):
    """With the bootcore's service hook in the startup block (platform/power/bootsvc.c), the
    startup block and the body as one write: flashers write upwards, so the hook comes first and
    keyless loaders still connect after any interruption. Without the hook, as in a restore."""
    if image[HOOK:HOOK + 4] != struct.pack('<I', HOOK_MAGIC):
        return ranges
    startup = next(data for start, data in ranges if start == ENTRY)
    body = next(data for start, data in ranges if start == ENTRY + len(startup))
    rest = [r for r in ranges if r[0] not in (ENTRY, ENTRY + len(startup))]
    return [(ENTRY, startup + body)] + rest


def prepare(board, base, image, flashmap):
    """Return raw (offset, bytes) writes, with the startup block last."""
    check_map(board, flashmap)
    check_base(board, base, flashmap)
    check_image(image, flashmap)
    block = flashmap['flash']['block']
    padded = image.ljust((len(image) + block - 1) // block * block, b'\xff')
    require(ENTRY + len(padded) <= STOCK, 'firmware overlaps stock area')
    # A built-in index leaves the legacy stock area entirely untouched.
    ranges = [] if embedded(image, board, flashmap) else [(STOCK, stock_area(base, flashmap))]
    return ranges + [(ENTRY + block, padded[block:]), (ENTRY, padded[:block])]


def verify_readback(expected, actual, flashmap, after_boot=False):
    require(len(actual) == SIZE, 'readback must be a complete 64 MiB dump')
    # Even after boot, compare all bytes except the exact stock filesystem runs.
    skip = sorted((v['start'] - BASE, v['size']) for v in flashmap['stock_ffs']) if after_boot else []
    start = 0
    for stop, size in [*skip, (SIZE, 0)]:
        if expected[start:stop] != actual[start:stop]:
            mismatch = next(i for i in range(start, stop) if expected[i] != actual[i])
            raise ValueError(f'readback differs at raw offset 0x{mismatch:08X}, stop')
        start = stop + size


def write_new(path, data):
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as out:
        out.write(data)
    require(path.read_bytes() == data, f'output readback failed for {path.name}')


def emit(out, board, base, img, raw_map, ranges, installed):
    manifest = {
        'board': board,
        'firmware_commit': f'{struct.unpack_from("<I", img, 0x4c)[0]:08x}',
        'base_sha256': sha(base), 'image_sha256': sha(img), 'flashmap_sha256': sha(raw_map),
        'installed_sha256': sha(installed), 'restored_sha256': sha(base), 'buffers': [],
    }
    instructions = [
        f'FW89 {board.upper()} private Flasher buffers for this handset only',
        'Keep this folder and your original backup private. Use a charged battery.',
        'Before installation, compare a fresh complete stock read with Original below.',
        'Use Siemens web-tools Flasher. Choose install or restore, never mix the two.',
        'Open one file at a time in numerical order. Verify every field after Open File.',
        'From Address is the raw flash offset. Use From Offset is zero for every file.',
        'Read back and compare each range before continuing. Never boot between writes.',
        'Stop on any mismatch. Verify the complete readback before the first boot.',
        'Restore replaces only the OS and resource sectors. Filesystem changes remain.',
        'Use restore only with the original stock filesystem layout still intact.',
        'Full-image hashes below assume no intervening filesystem writes.',
        '', f"Original   {manifest['base_sha256']}", f"Installed  {manifest['installed_sha256']}",
        '', 'File | From Address | Size | Use From Offset',
    ]
    out.mkdir(mode=0o700)
    try:
        simulated = bytearray(base)
        for action, source, order in [('install', installed, install_order(ranges, img)),
                                      ('restore', base, ranges)]:
            (out / action).mkdir(mode=0o700)
            for i, (start, payload) in enumerate(order, 1):
                part = ('stock' if start == STOCK else 'body' if start != ENTRY else
                        'startup' if len(payload) <= SLOT else 'fw89')
                stop = start + len(payload)
                file = f'{action}/{i:02d}-{part}_From_{start >> 16:04X}.bin'
                data = source[start:stop]
                write_new(out / file, data)
                simulated[start:stop] = (out / file).read_bytes()
                manifest['buffers'].append(dict(file=file, from_address=start, size=len(data),
                                                use_from_offset=0, sha256=sha(data)))
                instructions.append(f'{file} | 0x{start:08X} | 0x{len(data):08X} | 0x00000000')
            require(simulated == source, f'{action} simulation failed')
        write_new(out / 'README.txt', ('\n'.join(instructions) + '\n').encode())
        write_new(out / 'manifest.json', (json.dumps(manifest, indent=2) + '\n').encode())
    except BaseException:
        shutil.rmtree(out)
        raise


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=MAPS, required=True)
    p.add_argument('--base', type=Path, required=True, help='original stock backup of this phone')
    p.add_argument('--image', type=Path, required=True, help='matching installed FW89 .img')
    p.add_argument('--flashmap', type=Path, help='board-specific gen/flashmap.json')
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument('--out', type=Path, help='new private directory')
    action.add_argument('--verify', type=Path, metavar='READBACK', help='check a full 64 MiB read')
    p.add_argument('--after-boot', action='store_true',
                   help='with --verify only, permit changes inside stock FFS volumes')
    a = p.parse_args()
    if a.after_boot and not a.verify:
        p.error('--after-boot requires --verify')
    try:
        map_path = a.flashmap or a.image.parent / 'gen' / 'flashmap.json'
        if not a.flashmap and not map_path.exists():
            map_path = a.image.parent / 'flashmap.json'
        raw_map = map_path.read_bytes()
        flashmap = json.loads(raw_map)
        base = a.base.read_bytes()
        image = a.image.read_bytes()
        ranges = prepare(a.board, base, image, flashmap)
        installed = bytearray(base)
        for start, payload in ranges:
            installed[start:start + len(payload)] = payload
        if a.verify:
            verify_readback(installed, a.verify.read_bytes(), flashmap, a.after_boot)
            scope = 'all bytes outside stock filesystems' if a.after_boot else 'all 64 MiB'
            print(f'PASS {a.board.upper()} readback matches {scope}')
        else:
            emit(a.out, a.board, base, image, raw_map, ranges, installed)
            print(f'Prepared {a.board.upper()} private buffers. Read {a.out / "README.txt"}')
    except (OSError, ValueError) as exc:
        p.error(str(exc))


if __name__ == '__main__':
    main()
