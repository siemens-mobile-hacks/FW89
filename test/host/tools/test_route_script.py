# SPDX-License-Identifier: MIT
"""platform/audio/route_script.c against tools/audio_scripts.py: the same PMIC writes, DSP
commands, waits and amplifier-client calls for the same requests (doc/hw/audio-scripts.md, D85).

The synthetic script of test_audio_scripts.py always runs. The cross-test on the stock scripts
runs on the fullflashes in FW89_FULLFLASH_EL71, _E71, _S75, _S68 and _C81 (FW89_EMU_FULLFLASH_* when those are
unset) and is skipped without them; it prints only counts, never the script's data.
"""
import os
import random
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import audio_scripts as a  # noqa: E402
import test_audio_scripts as synth  # noqa: E402

TMP = ROOT / 'tmp' / 'test_route_script'
ENTRY_NAMES = ('on', 'off', 'e12', 'e13', 'e14')
SEL = {name.lower(): i for i, (name, _) in enumerate(a.SELECTORS)}
SANITIZE = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']


def build_sim():
    TMP.mkdir(parents=True, exist_ok=True)
    exe = TMP / 'route_script_sim'
    src = [ROOT / 'test/host/platform/route_script_sim.c', ROOT / 'platform/audio/route_script.c']
    deps = [*src, ROOT / 'platform/audio/route_script.h']
    if not exe.exists() or any(s.stat().st_mtime > exe.stat().st_mtime for s in deps):
        subprocess.run(['cc', '-std=c17', '-g', '-O1', '-Wall', '-Wextra', '-Werror', *SANITIZE,
                        f'-I{ROOT / "platform/audio"}', *map(str, src), '-o', str(exe)],
                       check=True)
    return exe


def python_events(script, requests):
    """Lines as route_script_sim prints them, and whether the Python model ran to the end."""
    sim = a.Sim(script, [0] * 15)
    out = []
    try:
        for entry, sel in requests:
            sim.sel = list(sel)
            sim.events = []
            sim.request(a.ENTRIES[entry])
            for e in sim.events:
                if e[0] == 'note' and e[1] in ('bad', 'exit'):
                    return out, False
                line = line_of(e)
                if line:
                    out.append(line)
    except (a.ScriptError, IndexError):
        for e in sim.events:
            if e[0] == 'note' and e[1] in ('bad', 'exit'):
                break
            line = line_of(e)
            if line:
                out.append(line)
        return out, False
    return out, True


def line_of(e):
    if e[0] in ('pmic', 'dsp'):
        return a.fmt_event(e)
    if e[1] in ('wait_ms', 'ext_ls_mic', 'ext_ls', 'ext_mic'):
        return '# %s %d' % (e[1], e[2])
    return None


def c_events(exe, path, offset, words, requests):
    args = [f'{entry}:' + ','.join(f'{i + 1}={v}' for i, v in enumerate(sel) if v)
            for entry, sel in requests]
    r = subprocess.run([str(exe), str(path), str(offset), str(words), *args],
                       capture_output=True, text=True)
    if r.returncode not in (0, 1):
        raise AssertionError(f'route_script_sim failed ({r.returncode}): {r.stderr}')
    lines = [x for x in r.stdout.splitlines()
             if x.startswith(('PMIC', 'DSP', '# wait_ms', '# ext_'))]
    return lines, r.returncode == 0


def sel_vector(**kw):
    v = [0] * 15
    for k, val in kw.items():
        v[SEL[k.lower()] - 1] = val
    return v


class Synthetic(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.exe = build_sim()
        words = synth.build()
        cls.path = TMP / 'synthetic.bin'
        cls.path.write_bytes(synth.image(words))
        cls.script = a.find_scripts(cls.path.read_bytes())[0]

    def same(self, requests):
        py, py_ok = python_events(self.script, requests)
        c, c_ok = c_events(self.exe, self.path, self.script.offset, self.script.length, requests)
        self.assertEqual(c, py)
        self.assertEqual(c_ok, py_ok)
        return c

    def test_play(self):
        c = self.same([('on', sel_vector(format=1, volume=1))])
        self.assertEqual(c, ['PMIC 59 = 70', 'DSP 43 [1] 0002 4004 0003',
                             'DSP 43 [1] 0002 4104 0005', 'PMIC 50 = 9F',
                             'DSP 43 [1] FFFE 6018 0C47', 'DSP 40 [1] 4000 0000 0010 000C'])

    def test_template_override(self):
        self.assertIn('PMIC 50 = 8F', self.same([('on', sel_vector(format=1, volume=0))]))

    def test_empty_branch(self):
        self.assertEqual(self.same([('on', sel_vector(format=0))]), [])

    def test_counters_reset_per_request(self):
        self.same([('on', sel_vector(format=1)), ('on', sel_vector(format=1))])

    def test_off_and_supply(self):
        self.assertEqual(self.same([('off', sel_vector())]), ['PMIC 50 = B9', 'PMIC 4D = 00'])

    def test_selector_out_of_range(self):
        c, ok = c_events(self.exe, self.path, self.script.offset, self.script.length,
                         [('on', sel_vector(format=2))])
        self.assertFalse(ok)

    def test_asp_rule(self):
        # The dry run (entry e14 with ASP 2) runs opcode 37 with 0: the first request after start
        # gets ASP 2, the next 0; a wired device always 1 (doc/hw/audio-scripts.md fact 16).
        def asp(*requests):
            r = subprocess.run([str(self.exe), str(self.path), str(self.script.offset),
                                str(self.script.length), *requests],
                               capture_output=True, text=True, check=True)
            return [int(x.split()[2]) for x in r.stdout.splitlines() if x.startswith('# asp ')]
        self.assertEqual(asp('off:device=0', 'off:device=0', 'off:device=1'), [2, 0, 1])


def fullflashes():
    out = []
    for board in ('EL71', 'E71', 'S75', 'S68', 'C81'):
        path = os.environ.get(f'FW89_FULLFLASH_{board}') or os.environ.get(
            f'FW89_EMU_FULLFLASH_{board}')
        if path and Path(path).is_file():
            out.append((board, Path(path)))
    return out


def scenarios(seed):
    """The scenarios FW89 uses (every rate family, both outputs, mono and stereo, every step,
    MIDI, the switch-on melody's ADPCM) and random others, as on/e14/off sequences."""
    out = []
    for volume in (8, 12):  # EL71/E71 and S75 connected handset calls
        for asp in (0, 2):
            s = sel_vector(format=1, smvoice=0, volume=volume, asp=asp)
            out.append([("on", s), ("off", s)])
    for fmt in (10, 4, 8):
        for wired in (0, 7, 8):
            for rate in range(9):
                for chn in (0, 1):
                    for asp in (0, 2):
                        vol = (rate * 3 + chn + wired) % 16
                        s = sel_vector(format=fmt, action=1 if wired else 0, wiredacc=wired,
                                       smvoice=rate, samplechn=chn, asp=asp, volume=vol)
                        e14 = list(s)
                        e14[SEL['volume'] - 1] = 15 - vol
                        out.append([('on', s), ('e14', e14), ('off', s)])
    rng = random.Random(seed)
    for _ in range(300):
        s = [0] * 15
        for i, (_, names) in enumerate(a.SELECTORS[1:]):
            if rng.random() < 0.5 or i + 1 in (SEL['format'], SEL['volume'], SEL['smvoice']):
                s[i] = rng.randrange(len(names))
        seq = [(rng.choice(ENTRY_NAMES), list(s)) for _ in range(rng.randint(1, 3))]
        out.append(seq)
    return out


@unittest.skipUnless(fullflashes(), 'no FW89_FULLFLASH_EL71/E71/S75/S68/C81: the stock scripts are '
                     'read from the owner\'s fullflash')
class StockScripts(unittest.TestCase):
    def test_same_as_audio_scripts_py(self):
        exe = build_sim()
        for board, path in fullflashes():
            with self.subTest(board=board):
                script = a.load(path)[0]
                total = ran = 0
                for requests in scenarios(sum(map(ord, board))):
                    py, py_ok = python_events(script, requests)
                    c, c_ok = c_events(exe, path, script.offset, script.length, requests)
                    self.assertEqual(c_ok, py_ok, requests)
                    self.assertEqual(c, py, requests)
                    total += 1
                    ran += py_ok
                print(f'{board}: {total} request sequences, {ran} without a script error: same',
                      file=sys.stderr)


if __name__ == '__main__':
    if shutil.which('cc') is None:
        sys.exit('no cc')
    unittest.main()
