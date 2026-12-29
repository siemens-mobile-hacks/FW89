# SPDX-License-Identifier: MIT
"""The stock's vibration patterns, read from the user's fullflash at build time (doc/hw/vibra.md,
"Stock patterns"). They are Siemens data: the generated header,
gen/fw89_vibra_patterns.h, stays in build/.

SGOLD2 stocks keep six .seff files on the Config volume; the SGOLD ones have iMelody tunes in the
firmware. Both become steps of (stock ticks of 60/13 ms, strength 0..100).

  vibra_patterns.py --check    report what each configured dump holds and how hard it drives
"""
import hashlib
import json
import os
import re
import struct
from pathlib import Path

HEADER = 'fw89_vibra_patterns.h'
HALF = 16  # the ELKA volumes program 16 bytes of every 32 (doc/storage.md)

# number: (name, bytes, SHA-256). The numbers are the stock's own (its VL_PATTERN values).
SEFF = {
    2: ('Standard', 28, 'f30a272d7e6c3946fd67a81bede13fdea92419cf792187b4491036d6c1a91961'),
    3: ('Chopper', 60, 'ebe9e9dcf522bbdced31369fdd0f4e8fca7c564bc0f14b06153933297ab26ed4'),
    4: ('Ufo', 52, '61677f9b31bd3380a4539684db2dda9e45f3dea15aa39d0e31d2f1559c8ca72f'),
    5: ('Shock', 36, '5e2f5c2e9e0902d91ca03f69593aa3deffce4d94ef7f29f68f1bb8e01fa4f65a'),
    6: ('Mosquito', 52, '3168f306c0373df95c35373eeb4899117ed673900f96af458cda0975eb91dfe8'),
    7: ('Train', 124, '753d332d589f151702ac06620f0cf2a0421568609f382f860335847927b24ed2'),
}
# The tunes the SGOLD stocks ring with, 41, 38 and 37 in their tone table. The numbers are FW89's
# (enum powerd_pattern).
TUNES = {
    10: ('tune 37', 103, '3c304f4ba3bd6b4ce1cb1db03fd352c70383937b3d70d6590529801c2ae4cde7'),
    9: ('tune 38', 118, 'fc8163af2a742202adf3a56fa4e28f24b00dcece8ec904bc5d1639ed257651f9'),
    8: ('tune 41', 97, '6e6050ac5fc6bd948bd61f1d9d8490dffd85c88b0f8ef0102b2045e033f66eeb'),
}
SEFF_GAP = 2  # ticks the stock needs to start a pattern again

# The stock's pitch of c..b, whatever the octave, and its strength for a pitch.
PITCH = {'c': 345, '#c': 365, 'd': 387, '#d': 410, 'e': 435, 'f': 460, '#f': 488, 'g': 517,
         '#g': 547, 'a': 580, '#a': 615, 'b': 651}
BPM = 120


def ticks(ms):
    return ms * 13 // 60


def candidates(data, magic, size):
    """SIZE bytes from every MAGIC: as they lie, and with the unprogrammed halves left out."""
    at = data.find(magic)
    while at >= 0:
        yield data[at:at + size]
        joined, pos = b'', at
        while len(joined) < size and pos < len(data):
            end = pos - pos % HALF + HALF
            joined += data[pos:end]
            pos = end + HALF
        yield joined[:size]
        at = data.find(magic, at + 1)


def find(data, table, magic):
    """{number: bytes} of the table's files in DATA."""
    found = {}
    for number, (_, size, digest) in table.items():
        for raw in candidates(data, magic, size):
            if hashlib.sha256(raw).hexdigest() == digest:
                found[number] = raw
                break
    return found


def seff_steps(raw):
    """[(ticks, strength)] of one pass: each level and how long it lasts. ValueError if broken."""
    if raw[:4] != b'SEFF':
        raise ValueError('no SEFF header')
    steps, level = [], 0
    for at in range(4, len(raw) - 7, 8):
        delay, _, kind, strength = struct.unpack_from('>IHBB', raw, at)
        if kind == 0xff:
            if not steps:
                raise ValueError('an empty pattern')
            break
        if kind > 0xf and kind != 0xfe or strength > 100 or delay > 60000:
            raise ValueError(f'bad record at {at}')
        if delay:
            steps.append((ticks(delay), level))
        if kind == 0xfe:
            level = strength
    else:
        raise ValueError('no end record')
    # The timer's first period is a tick longer; the motor is off while the pattern starts again.
    steps[0] = (steps[0][0] + 1, steps[0][1])
    return steps + [(SEFF_GAP, 0)]


NOTE = re.compile(r'\*[0-8]|([#&]?[a-g]|r)([0-5])')


def tune_steps(raw):
    """The same of an iMelody at 120 beats a minute, without modifiers or volumes."""
    text = raw.decode('ascii')
    beat = re.search(r'BEAT:(\d+)', text)
    if not beat or int(beat.group(1)) != BPM or 'STYLE:S1' not in text:
        raise ValueError('not a tune at 120 beats in style S1')
    body = re.search(r'MELODY:([^\r\n]*)', text).group(1)
    body = re.sub(r'^\((.*)@0\)$', r'\1', body)
    steps, at = [], 0
    while at < len(body):
        m = NOTE.match(body, at)
        if not m:
            raise ValueError(f'unknown note at {body[at:at + 4]!r}')
        at = m.end()
        if m.group(1):
            pitch = PITCH.get(m.group(1), 0)
            strength = max(0, min(100, (pitch * 100 - 34500) // 306)) if pitch else 0
            steps.append((ticks(2000 >> int(m.group(2))), strength))
    if not steps:
        raise ValueError('an empty tune')
    steps[-1] = (steps[-1][0] + 1, steps[-1][1])
    return steps


def read(data, sgold):
    """{number: steps} of the accepted patterns in a fullflash."""
    if sgold:
        return {n: tune_steps(raw) for n, raw in find(data, TUNES, b'BEGIN:IMELODY').items()}
    return {n: seff_steps(raw) for n, raw in find(data, SEFF, b'SEFF').items()}


def generate(phones, gen, log, sgold=False, fallback=False):
    """The patterns are the same on every phone, so any of the image's dumps may give each."""
    table = TUNES if sgold else SEFF
    found = {}
    for phone in phones:
        for var in ('FW89_AUDIO_', 'FW89_FULLFLASH_'):
            source = os.getenv(var + phone.upper())
            if source and len(found) < len(table):
                found = {**read(Path(source).read_bytes(), sgold), **found}
    if fallback and len(found) < len(table):
        from stock_resources import vendor
        defaults = json.loads(vendor('sgold-vibra.json' if sgold else 'vibra.json'))
        found = {int(n): steps for n, steps in defaults.items()} | found
    missing = [name for n, (name, _, _) in table.items() if n not in found]
    if missing:
        log(f'WARNING: vibration patterns not found in the fullflash of {", ".join(phones)}: '
            f'{", ".join(missing)}. The image leaves them out; a dump with the stock\'s '
            'untouched Config volume has them')
    lines = ['/* The stock\'s vibration patterns. Private data: do not commit. */']
    for n, steps in sorted(found.items()):
        body = ', '.join(f'{{{t}, {s}}}' for t, s in steps)
        lines.append(f'static const struct vibra_step pattern_{n}[] = {{{body}}};')
    lines.append('static const struct vibra_pattern vibra_patterns[] = {')
    lines += [f'\t{{{n}, {len(found[n])}, pattern_{n}}},' for n in sorted(found)]
    lines += ['\t{0, 0, 0},', '};', '']
    header, content = gen / HEADER, '\n'.join(lines)
    if not header.exists() or header.read_text() != content:
        header.write_text(content)


def load(steps):
    """(longest run, longest run at 100, on-share in %) of a repeated pattern, times in ms."""
    twice, run, best, full, best_full = steps * 2, 0, 0, 0, 0
    for t, s in twice:
        run = run + t if s >= 10 else 0
        full = full + t if s >= 95 else 0
        best, best_full = max(best, run), max(best_full, full)
    on = sum(t for t, s in steps if s >= 10)
    return best * 60 / 13, best_full * 60 / 13, 100 * on / sum(t for t, _ in steps)


def check():
    checked = 0
    for var in sorted(v for v in os.environ if v.startswith('FW89_FULLFLASH_')):
        data = Path(os.environ[var]).read_bytes()
        for sgold, table in ((False, SEFF), (True, TUNES)):
            for n, steps in sorted(read(data, sgold).items()):
                run, full, share = load(steps)
                print(f'{var[15:]}: {n} {table[n][0]}: longest run {run:.0f} ms, '
                      f'at full strength {full:.0f} ms, on {share:.0f} %')
                checked += 1
    if not checked:
        raise SystemExit('set FW89_FULLFLASH_<PHONE> to a stock image')


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--check', action='store_true', required=True)
    parser.parse_args()
    check()
