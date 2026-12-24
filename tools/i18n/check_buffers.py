#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks that translated texts fit the fixed buffers the code formats them into.

  tools/i18n/check_buffers.py [--strings DIR] [FILE.c ...]

Follows the texts of every language through the C sources of ui/, apps/, sdk/src/ and services/ (or
the files given): snprintf() and the helpers that take a buffer and its size, with a key or a text
that a function got as a parameter looked up at its calls. A number counts as NUMBER bytes, a name
or a placeholder whose value isn't in the source as VALUE. Keys and sizes known only when the phone
runs are not checked; in ui/, UI_STR_LONGEST (ui_strings.h) sizes a buffer for any text.
"""

import argparse
import re
import sys
from collections import defaultdict
from pathlib import Path

from gen_strings import ROOT, base_key, load, longest

NUMBER, VALUE = 3, 6
TR = {'ui_tr', 'fw89_tr', 'tr'}
TRN = {'ui_trn', 'fw89_trn'}
STR = r'"((?:[^"\\]|\\.)*)"'
FUNC = re.compile(r'^(?!static_assert|_Static_assert)[A-Za-z_][^;{}#=]*?\b(\w+)\(([^;{}]*)\)\s*\{', re.M)
CALL = re.compile(r'\b([A-Za-z_]\w*)\s*\(')
CONV = re.compile(r'%(?:%|[-+ 0#]*(?:\d+|\*)?(?:\.(\*|\d+))?(?:hh|h|ll|l|z|j|t)?[a-zA-Z])')


def strip(text):
    """Comments blanked out; strings and the line numbers stay."""
    def blank(m):
        s = m[0]
        return s if s[0] in '"\'' else re.sub(r'[^\n]', ' ', s)
    return re.sub(r'"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'|/\*.*?\*/|//[^\n]*', blank, text, flags=re.S)


def arguments(text, start):
    """The arguments after the "(" before start, or None."""
    out, depth, at, i = [], 0, start, start
    while i < len(text):
        c = text[i]
        if c in '"\'':
            i += 1
            while i < len(text) and text[i] != c:
                i += 2 if text[i] == '\\' else 1
        elif c in '([{':
            depth += 1
        elif c in ')]}':
            if not depth:
                return [*out, text[at:i].strip()]
            depth -= 1
        elif c == ',' and not depth:
            out.append(text[at:i].strip())
            at = i + 1
        i += 1
    return None


def calls(text):
    for m in CALL.finditer(text):
        args = arguments(text, m.end())
        if args is not None:
            yield m[1], args, m.start()


def c_bytes(literal):
    return len(re.sub(r'\\(?:[0-7]{1,3}|x[0-9a-fA-F]+|.)', 'x', literal).encode())


class Function:
    def __init__(self, path, name, params, body, line):
        self.path, self.name, self.body, self.line = path, name, body, line
        names = (re.search(r'(\w+)\s*(?:\[[^]]*\])*$', p.strip()) for p in params.split(','))
        self.params = [m[1] if m else '' for m in names]
        self.calls = list(calls(body))


class Check:
    def __init__(self, strings, files, sources):
        self.values = defaultdict(list)
        for f in strings.glob('*.toml'):
            for key, value in load(f)[1].items():
                self.values[key].append(value)
                if base_key(key) != key:
                    self.values[base_key(key)].append(value)
        self.longest = longest(strings)
        self.functions, self.texts, self.sites = [], {}, defaultdict(list)
        self.outside, self.numbers = {}, {} # a file without its functions' bodies; macros' values
        self.named = defaultdict(list)
        self.errors = []
        for path in sources:
            text = self.texts[path] = strip(path.read_text(errors='replace'))
            outside, last = [], 0
            for m in FUNC.finditer(text):
                end = text.find('\n}', m.end())
                outside.append(text[last:m.end()])
                last = end
                f = Function(path, m[1], m[2], text[m.end():end], text.count('\n', 0, m.end()) + 1)
                self.functions.append(f)
                self.named[f.name].append(f)
            self.outside[path] = ''.join(outside) + text[last:]
        for f in self.functions:
            for name, args, _ in f.calls:
                self.sites[name].append((f, args))
        self.files = files

    def number(self, expression, path):
        e = expression.replace('UI_STR_LONGEST', str(self.longest))
        for _ in range(4):
            m = re.search(r'[A-Za-z_]\w*', e)
            if not m:
                break
            value = self.macro(m[0], path)
            if not value:
                return None
            e = e.replace(m[0], f'({value})')
        return eval(e, {'__builtins__': {}}) if re.fullmatch(r'[\d\s+*()/-]+', e) else None

    def macro(self, name, path):
        if (name, path) not in self.numbers:
            define = re.compile(rf'^[ \t]*#define[ \t]+{name}[ \t]+([^\n]+)', re.M)
            found = (define.search(t) for t in (self.texts[path], *self.texts.values()))
            self.numbers[name, path] = next((m[1].strip() for m in found if m), None)
        return self.numbers[name, path]

    def size(self, f, name):
        """The bytes of the char array "name" that f sees, or None."""
        last = re.sub(r'\[[^]]*\]$', '', name)
        member = re.search(r'(?:->|\.)(\w+)$', last)
        word = member[1] if member else last
        if not re.fullmatch(r'\w+', word):
            return None
        array = re.compile(rf'\bchar\b[^;(){{}}]*?\b{word}((?:\[[^]]+\])+)')
        for text in ([] if member else [f.body]) + [self.outside[f.path]]:
            found = [self.number(m[1][1:-1].split('][')[-1], f.path) for m in array.finditer(text)]
            if found:
                return None if None in found else min(found)
        return None

    def given(self, f, param, bound):
        """What the parameter can be: (function, expression, its bound parameters)."""
        if bound is not None:
            return [bound[param]] if param in bound else []
        i = f.params.index(param)
        return [(g, args[i], None) for g, args in self.sites[f.name]
                if (g.path == f.path or len(self.named[f.name]) == 1) and i < len(args)]

    def key_bytes(self, f, e, bound, depth=0):
        """The longest text of the keys that e can be, its placeholders filled in."""
        out = [0]
        for key in re.findall(STR, e):
            for v in self.values.get(key, []):
                holes = re.findall(r'\{\w+\}', v)
                out.append(len(v.encode()) + sum(VALUE - len(h) for h in holes))
        words = re.findall(r'\w+', re.sub(STR, '', e))
        for param in f.params if depth < 4 else ():
            if param in words:
                out += [self.key_bytes(g, a, b, depth + 1) for g, a, b in self.given(f, param, bound)]
        return max(out)

    def text_bytes(self, f, e, bound, depth=0):
        """The longest translation in the expression e; 0 if none is known."""
        out = [self.key_bytes(f, args[0], bound, depth) for name, args, _ in calls(e)
               if name in TR | TRN]
        if e in f.params and depth < 4:
            out += [self.text_bytes(g, a, b, depth + 1) for g, a, b in self.given(f, e, bound)]
        return max(out, default=0)

    def needs(self, f, name, args, bound):
        """(index of the buffer, index of its size, bytes with the NUL) of a formatting call."""
        if name in TRN and len(args) == 4:
            n = self.key_bytes(f, args[0], bound)
            return 2, 3, n + 1 if n else 0
        if len(args) < 3:
            return None
        if name == 'snprintf' and re.fullmatch(rf'(?:{STR}\s*)+', args[2]):
            fmt = ''.join(re.findall(STR, args[2]))
            total, at, any_text = c_bytes(CONV.sub('', fmt)), 3, False
            for m in CONV.finditer(fmt):
                if m[0] == '%%':
                    total += 1
                    continue
                at += m[0].count('*')
                text = m[0][-1] == 's' and m[1] != '*'
                n = self.text_bytes(f, args[at], bound) if text and at < len(args) else 0
                any_text |= n > 0
                total += n or (VALUE if text else 0 if m[0][-1] == 's' else NUMBER)
                at += 1
            return 0, 1, total + 1 if any_text else 0
        if name == 'snprintf':
            n = self.text_bytes(f, args[2], bound)
            return 0, 1, n + 1 if n else 0
        if re.search(r'(?:subst|fill_\w+)$', name):  # a helper: buffer, size, key or text, ...
            n = max(self.key_bytes(f, args[2], bound), self.text_bytes(f, args[2], bound))
            return 0, 1, n + 1 if n else 0
        return None

    def passed(self, f, name, args, i, bound, depth=0):
        """The most a called function writes of translations to the buffer args[i], its size next."""
        same = [g for g in self.named[name] if g.path == f.path] or self.named[name]
        if len(same) != 1 or i + 1 >= len(same[0].params) or depth > 3:
            return 0
        g = same[0]
        here = {p: (f, a, bound) for p, a in zip(g.params, args)}
        most = 0
        for name, args, _ in g.calls:
            need = self.needs(g, name, args, here)
            if need:
                if (args[need[0]], args[need[1]]) == (g.params[i], g.params[i + 1]):
                    most = max(most, need[2])
                continue
            for k in range(len(args) - 1):
                if (args[k], args[k + 1]) == (g.params[i], g.params[i + 1]):
                    most = max(most, self.passed(g, name, args, k, here, depth + 1))
        return most

    def run(self):
        checked = 0
        for f in self.functions:
            if self.files and f.path not in self.files:
                continue
            for name, args, at in f.calls:
                for i in range(1, len(args)):
                    m = re.fullmatch(r'sizeof\s*\(?(.*?)\)?', args[i], re.S)
                    if not m or m[1] != args[i - 1]:
                        continue
                    need = self.needs(f, name, args, None)
                    n = need[2] if need else self.passed(f, name, args, i - 1, None)
                    size = self.size(f, m[1])
                    if not n or size is None:
                        continue
                    checked += 1
                    if n > size:
                        line = f.line + f.body.count('\n', 0, at)
                        self.errors.append(f'{f.path.relative_to(ROOT)}:{line}: {m[1]} has {size} '
                                           f'bytes, a translation needs {n}')
        return checked


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--strings', type=Path, default=ROOT / 'assets/strings')
    p.add_argument('files', nargs='*', type=Path)
    a = p.parse_args()
    sources = [f for d in ('ui', 'apps', 'sdk/src', 'services') for e in ('c', 'h')
               for f in sorted((ROOT / d).rglob(f'*.{e}'))]
    files = [f.resolve() for f in a.files]
    check = Check(a.strings, files, dict.fromkeys([*sources, *files]))
    checked = check.run()
    if check.errors:
        sys.exit('\n'.join(f'check_buffers: {e}' for e in check.errors))
    print(f'{checked} buffers')


if __name__ == '__main__':
    main()
