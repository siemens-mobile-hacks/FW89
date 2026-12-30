#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build a random-access, bit-packed dictionary for one Siemens keypad layout."""
from collections import Counter
from pathlib import Path
import re
import sys

ROOT = Path(__file__).parent
GROUPS = {
    'en': 'abc def ghi jkl mno pqrs tuv wxyz',
    'ru': 'абвг деёжз ийкл мно прс туфх цчшщъ ыьэюя',
}


class Bits:
    def __init__(self):
        self.data = bytearray()
        self.pos = 0

    def put(self, value, width):
        assert 0 <= value < 1 << width
        if self.pos % 8:
            self.data[-1] |= (value << (self.pos % 8)) & 255
            value >>= 8 - self.pos % 8
            left = width - (8 - self.pos % 8)
        else:
            left = width
        while left > 0:
            self.data.append(value & 255)
            left -= 8
            value >>= 8
        self.pos += width


def array(out, kind, name, values):
    print(f'static const {kind} {name}[] = {{', file=out)
    for i in range(0, len(values), 24):
        print(','.join(map(str, values[i:i + 24])) + ',', file=out)
    print('};', file=out)


def index(out, name, entries, groups, alphabet, forms=False):
    key = {c: i for i, group in enumerate(groups) for c in group}
    bins = [[] for _ in range(4681)]
    seen = set()
    # Stable frequency order, whole words before prefixes for the short codes.
    for word, paradigm in sorted(entries, key=lambda e: min(len(e[0]), 4)):
        assert 1 <= len(word) <= 24
        bucket = 0
        for i, c in enumerate(word[:4], 1):
            bucket = bucket * 8 + key[c] + 1
            if i < 4:
                if word[:i] in seen:
                    continue
                seen.add(word[:i])
            bins[bucket].append((word, paradigm, i))

    bits = Bits()
    offsets = []
    for group in bins:
        offsets.append(bits.pos)
        for word, paradigm, size in group:
            # The bucket already identifies the key. Only the letter's position
            # on that key is needed. Short codes need no suffix or paradigm.
            if size < 4:
                bits.put(int(len(word) == size), 1)
            else:
                # Most words fit in three length bits. Suffixes normally need five bits
                # per letter, even in Russian: я uses the rare ъ's code. Keep the width
                # constant within each word so a mismatch can skip the remaining bits.
                extra = len(word) - 4
                wide = 'ъ' in word[4:]
                if wide:
                    bits.put(7, 3)
                    bits.put(31, 5)
                    bits.put(extra, 5)
                else:
                    bits.put(min(extra, 7), 3)
                    if extra >= 7:
                        bits.put(extra, 5)
                if forms:
                    bits.put(min(paradigm, 15), 4)
                    if paradigm >= 15:
                        bits.put(paradigm, 10)
            for c in word[:size]:
                letters = groups[key[c]]
                bits.put(letters.index(c), (len(letters) - 1).bit_length())
            if size == 4:
                for c in word[4:]:
                    code = alphabet.index('ъ' if not wide and c == 'я' else c)
                    bits.put(code, 6 if wide else 5)
    offsets.append(bits.pos)
    array(out, 'uint32_t', name + '_base', offsets[::4])
    start = [at - offsets[i & ~3] for i, at in enumerate(offsets)]
    assert max(start) < 65536
    array(out, 'uint16_t', name + '_start', start)
    # The decoder reads up to three bytes for an unaligned ten-bit field.
    array(out, 'uint8_t', name + '_bits', bits.data + bytes(2))
    print(name, len(entries), 'entries,', len(bits.data), 'packed bytes')


def pairs(out, name, phrases, alphabet):
    """struct t9_pairs of {word: what may follow it}."""
    codes = {c: i for i, c in enumerate(alphabet + "'.,*")}
    capital = len(codes)
    width = capital.bit_length()

    def spell(word):
        out = []
        for c in word:
            if c not in codes:
                out.append(capital)
            out.append(codes[c.lower()])
        return tuple(out)

    words = sorted(set(phrases).union(*phrases.values()), key=spell)
    number = {w: i for i, w in enumerate(words)}
    uses = Counter(w for choices in phrases.values() for w in choices)
    common = sorted(uses, key=lambda w: (-uses[w], number[w]))[:64]
    rank = {w: i for i, w in enumerate(common)}
    assert len(words) < 4096 and len(common) == 64
    bits, start, last = Bits(), [], ()
    for i, word in enumerate(words):
        if i % 32 == 0:
            start.append(bits.pos)
            last = ()
        code = spell(word)
        assert 1 <= len(code) <= 24
        shared = 0
        while shared < min(15, len(last), len(code) - 1) and last[shared] == code[shared]:
            shared += 1
        bits.put(shared, 4)
        bits.put(len(code) - shared, 5)
        for c in code[shared:]:
            bits.put(c, width)
        last = code
        choices = phrases.get(word, [])
        bits.put(len(choices), 3)
        for w in choices:
            bits.put(int(w not in rank), 1)
            bits.put(*((rank[w], 6) if w in rank else (number[w], 12)))
    array(out, 'uint32_t', name + '_pair_start', start)
    array(out, 'uint16_t', name + '_common', [number[w] for w in common])
    array(out, 'uint8_t', name + '_pairs', bits.data + bytes(2))
    print(name, len(phrases), 'words with a next one,', len(words), 'in all,',
          len(bits.data) + 4 * len(start) + 2 * len(common), 'bytes')
    return len(words)


def build(out, lang):
    groups = GROUPS[lang].split()
    alphabet = ''.join(groups)
    name = 't9' + lang
    print('/* Generated by assets/t9/build.py */', file=out)
    src = (ROOT / (lang + '.txt')).read_text(encoding='utf-8').split()
    chat = (ROOT / 'chat.txt').read_text(encoding='utf-8').split()
    words = dict.fromkeys(w for w in chat + src if all(c in alphabet for c in w))
    index(out, name, [(w, None) for w in words], groups, alphabet)

    if lang == 'ru':
        rows = []
        for line in (ROOT / 'ru.forms').read_text(encoding='utf-8').splitlines():
            stem, *tails = line.split()
            assert tails and (len(stem) >= 4 or tails == ['-'])
            for tail in tails:
                assert re.fullmatch('[а-яё]{2,24}', stem + tail.strip('-'))
            rows.append((stem, tuple(tails)))
        # Assign the short codes by frequency without changing candidate order.
        counts = Counter(tails for _, tails in rows)
        ranks = {tails: i for i, (tails, _) in enumerate(counts.most_common())}
        assert len(ranks) <= 1024
        stems = [(stem, ranks[tails]) for stem, tails in rows]
        offsets, refs, pool = [], [], {}
        endings = bytearray()
        for tails in ranks:
            offsets.append(len(ranks) + 1 + len(refs))
            for tail in tails:
                if tail not in pool:
                    pool[tail] = len(endings)
                    letters = tail.strip('-')
                    endings.append(len(letters))
                    endings.extend(alphabet.index(c) for c in letters)
                refs.append(pool[tail])
        offsets.append(len(ranks) + 1 + len(refs))
        assert offsets[-1] < 65536 and len(endings) < 65536
        offsets.extend(refs)
        index(out, name + '_forms', stems, groups, alphabet, True)
        array(out, 'uint16_t', name + '_offsets', offsets)
        array(out, 'uint8_t', name + '_endings', endings)

    # Our own pairs first, filled up with the counted ones; the frequent words are found first.
    own = {}
    for line in (ROOT / 'next.txt').read_text(encoding='utf-8').splitlines():
        prev, *choices = line.split()
        if prev[0] in alphabet:
            own[prev] = choices
    phrases = {}
    for line in (ROOT / (lang + '.pairs')).read_text(encoding='utf-8').splitlines():
        prev, *choices = line.split()
        phrases[prev] = list(dict.fromkeys(own.pop(prev, []) + choices))[:5]
    phrases.update(own)
    assert set('.,*') <= set(phrases)
    total = pairs(out, name, phrases, alphabet)
    print(f'const struct t9_dictionary {name}_v3 = {{', file=out)
    print(f'    .words = {{{name}_base, {name}_start, {name}_bits}},', file=out)
    print(f'    .pairs = {{{name}_pair_start, {name}_common, {name}_pairs, {total}}},', file=out)
    if lang == 'ru':
        print('    .forms = {t9ru_forms_base, t9ru_forms_start, t9ru_forms_bits}, .offsets = t9ru_offsets,'
              ' .endings = t9ru_endings,', file=out)
    print('    .alphabet = {' + ','.join(str(ord(c)) for c in alphabet) + '},', file=out)
    print('    .digits = "' + ''.join(str(i) * len(g) for i, g in enumerate(groups, 2)) +
          '",', file=out)
    print('    .base = {' + ','.join(str(alphabet.index(g[0])) for g in groups) + '},', file=out)
    print('    .width = {' + ','.join(str((len(g) - 1).bit_length()) for g in groups) + '},', file=out)
    print('};', file=out)


if __name__ == '__main__':
    with Path(sys.argv[2]).open('w', encoding='utf-8') as output:
        build(output, sys.argv[1])
