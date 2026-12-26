#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Counts which words follow which in Tatoeba's sentences and writes en.pairs and ru.pairs
(PROVENANCE): "word next next...", the most frequent words first, the likeliest next word first.
The entries ".", "," and "*" are what starts a sentence, what follows a comma, and what follows
any word.

  assets/t9/pairs.py en eng_sentences.tsv.bz2
"""
from collections import Counter, defaultdict
from pathlib import Path
import bz2
import re
import sys

ROOT = Path(__file__).parent
LETTERS = {'en': 'a-z', 'ru': 'а-яё'}
LETTER_BYTES = {'en': 1, 'ru': 2}
BUDGET = {'en': 64 << 10, 'ru': 112 << 10}  # bytes of the packed list
CHOICES = 5
RARE = 4  # a next word seen fewer times than this says nothing
CAPITAL = re.compile(r"i('.*)?")  # English writes these with a capital anywhere
# Common in the corpus, unwanted as a suggestion.
UNWANTED = set('fuck fucking shit ass bitch hell damn sex kill killed die died dead '
               'убил убить убили умер умерла умереть дерьмо сука хрен чёрт секс'.split())


def main(lang, corpus):
    word = re.compile(rf"[{LETTERS[lang]}]+(?:'[{LETTERS[lang]}]+)?", re.I)
    pairs, heads, starts, commas, words = (defaultdict(Counter), Counter(), Counter(), Counter(),
                                           Counter())
    inside, capital = Counter(), Counter()
    with bz2.open(corpus, 'rt', encoding='utf-8') as f:
        for line in f:
            text = line.rstrip('\n').split('\t')[2].replace('’', "'")
            before, end = None, 0
            for m in word.finditer(text):
                w, gap = m[0].lower(), text[end:m.start()]
                end = m.end()
                if len(w) > 24:
                    before = None
                    continue
                if before is None:
                    if not gap.strip():
                        starts[w] += 1
                else:
                    inside[w] += 1
                    capital[w] += m[0][0].isupper()
                    if gap == ' ':
                        pairs[before][w] += 1
                        words[w] += 1
                    elif gap == ', ':
                        commas[w] += 1
                    elif re.fullmatch(r'[.!?…]+ ', gap):
                        starts[w] += 1
                        inside[w] -= 1
                        capital[w] -= m[0][0].isupper()
                before = w

    known = set((ROOT / f'{lang}.txt').read_text(encoding='utf-8').split())
    known |= set((ROOT / 'chat.txt').read_text(encoding='utf-8').split())

    def wanted(w):
        name = lang != 'en' or not CAPITAL.fullmatch(w)
        return (w not in UNWANTED and not (name and capital[w] * 2 > inside[w]) and
                (w in known or "'" in w))

    def best(counts):
        chosen = [w for w, n in counts.most_common(CHOICES * 8) if n >= RARE and wanted(w)]
        return [w[0].upper() + w[1:] if lang == 'en' and CAPITAL.fullmatch(w) else w
                for w in chosen[:CHOICES]]

    for w, follow in pairs.items():
        heads[w] = follow.total()
    lines = [['.', *best(starts)], [',', *best(commas)], ['*', *best(words)]]
    # The tool that packs them puts these before ours: their room counts too.
    size = sum(len(line.encode()) + 2 for line in
               (ROOT / 'next.txt').read_text(encoding='utf-8').splitlines()
               if re.match(f'[{LETTERS[lang]}]', line))
    covered = 0
    for w, n in heads.most_common():
        follow = best(pairs[w])
        if not follow or not wanted(w):
            continue
        entry = [w, *follow]
        size += sum(len(x) * LETTER_BYTES[lang] + 1 for x in entry) + 1
        if size > BUDGET[lang]:
            break
        covered += n
        lines.append(entry)
    (ROOT / f'{lang}.pairs').write_text(''.join(' '.join(x) + '\n' for x in lines),
                                        encoding='utf-8')
    old = {line.split()[0] for line in (ROOT / 'next.txt').read_text(encoding='utf-8').splitlines()}
    print(f'{lang}: {len(lines) - 3} words with a next one; they are '
          f'{100 * covered / heads.total():.1f} % of the words that another follows '
          f'(next.txt alone: {100 * sum(heads[w] for w in old) / heads.total():.1f} %); '
          f'{len(known)} words in the dictionary')


if __name__ == '__main__':
    main(*sys.argv[1:])
