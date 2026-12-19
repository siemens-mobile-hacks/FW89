#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Optional maintainer tool. Normal builds use the frozen ru.forms file."""
from pathlib import Path
from os.path import commonprefix
import re
import pymorphy3

root = Path(__file__).parent
morph = pymorphy3.MorphAnalyzer()
words = (root / 'chat.txt').read_text().split() + (root / 'ru.txt').read_text().split()[:25000]
seen = set()
with (root / 'ru.forms').open('w', encoding='utf-8') as out:
    for word in dict.fromkeys(words):
        if not re.fullmatch('[а-яё]+', word):
            continue
        p = morph.parse(word)[0]
        if not p.is_known or p.normal_form in seen or p.tag.POS not in (
                'NOUN', 'ADJF', 'INFN', 'VERB'):
            continue
        seen.add(p.normal_form)
        groups = {}
        for form in p.lexeme:
            w = form.word
            if form.tag.POS in ('PRTF', 'PRTS') or not re.fullmatch('[а-яё]{2,24}', w):
                continue
            groups.setdefault(w[:4], {})[w] = None
        for group in groups.values():
            stem = commonprefix(list(group))
            print(stem, *(w[len(stem):] or '-' for w in group), file=out)
