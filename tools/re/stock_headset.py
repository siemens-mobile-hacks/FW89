#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""An SGOLD stock's sound with a headset plugged in, from its audio routing script (facts only:
doc/hw/sgold-board-facts.md, "The headset").

    tools/re/stock_headset.py FULLFLASH...          one JSON object per file
    tools/re/stock_headset.py --run FULLFLASH...    also record the stock with each headset

Simulates the script's "on" entry (tools/audio_scripts.py) for a melody or song to the headset, at every
volume step, and for the voice recorder on the headset's microphone.
steps       register 53 (AMPLIFIER_GAIN_7_8) at each step above mute, quietest first
play        the PMIC writes after the reset, without the gain, for a stereo and a mono headset
microphone  the PMIC writes that switch the headset's microphone on
--run boots a copy of each dump in pmb887x-emu with the headset plugged in. Each time the stock switches
sound to the headset (the start melody, a tone), its PMIC writes must be those of one of the script's
requests, reset included. Fails on any others, and on a stock that never does.
"""
import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/emu'), str(ROOT / 'tools/boardgen'), str(ROOT / 'tools/re')]
import audio_scripts  # noqa: E402
import emu  # noqa: E402
import r65_stock  # noqa: E402
import stock_speaker  # noqa: E402

HEADSETS = {'headset-stereo': 'HsetSt', 'headset-mono': 'HsetMono'}
MUTE = 0xB9
PLAY = ('DL_Dest=Wire', 'AudioMode=Ringing', 'DL_PCM0_S=SYN_ADPCM', 'ASP=ASP_OFF')
TONE = ('DL_Dest=Wire', 'AudioMode=DTMF_Only', 'ASP=ASP_OFF')
RECORD = ('UL_Source=ExtMic', 'VoiceMemo=RecAmr', 'AudioMode=VM_Only', 'MicMute=MuteOff', 'ASP=ASP_OFF')
GAIN = 0x53
AUDIO = 0x40
SUPPLY2 = 0x0D  # register 07 with the light on


def request(script, accessory, *selectors, supply07=False):
    """The PMIC's audio writes of an "on", None: the script has no such request. SUPPLY07: a PMIC with the
    microphone's supply in register 07 instead of 4D (fact 39)."""
    sim = audio_scripts.Sim(script, audio_scripts.parse_sel([f'WiredAcc={accessory}', *selectors],
                                                           script.selectors),
                            vlpreg_legacy=supply07)
    sim.shadow[0x07] = SUPPLY2
    try:
        events = sim.run(script.entries['on'])
    except audio_scripts.ScriptError:
        return None
    return [e[1:3] for e in events if e[0] == 'pmic' and e[1] >= AUDIO]


def volume(script, step):
    speech = script.selectors[script.sel_index('VolSpeech')][1]
    return f'VolPlayer={step}', f'VolSpeech={min(step, len(speech) - 1)}'


def play(script, accessory, step, rate='P16', what=PLAY, supply07=False):
    writes = request(script, accessory, *what, f'SMPCM0={rate}', *volume(script, step), supply07=supply07)
    return writes if writes and writes[-1][0] == GAIN and writes[-1][1] != MUTE else None


def steps(script, accessory):
    count = len(script.selectors[script.sel_index('VolPlayer')][1])
    found = [play(script, accessory, step) for step in range(count)]
    return [writes[-1][1] for writes in found if writes]


def text(writes):
    first = max(i for i, (reg, value) in enumerate(writes) if value == 0 and reg in (0x4D, 0x55)) + 1
    return ' '.join(f'{r:02X}={v:02X}' for r, v in writes[first:] if r != GAIN)


def requests(script, accessory):
    count = len(script.selectors[script.sel_index('VolPlayer')][1])
    for what, rates in ((PLAY, ('P16', 'P32', 'P08')), (TONE, ('P16', 'P08'))):
        for rate in rates:
            for step in range(count):
                for supply07 in (True, False):
                    if writes := play(script, accessory, step, rate, what, supply07):
                        yield f'{"play" if what is PLAY else "tone"} {rate} step {step}', writes


def record(path, phone, accessory, seconds=30):
    """The PMIC's audio writes of a stock that starts with the headset in, in groups: a new one with each reset."""
    name = f'{ROOT.name}-stock-headset-{phone}-{accessory}'
    cmd = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='stock-headset-') as d:
        flash = Path(d) / 'flash.bin'
        shutil.copyfile(path, flash)
        subprocess.run(cmd + ['start', name, '--device', f'siemens-{phone}', '--flash', str(flash), '--accessory',
                              accessory, '--trace-io', 'PMIC', '--trace-time'],
                       check=True, cwd=ROOT, stdout=subprocess.DEVNULL)
        try:
            emu.phone_sleep(name, seconds)
        finally:
            subprocess.run(cmd + ['stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
    trace = ROOT / 'build/run' / name / 'trace.log'
    writes = stock_speaker.audio(trace.read_text(errors='replace'))
    shutil.rmtree(trace.parent, ignore_errors=True)
    groups = []
    for _, reg, value in writes:
        if (reg, value) == (0x50, MUTE) or not groups:
            groups.append([])
        groups[-1].append((reg, value))
    return groups


def once(writes):
    """Without a write that repeats the one before it, which the stock's driver leaves out."""
    return [w for i, w in enumerate(writes) if not i or writes[i - 1] != w]


def compare(script, accessory, groups):
    """What the groups that end in the headset's gain are, and the problems."""
    known = [(name, once(writes)) for name, writes in requests(script, accessory)]
    found, problems = [], []
    for group in groups:
        at = next((i for i, (reg, value) in enumerate(group) if reg == GAIN and value != MUTE), None)
        if at is None or group[0] != (0x50, MUTE):
            continue
        name = next((name for name, writes in known if writes == once(group[:at + 1])), None)
        if name:
            found.append(name)
        else:
            problems.append('no request of the script: ' + ' '.join(f'{r:02X}={v:02X}' for r, v in group))
    return found, problems or ([] if found else ['the headset never got a sound'])


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--run', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    failed = False
    for path in args.fullflash:
        data = Path(path).read_bytes()
        phone = data[0x210:0x218].split(b'\0')[0].decode(errors='replace').lower()
        scripts = audio_scripts.find_sgold_scripts(data)
        if phone not in r65_stock.R65_SPEAKER or not scripts:
            print('SKIP', path, 'has no SGOLD model string or no script', file=sys.stderr)
            continue
        for script in scripts:
            shown = {'file': str(path), 'board': phone, 'type': script.type}
            for accessory in HEADSETS.values():
                microphone = request(script, accessory, *RECORD)
                shown[accessory] = {'steps': [f'{v:02X}' for v in steps(script, accessory)],
                                    'play': text(play(script, accessory, 1)), 'microphone': text(microphone)}
            print(json.dumps(shown), flush=True)
        for emulated, accessory in HEADSETS.items() if args.run else ():
            groups = record(path, phone, emulated)
            results = [compare(script, accessory, groups) for script in scripts]
            found, problems = min(results, key=lambda r: len(r[1]))
            print(json.dumps({'board': phone, 'headset': emulated, 'found': found}), flush=True)
            for problem in problems:
                failed = True
                print(f'MISMATCH {phone} {emulated}: {problem}', file=sys.stderr, flush=True)
    return failed


if __name__ == '__main__':
    sys.exit(main())
