# SPDX-License-Identifier: MIT
"""The keys of Settings, Keys on every phone (doc/ui/README.md, "Keys"): what the board tables name,
and which key opens the switcher (a phone without a switcher key: END)."""

import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools' / 'boardgen'))

import boardgen  # noqa: E402

TMP = ROOT / 'build' / 'host-tests' / 'boardgen-keys'
END, UP, DOWN = 'end', 'volume_up', 'volume_down'
PHONES = {
    'el71': ('music', {END, 'music', 'play_pause', 'voice_memo', 'camera', UP, DOWN}),
    'e71': (END, {END, UP, DOWN}),
    's75': ('browser', {END, 'browser', 'music', 'play_pause', 'camera', UP, DOWN}),
    's68': ('push_to_talk', {END, 'push_to_talk', 'voice_memo', UP, DOWN}),
    'c81': ('browser', {END, 'browser', 'music', UP, DOWN}),
    **{p: ('browser', {END, 'browser', UP, DOWN})
       for p in ('s65', 's66', 'sp65', 'cx75', 'm75', 'cf75')},
    **{p: ('browser', {END, 'browser'})
       for p in ('c65', 'c6v', 'c72', 'c75', 'me75', 'cx65', 'cx70', 'm65')},
    'sl65': ('browser', {END, 'browser', 'voice_memo', UP, DOWN}),
    'sk65': (END, {END, UP, DOWN}),
}


def tables():
    """{phone: {role: name}} and the phones' unset roles, from the generated C."""
    names, unset = {}, {}
    for image in ('sgold2-240x320', 'sgold2-132x176'):
        out = TMP / image
        boardgen.main(['--image', image, '--out', str(out)])
        roles = re.findall(r'FW89_ROLE_(\w+) += \d+', (out / 'board.h').read_text())
        for name, values in re.findall(r'\.name = "(\w+)",.*?\.key_name = \{(.*?)\}',
                                       (out / 'board.c').read_text(), re.S):
            found = [v.strip(' "\n\t') for v in values.split(',') if v.strip()]
            names[name] = {r: n for r, n in zip(roles, found) if n != 'NULL'}
            unset[name] = ''
    out = TMP / 'sgold'
    out.mkdir(parents=True, exist_ok=True)
    boardgen.r65_files(out, shell=True, full=True)
    for name, values, none in re.findall(
            r'\{\.name = "(\w+)".*?\.key_name = \{(.*?)\}, \.key_unset = (.*?)\}',
            (out / 'board.c').read_text(), re.S):
        names[name] = dict(re.findall(r'FW89_ROLE_(\w+)\] = "(\w+)"', values))
        unset[name] = '' if none == '0' else none
    return names, unset


class Keys(unittest.TestCase):
    def test_phones(self):
        names, unset = tables()
        self.assertEqual(set(names), set(PHONES))
        for phone, (switcher, keys) in PHONES.items():
            self.assertEqual(set(names[phone].values()), keys, phone)
            self.assertEqual(len(names[phone]), len(keys), phone)
            self.assertEqual(names[phone].get('APP_SWITCHER', END), switcher, phone)
            self.assertEqual(unset[phone], '1u << FW89_ROLE_MUSIC' if phone == 'sl65' else '', phone)


if __name__ == '__main__':
    unittest.main()
