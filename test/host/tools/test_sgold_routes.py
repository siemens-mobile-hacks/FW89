# SPDX-License-Identifier: MIT
"""A call's routes on the SGOLD phones: tools/sgold/routes.py, and platform/audio/route_script.c on
what it leaves of the stocks' scripts against tools/audio_scripts.py on the whole scripts
(doc/hw/audio-scripts.md "SGOLD").

A synthetic script with each of the two headers always runs. The stocks' scripts run for every phone
with a dump (FW89_FULLFLASH_<PHONE>, FW89_SGOLD_DUMPS); only counts are printed, never data."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / 'tools'), str(Path(__file__).resolve().parent)]

import audio_scripts as a  # noqa: E402
from sgold import routes  # noqa: E402
import test_audio_scripts as synth  # noqa: E402
import test_route_script as cross  # noqa: E402

cmd, node = synth.cmd, synth.node
SEL = {name: i for i, (name, _) in enumerate(a.SGOLD_SELECTORS)}


def synthetic(old):
    """A script whose "on" chooses by output, microphone and volume, one of them by a template."""
    head = ([1, 7, 0x602] if old else [1, 6, 6, 0x602]) + [0x2000, 0x2000, 0x1000, 0x1000, 0x3000, 0x3000] * 2
    head += [0, 0, 3, 0x1A, 3, 8, 0] if old else [0, 0, 0, 3, 0x21, 3, 10]
    words = list(head)

    def add(more):
        words.extend(more)
        return len(words) - len(more)

    template = add([0x0000, 0x0002] + [0x11 << 9 | 2, 4])
    volume = add(node(SEL['VolSpeech'], [cmd(0x11, 4, 0x39)], *(
        [cmd(0x3E, template, 0x20 - v), cmd(0x28, 0x4000, v, 5, v + 1)] for v in range(1, 5))))
    unused = add(node(SEL['VolPlayer'], [cmd(0)], [cmd(0x11, 4, 9)]))
    mic = add(node(SEL['MicMute'], [cmd(0x2A, 1)], [cmd(0x1D, 0x12, 1), cmd(0x2A, 0)]))
    out = add(node(SEL['MMiOpt'], [cmd(0x1B, 0x10)], [cmd(0x1B, 9)], [cmd(0x1B, 0x20), cmd(0x33, 0x0001)]))
    reset = add(node(0, [cmd(0x2A, 1), cmd(0x1D, 0x12, 0), cmd(0x11, 4, 0x39)]))
    on = add(node(SEL['AudioMode'], [cmd(0x3F, unused)], [cmd(0x3F, reset), cmd(0x29, 1), cmd(0x3F, out),
                                                          cmd(0x2B, 0x4004, 3), cmd(0x2B, 0x4004, 4),
                                                          cmd(0x3F, mic), cmd(0x3F, volume)]))
    off = add(node(SEL['AudioMode'], [cmd(0)], [cmd(0x3F, reset)]))
    if old:
        words[0xF:0x11] = [on, off]
    else:
        words[0x10:0x13] = [on, off, volume]
    return words


def script_of(words):
    data = b'\xff' * 64 + struct.pack(f'<{len(words)}H', *words) + b'\xff' * 64
    return a.find_sgold_scripts(data)[0]


def c_events(words, sequence):
    with tempfile.TemporaryDirectory(dir=cross.TMP) as folder:
        path = Path(folder) / 'script.bin'
        path.write_bytes(struct.pack(f'<{len(words)}H', *words))
        entry = {'on': 'on', 'off': 'off', 'vol': 'e14'}
        args = [entry[e] + ':' + ','.join(f'{i + 1}={v}' for i, v in enumerate(routes.selectors(request)) if v)
                for e, request in sequence]
        done = subprocess.run([str(cross.build_sim()), str(path), '0', str(len(words)), *args],
                              capture_output=True, text=True)
    if done.returncode not in (0, 1):
        raise AssertionError(done.stderr)
    return [x for x in done.stdout.splitlines() if x.startswith(('PMIC', 'DSP', '# wait_ms', '# ext_'))], \
        done.returncode == 0


def python_events(script, sequence):
    return [line for events in routes.run(script, sequence) for line in map(cross.line_of, events) if line]


class Synthetic(unittest.TestCase):
    def test_reduced(self):
        for old in (False, True):
            with self.subTest(old=old):
                script = script_of(synthetic(old))
                self.assertEqual(('vol' in script.entries, script.scaling), (not old, 3 if old else 4))
                words = routes.reduce(script)
                self.assertLess(len(words), len(synthetic(old)))
                for sequence in routes.sequences():
                    want = python_events(script, sequence)
                    self.assertEqual(c_events(words, sequence), (want, True))
                self.assertIn('PMIC 50 = 9E', want)
                self.assertIn('DSP 41 [1] 2000 2000', want)
                self.assertEqual(want[-1], 'PMIC 50 = B9')

    def test_left_out(self):
        words = routes.reduce(script_of(synthetic(False)))
        for request in (dict(routes.CALL, VolSpeech=0), dict(routes.CALL, VolSpeech=2, MMiOpt=1),
                        dict(AudioMode=0, VolSpeech=2)):
            self.assertFalse(c_events(words, [('on', request)])[1])
            with self.assertRaises(a.ScriptError):
                routes.run(script_of(words), [('on', request)])

    def test_volume_needs_a_route(self):
        self.assertFalse(c_events(synthetic(True), [('vol', routes.REQUESTS[0])])[1])

    def test_whose(self):
        self.assertEqual(set(routes.LIKE), set(routes.TYPES))
        self.assertTrue(all(p in routes.TYPES and p != phone for phone, ps in routes.LIKE.items() for p in ps))
        words = routes.reduce(script_of(synthetic(True)))
        image, source = routes.pack({'s66': words, 'sk65': words})
        self.assertEqual(routes.sources(b'\0' * 10 + image), source)
        self.assertEqual((source['sl65'], source['sk65'], source['c75']), ('sk65', 'sk65', 's66'))
        text = routes.warning(source)
        self.assertIn('SL65 (from the SK65)', text)
        self.assertNotIn('S66 (', text)
        self.assertIsNone(routes.warning({p: p for p in routes.TYPES}))
        self.assertEqual(routes.sources(b'nothing'), {})


@unittest.skipUnless(routes.dumps(), 'no FW89_FULLFLASH_<PHONE> or FW89_SGOLD_DUMPS with a SGOLD dump')
class Stocks(unittest.TestCase):
    def test_same(self):
        for phone, path in routes.dumps().items():
            with self.subTest(phone=phone):
                script = a.phone_script(a.find_sgold_scripts(path.read_bytes()), routes.TYPES[phone])
                self.assertIsNotNone(script)
                words, count = routes.reduce(script), 0
                for sequence in routes.sequences():
                    self.assertEqual(c_events(words, sequence), (python_events(script, sequence), True))
                    count += len(sequence)
                print(f'{phone}: {count} requests, {len(words)} words: same', file=sys.stderr)


def call_header(folder):
    """platform/dsp/sgold_call.c's data for test/host/platform/test_sgold_call.c, synthetic: the older
    script for the S66, the newer for the SK65 and so for the SL65."""
    data, _ = routes.pack({'s66': routes.reduce(script_of(synthetic(True))),
                           'sk65': routes.reduce(script_of(synthetic(False)))})
    routes.write(Path(folder) / 'fw89_routes.h', routes.header_of(data))


if __name__ == '__main__':
    cross.TMP.mkdir(parents=True, exist_ok=True)
    unittest.main()
