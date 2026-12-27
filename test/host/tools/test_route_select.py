# SPDX-License-Identifier: MIT
"""platform/audio/route_select.c: the script's selectors for every user, output and headset, and
what the stock's scripts then do (doc/hw/audio-scripts.md facts 24, 65-68).

The selectors are checked by the names of tools/audio_scripts.py. On the fullflashes in
FW89_FULLFLASH_EL71, _E71, _S75, _S68 and _C81 every route must be complete, open only its own output's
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
FORMATS = {'pcm': 'PCM0', 'midi': 'SSE160', 'call': 'Call', 'record': 'AMR',
           'tone': 'SRTDSP'}
RATES = {8000: 'Freq08', 16000: 'Freq16', 32000: 'Freq32', 44100: 'Freq44', 48000: 'Freq48'}


def table():
    """{(user, output, headset, muted, rate, channels, step): (result, device, selectors)}"""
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


def wanted(user, output, headset, muted, rate, channels, step):
    """The selectors by name, or None for a combination that must be refused."""
    if rate not in RATES or channels not in (1, 2):
        return None
    if output == 'earpiece' and user not in ('call', 'tone') or muted and user != 'call':
        return None
    if output == 'headset' and headset == 'cable':
        output = {'call': 'earpiece', 'tone': 'earpiece',
                  'record': 'speaker'}.get(user, output)
    want = {'Format': FORMATS[user], 'Action': 'PlaySpk', 'Volume': f'Step{step - 1}',
            'SMVoice': RATES[rate], 'SampleChn': 'Stereo' if channels == 2 else 'Mono'}
    if user == 'record':
        want['Action'] = 'RecordWrd' if output == 'headset' else 'Record'
    elif output == 'headset':
        want['Action'] = 'PlayWired'
    if output == 'headset':
        want['WiredAcc'] = 'HsetMono' if headset == 'mono' else 'HsetSt'
    if user in ('call', 'tone') and output == 'speaker':
        want['MMiOpt'] = 'StdHdsfre'
    if muted:
        want['AudioMute'] = 'Uplink'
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


def microphone(events):
    """The last DSET_MIC_MODE, 0 on and 1 off, or None."""
    modes = [e[3][0] for e in events if e[0] == 'dsp' and e[1] == 42]
    return modes[-1] if modes else None


def audible(events):
    """What the DSP is sent and each audio register's last value."""
    return ([e for e in events if e[0] == 'dsp'],
            {e[1]: e[2] for e in events if e[0] == 'pmic'})


def graph(events):
    return sum(1 for e in events if e[0] == 'dsp' and e[1] == 43)


@unittest.skipUnless(fullflashes(), 'no FW89_FULLFLASH_EL71/E71/S75/S68/C81: the stock scripts are '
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
            _, output, _, _, rate, _, _ = key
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
            user, output, headset, muted, *rest = key
            if output != 'headset' or headset != 'mono' or rest[0] < 32000:
                continue
            stereo = self.rows[(user, output, 'stereo', muted, *rest)]
            mono_on, stereo_on = (run(script, s, ('on',))[0] for s in (sel, stereo))
            with self.subTest(board=board, key=key):
                self.assertGreaterEqual(gains(mono_on)[HEADSET], gains(stereo_on)[HEADSET])
                self.assertNotEqual([e for e in mono_on if e[0] == 'pmic'],
                                    [e for e in stereo_on if e[0] == 'pmic'])

    def call(self, output, headset='stereo', muted=0, step=9):
        return self.rows[('call', output, headset, muted, 8000, 1, step)]

    def test_calls(self):
        """Every route is whole, sounds on its own amplifier only and ends with everything off."""
        for board, script, key, sel in self.each('call'):
            _, output, headset, muted, rate, channels, step = key
            if (rate, channels) != (8000, 1):
                continue
            on, change, off = run(script, sel, ('on', 'e14', 'off'))
            with self.subTest(board=board, key=key):
                self.assertGreaterEqual(graph(on), 15)
                self.assertEqual(graph(change) if board not in ('S75', 'C81') else 0, 0)
                got = gains(on)
                if output == 'headset' and headset != 'cable':
                    self.assertLess(got[HEADSET], MUTE)
                    self.assertEqual(got.get(LOUDSPEAKER, MUTE), MUTE)
                else:
                    self.assertEqual(got.get(HEADSET, MUTE), MUTE)
                if output == 'speaker':
                    self.assertLess(got[LOUDSPEAKER], MUTE)
                self.assertEqual(set(gains(off).values()) | {MUTE}, {MUTE})
                self.assertEqual(microphone(on), None if muted else 0)
                self.assertIsNone(microphone(change))
                self.assertEqual(microphone(off), 1)

    def test_recording(self):
        """The microphone's supply, graph and unmute are there, no output is louder than a call's."""
        for board, script, key, sel in self.each('record'):
            _, output, headset, _, rate, channels, step = key
            if rate not in (8000, 16000) or channels != 1:
                continue
            on, off = run(script, sel, ('on', 'off'))
            with self.subTest(board=board, key=key):
                self.assertGreaterEqual(graph(on), 4)
                self.assertEqual(microphone(on), 0)
                self.assertEqual(microphone(off), 1)
                wired = output == 'headset' and headset != 'cable'
                self.assertEqual(gains(on).get(HEADSET, MUTE) < MUTE, wired)
                self.assertEqual(set(gains(off).values()) | {MUTE}, {MUTE})

    def test_tones(self):
        """A tone's own route holds the DSP's generator, silent until its notes come, and opens the
        amplifier a call has there, never louder than the call's."""
        for board, script, key, sel in self.each('tone'):
            _, output, headset, muted, rate, channels, step = key
            if (rate, channels) != (8000, 1):
                continue
            on, off = run(script, sel, ('on', 'off'))
            in_call = gains(run(script, self.call(output, headset, step=step), ('on',))[0])
            with self.subTest(board=board, key=key):
                self.assertGreaterEqual(graph(on), 1)
                for reg in (LOUDSPEAKER, HEADSET):
                    self.assertGreaterEqual(gains(on).get(reg, MUTE), in_call.get(reg, MUTE))
                self.assertEqual(microphone(off), 1)
                self.assertEqual(set(gains(off).values()) | {MUTE}, {MUTE})

    def test_a_tone_joins_a_call(self):
        """In a call the generator is there already: the join sends nothing."""
        for board, path in fullflashes():
            script = a.load(path)[0]
            for output in ('earpiece', 'speaker', 'headset'):
                sim = a.Sim(script, list(self.call(output)))
                sim.request(a.ENTRIES['on'])
                sim.sel = list(self.rows[('tone', output, 'stereo', 0, 8000, 1, 9)])
                sim.events = []
                sim.request(a.ENTRIES['e12'])
                with self.subTest(board=board, output=output):
                    self.assertEqual(audible(sim.events), ([], {}))

    def test_earpiece_is_quieter_than_the_loudspeaker(self):
        """Where one register sets both, the earpiece's gain is far below the loudspeaker's."""
        for board, path in fullflashes():
            script = a.load(path)[0]
            for step in (2, 9, 16):
                ear, loud = (gains(run(script, self.call(o, step=step), ('on',))[0])
                             for o in ('earpiece', 'speaker'))
                with self.subTest(board=board, step=step):
                    self.assertGreater(ear.get(LOUDSPEAKER, MUTE), loud[LOUDSPEAKER] + 10)

    def test_moving_a_call(self):
        """Off, then on with the other output, leaves the registers as if the call began there."""
        routes = [('earpiece', 'stereo'), ('speaker', 'stereo'), ('headset', 'stereo'),
                  ('headset', 'mono'), ('headset', 'cable')]
        for board, path in fullflashes():
            script = a.load(path)[0]
            for before in routes:
                for after in routes:
                    for muted in (0, 1):
                        sim = a.Sim(script, list(self.call(*before)))
                        sim.request(a.ENTRIES['on'])
                        sim.request(a.ENTRIES['off'])
                        sim.sel = list(self.call(*after, muted=muted))
                        sim.events = []
                        sim.request(a.ENTRIES['on'])
                        moved = list(sim.events)
                        fresh = run(script, self.call(*after, muted=muted), ('on',))[0]
                        with self.subTest(board=board, before=before, after=after, muted=muted):
                            self.assertEqual(audible(moved), audible(fresh))


if __name__ == '__main__':
    unittest.main()
