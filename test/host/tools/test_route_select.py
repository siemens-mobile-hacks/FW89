# SPDX-License-Identifier: MIT
"""platform/audio/route_select.c: the script's selectors for every user, output and headset, and
what the stock's scripts then do (doc/hw/audio-scripts.md facts 24, 65).

The selectors are checked by the names of tools/audio_scripts.py. On the fullflashes in
FW89_FULLFLASH_EL71, _E71, _S75 and _S68 every route must be complete, open only its own output's
amplifier and end muted; skipped without them, and nothing of a script is printed.
"""
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import audio_scripts as a  # noqa: E402
from test_route_script import SANITIZE, fullflashes  # noqa: E402

TMP = ROOT / 'tmp' / 'test_route_select'
NAMES = dict(a.SELECTORS)
ORDER = [name for name, _ in a.SELECTORS[1:]]
LOUDSPEAKER, HEADSET = 0x50, 0x53  # the gain registers
MUTE = 0x39
FORMATS = {'pcm': 'PCM0', 'midi': 'SSE160', 'call': 'Call', 'record': 'AMR'}
RATES = {8000: 'Freq08', 16000: 'Freq16', 32000: 'Freq32', 44100: 'Freq44', 48000: 'Freq48'}


def table():
    """{(user, output, headset, rate, channels, step): (result, device, {selector: name})}"""
    TMP.mkdir(parents=True, exist_ok=True)
    exe = TMP / 'route_select_sim'
    subprocess.run(['cc', '-std=c17', '-g', '-O1', '-Wall', '-Wextra', '-Werror', *SANITIZE,
                    f'-I{ROOT / "platform/audio"}', f'-I{ROOT / "platform/include"}',
                    str(ROOT / 'test/host/platform/route_select_sim.c'),
                    str(ROOT / 'platform/audio/route_select.c'), '-o', str(exe)], check=True)
    out = {}
    for line in subprocess.run([str(exe)], capture_output=True, text=True,
                               check=True).stdout.splitlines():
        key, val = line.split(': ')
        user, output, headset, *numbers = key.split()
        result, device, *sel = map(int, val.split())
        out[(user, output, headset, *map(int, numbers))] = (result, device, sel)
    return out


def named(sel):
    return {n: NAMES[n][v] for n, v in zip(ORDER, sel) if v or n in ('Format', 'Action')}


def wanted(user, output, headset, rate, channels, step):
    """The selectors by name, or None for a combination that must be refused."""
    if rate not in RATES or channels not in (1, 2):
        return None
    want = {'Format': FORMATS[user], 'Action': 'PlaySpk', 'Volume': f'Step{step - 1}',
            'SMVoice': RATES[rate], 'SampleChn': 'Stereo' if channels == 2 else 'Mono'}
    if user == 'record':
        want['Action'] = 'Record'
    elif output == 'headset':
        want['Action'] = 'PlayWired'
        want['WiredAcc'] = 'HsetMono' if headset == 'mono' else 'HsetSt'
    zero = {n: NAMES[n][0] for n in want}
    return {n: v for n, v in want.items() if v != zero[n] or n in ('Format', 'Action')}


class Selectors(unittest.TestCase):
    def test_every_combination(self):
        rows = table()
        self.assertGreater(len(rows), 500)
        for key, (result, device, sel) in rows.items():
            want = wanted(*key)
            with self.subTest(key=key):
                self.assertEqual(result == 0, want is not None)
                if want:
                    self.assertEqual(named(sel), want)
                    self.assertEqual(device, sel[ORDER.index('Action')])


def run(script, sel, entries):
    sim = a.Sim(script, list(sel))
    out = []
    for entry in entries:
        sim.events = []
        sim.request(a.ENTRIES[entry])
        out.append(list(sim.events))
    return out


def gains(events):
    """The last code of each gain register written."""
    return {reg: value & 0x3F for kind, reg, value, *_ in events
            if kind == 'pmic' and reg in (LOUDSPEAKER, HEADSET)}


def graph(events):
    return sum(1 for e in events if e[0] == 'dsp' and e[1] == 43)


@unittest.skipUnless(fullflashes(), 'no FW89_FULLFLASH_EL71/E71/S75/S68: the stock scripts are '
                     'read from the owner\'s fullflash')
class StockScripts(unittest.TestCase):
    def setUp(self):
        self.rows = {k: v[2] for k, v in table().items() if v[0] == 0}

    def each(self, *users):
        for board, path in fullflashes():
            script = a.load(path)[0]
            for key, sel in self.rows.items():
                if key[0] in users:
                    yield board, script, key, sel

    def test_media(self):
        for board, script, key, sel in self.each('pcm', 'midi'):
            _, output, _, rate, _, _ = key
            if rate < 32000:
                continue  # the DSP output runs at 32, 44.1 and 48 kHz (doc/audiod.md)
            on, off = run(script, sel, ('on', 'off'))
            own, other = (HEADSET, LOUDSPEAKER) if output == 'headset' else (LOUDSPEAKER, HEADSET)
            with self.subTest(board=board, key=key):
                self.assertGreaterEqual(graph(on), 5)
                self.assertLess(gains(on)[own], MUTE)
                self.assertEqual(gains(on).get(other, MUTE), MUTE)
                self.assertEqual(set(gains(off).values()), {MUTE})

    def test_mono_headset_is_not_louder(self):
        for board, script, key, sel in self.each('pcm', 'midi'):
            user, output, headset, *rest = key
            if output != 'headset' or headset != 'mono' or rest[0] < 32000:
                continue
            stereo = self.rows[(user, output, 'stereo', *rest)]
            mono_on, stereo_on = (run(script, s, ('on',))[0] for s in (sel, stereo))
            with self.subTest(board=board, key=key):
                self.assertGreaterEqual(gains(mono_on)[HEADSET], gains(stereo_on)[HEADSET])
                self.assertNotEqual([e for e in mono_on if e[0] == 'pmic'],
                                    [e for e in stereo_on if e[0] == 'pmic'])


if __name__ == '__main__':
    unittest.main()
