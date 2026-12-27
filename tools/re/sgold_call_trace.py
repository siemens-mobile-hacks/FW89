#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Which requests of the routing script a SGOLD phone made for a call or for the headset, from an emulator
trace of the stock or of FW89 (doc/hw/audio-scripts.md "SGOLD", "A call" and "The headset").

    sgold_call_trace.py FULLFLASH TRACE [--headset] [--phone NAME] [--from S] [--to S] [-v]

TRACE is the trace.log of `--trace-io DSP,PMIC --trace-time`. Every "on", volume change and "off" of a
call (tools/sgold/routes.py REQUESTS), or with --headset of a song and a recording there and of a
tone anywhere (PLAYS, RECORDS, TONES), that
the phone's own script gives is looked for in it; a request
is found when all its DSP commands are there in order without anything in between, and all its PMIC
writes. Left out of the comparison: the key click, the calibration of command 41, which is the
phone's own, the source of an amplifier path that is off (it stays from what was on before), and the
light's part of PMIC 07. "record 16 kHz" is FW89's own: the script's recording with the converter at
16 kHz and the microphone's filter made for it, which must have the same response up to 1 kHz (it
may be 1.5 dB quieter: the DSP's words end at 1). What the script doesn't give for a call, the tones for example, is counted.
Exit status 1 when nothing was found or a request's PMIC writes differ."""
import argparse
import copy
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools')]
import audio_scripts as a  # noqa: E402
sys.path[:0] = [str(ROOT / 'tools/re')]
from sgold import routes  # noqa: E402
import stock_volume  # noqa: E402

START = (25, 2)  # every "on" and "off" sends this command first
CLICK = (0x44, 0x46)


class Pmic:
    """The writes as they are compared: None for one that is left out."""

    def __init__(self, legacy, bias):
        self.legacy, self.bias = legacy, bias  # the microphone's supply in 07, else in 4D

    def norm(self, reg, value):
        if reg == (0x4D if self.legacy else 0x07) or reg in CLICK or reg == 0x42 and value & 8:
            return None
        if reg == (0x07 if self.legacy else 0x4D):
            was, self.bias = self.bias, bool(value & (0x10 if self.legacy else 0x40))
            return ('supply', self.bias) if was != self.bias else None
        if reg in (0x48, 0x4C):
            value &= (0xF0 if value & 0x80 else 0) | (0x0F if value & 8 else 0)
        return reg, value


def dsp(events):
    return [(e[1], e[2], () if e[1] == 41 else tuple(e[3])) for e in events if e[0] == 'dsp']


def note(command):
    return command[0] == 43 and command[2][0] == 0xFFF7


def candidates(script, headset=False):
    if not headset:
        for request in routes.REQUESTS:
            yield 'on', request
        yield 'off', routes.REQUESTS[0]
        for request in routes.REQUESTS:
            yield 'vol', request
        return
    for request in routes.RECORDS:
        yield 'on', request
        yield 'wide', request
    for request in routes.PLAYS:
        for step in routes.steps(script):
            yield 'on', routes.at_step(request, step)
            yield 'vol', routes.at_step(request, step)
    for request in routes.TONES:
        for level in routes.steps(script) if request['DL_Dest'] == 3 else (1, 2, 3, 4):
            yield 'on', routes.at_step(request, level)
    yield 'off', routes.RECORDS[0]
    yield 'off', routes.at_step(routes.PLAYS[0], 1)


def name(entry, request):
    if entry == 'off':
        return 'over'
    if request['AudioMode'] == 4:
        place = 'headset' if request['DL_Dest'] == 3 else 'loudspeaker' if request['MMiOpt'] == 2 else 'earpiece'
        return f'tone {place} {request["VolPlayer"]}'
    if 'VoiceMemo' in request:
        return f'record {"mono" if request["WiredAcc"] == 7 else "stereo"} {16 if entry == "wide" else 8} kHz'
    if 'WiredAcc' in request:
        return (f'{"volume" if entry == "vol" else "play"} {"mono" if request["WiredAcc"] == 7 else "stereo"} '
                f'{16 if request["SMPCM0"] == 3 else 32} kHz {request["VolPlayer"]}'
                f'{"" if request["ASP"] else " rings"}')
    return (f'{"route" if entry == "on" else "volume"} {"loudspeaker" if request["MMiOpt"] == 2 else "earpiece"} '
            f'{request["VolSpeech"]}{"" if request["MicMute"] else " muted"}')


VOLUMES = ('VolSpeech', 'VolPlayer')


def fixed(request):
    return {k: v for k, v in request.items() if k not in VOLUMES}


def widened(events):
    """The script's recording with the converter at 16 kHz."""
    out = []
    for e in events:
        if e[:2] == ('pmic', 0x59):
            e = (*e[:2], e[2] | 0x03, *e[3:])
        elif e[:2] == ('dsp', 0x25) and e[3][0] == 0x000C:
            words = list(e[3])
            words[4] = words[6] = 0x1020
            e = (*e[:3], words, *e[4:])
        out.append(e)
    return out


def alike(want, got, wide):
    if want == got:
        return True
    if not wide or want[:2] != got[:2] or want[0] != 0x2B or want[2][:2] != got[2][:2] or want[2][1] & 0xFF != 8:
        return False
    at = [f for f in stock_volume.FREQUENCIES if f <= 1000]
    off = [x - y for x, y in zip(stock_volume.response(list(got[2][2:]), 16000, at),
                                 stock_volume.response(list(want[2][2:]), 8000, at))]
    return max(off) - min(off) < 1 and -1.5 < min(off) and max(off) < 0.5


def requests(script, trace, headset=False):
    """[(time, entry, request, PMIC difference or None)] and the DSP commands that were none."""
    every = list(candidates(script, headset))
    commands = [(t, dsp([e])[0]) for t, e in trace if e[0] == 'dsp']
    writes = [(t, e[1], e[2]) for t, e in trace if e[0] == 'pmic']
    legacy = not any(r == 0x4D and v & 0x40 for _, r, v in writes)
    sim, found, others, i = a.Sim(script, [], vlpreg_legacy=legacy), [], 0, 0
    current = None
    while i < len(commands):
        best = None
        for entry, request in every:
            if entry == 'vol' and (not current or fixed(current) != fixed(request)):
                continue
            if (entry == 'vol') == (commands[i][1][:2] == START):
                continue
            trial = copy.copy(sim)
            trial.shadow, trial.counters = dict(sim.shadow), list(sim.counters)
            events = routes.run(script, [('on' if entry == 'wide' else entry, request)], trial)[0]
            if entry == 'wide':
                events = widened(events)
            want = dsp(events)
            got = [c for _, c in commands[i:i + len(want)]]
            if not want or len(got) != len(want) or best and len(want) < best[0][0] or \
                    not all(alike(w, g, entry == 'wide') for w, g in zip(want, got)):
                continue
            # A tone's first note may come before the route's last PMIC writes.
            begin, end = commands[i][0], next((t for t, c in commands[i + len(want):] if not note(c)), 1e9)
            bias = next((bool(v & (0x10 if legacy else 0x40)) for t, r, v in reversed(writes)
                         if r == (0x07 if legacy else 0x4D) and t < begin), False)
            ours, theirs = Pmic(legacy, bias), Pmic(legacy, bias)
            expected = [w for w in (ours.norm(*e[1:3]) for e in events if e[0] == 'pmic') if w]
            seen = [w for w in (theirs.norm(r, v) for t, r, v in writes if begin <= t < min(end, begin + 0.3)) if w]
            key = len(want), seen[:len(expected)] == expected
            if best is None or key > best[0]:
                best = key, entry, request, trial, begin, expected, seen
        if best is None:
            others += 1
            i += 1
            continue
        (n, same), entry, request, after, begin, want, got = best
        if not same and entry in ('vol', 'off') or entry == 'off' and not current:
            # Part of a route that isn't a call's.
            others += 1
            i += 1
            continue
        found.append((begin, entry, request, None if same else (want, got)))
        sim = after
        current = request if entry != 'off' else None
        i += n
    return found, others


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('fullflash')
    p.add_argument('trace')
    p.add_argument('--headset', action='store_true')
    p.add_argument('--phone', help='whose script it is; the dump\'s model without it')
    p.add_argument('--from', dest='start', type=float, default=0)
    p.add_argument('--to', dest='end', type=float, default=1e9)
    p.add_argument('-v', action='store_true', help='show the writes that differ')
    args = p.parse_args()
    phone = args.phone or routes.model(args.fullflash)
    script = a.phone_script(a.find_sgold_scripts(Path(args.fullflash).read_bytes()), routes.TYPES[phone])
    found, others = requests(script, a.read_trace(args.trace, args.start, args.end, sgold=True), args.headset)
    bad = 0
    for t, entry, request, wrong in found:
        print(f'{t:10.4f} {name(entry, request)}{": the PMIC writes differ" if wrong else ""}')
        if wrong:
            bad += 1
            if args.v:
                print('    script', wrong[0], '\n    trace ', wrong[1])
    print(f'{phone}: {len(found)} requests of {'the headset' if args.headset else 'a call'}, {bad} with other PMIC writes, {others} other DSP commands')
    return 1 if bad or not found else 0


if __name__ == '__main__':
    sys.exit(main())
