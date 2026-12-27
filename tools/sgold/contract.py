# SPDX-License-Identifier: MIT
"""What the SGOLD phones' Start piece and the firmware's body agree on (doc/sgold-start.md).

The Start (os/start/start.S) is the sector at 0x80000, the same in every build and written once per
phone. The body at 0x840000 begins with an FW89 image header (tools/fw89img/README.md) and carries
everything that changes with a build. seal() makes a linked body one the Start jumps to."""
import hashlib
import struct

START, BODY, SECTOR = 0x80000, 0x840000, 0x20000  # flash offsets
BASE = 0xA0000000

# The Start this tree makes. Every phone needs a new one by cable or .upd89 when it changes, so that is
# a decision: raise NUMBER in os/start/start.S and here, and then enter the hash.
START_NUMBER = 1
START_SHA256 = 'f74a91eec64f6c321931a40720d9dd3cbe0555d086980dbf4b6b9ff5575ae7d0'
# The number a body asks for at least; raise it only with something the body can't do without.
NEEDS_START = 1
BODY_FORMAT = 1  # of the header and the sum below; a Start takes only the one it was made for

ENTRY, MAGIC, SIZE, HASH, CONTRACT, CHECK = 0x04, 0x40, 0x5C, 0x64, 0xE0, 0xFC
HEADER_BYTES = 0x100
TAIL = 16  # the body's last bytes: the start of its hash, written last by every flasher
SAMPLE = 32
START_TAG, BODY_TAG = b'STRT', b'BODY'


def image(piece, body):
    """The flat image the tools and the emulator take: from START to the body's end, erased between."""
    return piece + b'\xff' * (BODY - START - len(piece)) + body


def start_number(piece):
    """The number of a Start piece, or None if PIECE is something else."""
    if piece[0x3C:0x44] != b'CJKTFW89' or piece[CONTRACT:CONTRACT + 4] != START_TAG:
        return None
    return struct.unpack_from('<H', piece, CONTRACT + 4)[0]


def check_start(piece):
    """ValueError unless PIECE is byte for byte the one Start this tree makes."""
    digest = hashlib.sha256(piece).hexdigest()
    if len(piece) != SECTOR or digest != START_SHA256:
        raise ValueError(f'the Start piece is not Start {START_NUMBER} (SHA-256 {digest}, expected '
                         f'{START_SHA256}). Every phone would need the new one: if that is meant, '
                         'raise its number (doc/sgold-start.md, "Changing the Start")')


def check_sum(body):
    """What the Start computes: over the header without the sum itself, then over the last SAMPLE
    bytes of every sector and of the body."""
    words = list(struct.unpack_from(f'<{CHECK // 4}I', body))
    at = 0
    while at < len(body):
        at = min(at + SECTOR, len(body))
        words += struct.unpack_from(f'<{SAMPLE // 4}I', body, at - SAMPLE)
    total = 0
    for word in words:
        total = (word + (total << 1 | total >> 31)) & 0xFFFFFFFF
    return total


def digest(body):
    """The hash in the header: its own field, the sum and the tail count as zeros."""
    data = bytearray(body)
    data[HASH:HASH + 32] = bytes(32)
    data[CHECK:CHECK + 4] = bytes(4)
    data[-TAIL:] = bytes(TAIL)
    return hashlib.sha256(data).digest()


def seal(linked, needs_start=NEEDS_START):
    """The body from LINKED, an image fw89img made for 0x840000: the tail behind it, and the size,
    contract, hash and sum in its header."""
    body = bytearray(linked) + bytes(-len(linked) % 4 + TAIL)
    struct.pack_into('<I', body, SIZE, len(body))
    struct.pack_into('<4sHH', body, CONTRACT, BODY_TAG, BODY_FORMAT, needs_start)
    body[HASH:HASH + 32] = digest(body)
    body[-TAIL:] = body[HASH:HASH + TAIL]
    struct.pack_into('<I', body, CHECK, check_sum(body))
    return bytes(body)


def check_body(body):
    """ValueError unless the Start would jump into BODY and every byte of it is as it was built."""
    if len(body) < HEADER_BYTES or body[MAGIC:MAGIC + 4] != b'FW89' or body[CONTRACT:CONTRACT + 4] != BODY_TAG:
        raise ValueError('no FW89 firmware body for the SGOLD phones')
    size, (form, needs) = struct.unpack_from('<I', body, SIZE)[0], struct.unpack_from('<HH', body, CONTRACT + 4)
    entry = struct.unpack_from('<I', body, ENTRY)[0] - BASE - BODY
    if form != BODY_FORMAT or needs > START_NUMBER:
        raise ValueError(f'the body needs Start {needs}, format {form}; this tree has Start {START_NUMBER}')
    if size != len(body) or size % 4 or not HEADER_BYTES <= entry < size or entry % 4:
        raise ValueError('unexpected header in the firmware body')
    if (body[HASH:HASH + 32] != digest(body) or body[-TAIL:] != body[HASH:HASH + TAIL]
            or struct.unpack_from('<I', body, CHECK)[0] != check_sum(body)):
        raise ValueError('firmware body SHA-256 mismatch')
