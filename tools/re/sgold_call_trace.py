#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Which requests of the routing script a SGOLD phone made for a call, from an emulator trace of the stock
or of FW89 (doc/hw/audio-scripts.md "SGOLD", "A call").

    sgold_call_trace.py FULLFLASH TRACE [--phone NAME] [--from S] [--to S] [-v]

TRACE is the trace.log of `--trace-io DSP,PMIC --trace-time`. Every "on", volume change and "off" of a
call (tools/sgold/routes.py REQUESTS) that the phone's own script gives is looked for in it; a request
is found when all its DSP commands are there in order without anything in between, and all its PMIC
writes. Left out of the comparison: the key click, the calibration of command 41, which is the
phone's own, the source of an amplifier path that is off (it stays from what was on before), and the
light's part of PMIC 07. What the script doesn't give for a call, the tones for example, is counted.
Exit status 1 when nothing was found or a request's PMIC writes differ."""
import argparse
import copy
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools')]
import audio_scripts as a  # noqa: E402
from sgold import routes  # noqa: E402

START = (25, 2)  # every "on" and "off" sends this command first
CLICK = (0x44, 0x46)


class Pmic:
    """The writes as they are compared: None for one that is left out."""

    def __init__(self, legacy, bias):
        self.legacy, self.bias = legacy, bias  # the microphone's supply in 07, else in 4D

    def norm(self, reg, value):
        if reg == 0x07 and not self.legacy or reg in CLICK or reg == 0x42 and value & 8:
            return None
        if reg == (0x07 if self.legacy else 0x4D):
            was, self.bias = self.bias, bool(value & (0x10 if self.legacy else 0x40))
            return ('supply', self.bias) if was != self.bias or reg == 0x4D else None
        if reg in (0x48, 0x4C):
            value &= (0xF0 if value & 0x80 else 0) | (0x0F if value & 8 else 0)
        return reg, value


def dsp(events):
    return [(e[1], e[2], () if e[1] == 41 else tuple(e[3])) for e in events if e[0] == 'dsp']


def candidates():
    for request in routes.REQUESTS:
        yield 'on', request
    yield 'off', routes.REQUESTS[0]
    for request in routes.REQUESTS:
        yield 'vol', request


def name(entry, request):
    if entry == 'off':
        return 'over'
    return (f'{"route" if entry == "on" else "volume"} {"loudspeaker" if request["MMiOpt"] == 2 else "earpiece"} '
            f'{request["VolSpeech"]}{"" if request["MicMute"] else " muted"}')


def requests(script, trace):
    """[(time, entry, request, PMIC difference or None)] and the DSP commands that were none."""
    commands = [(t, dsp([e])[0]) for t, e in trace if e[0] == 'dsp']
    writes = [(t, e[1], e[2]) for t, e in trace if e[0] == 'pmic']
    legacy = not any(r == 0x4D and v & 0x40 for _, r, v in writes)
    sim, found, others, i = a.Sim(script, [], vlpreg_legacy=legacy), [], 0, 0
    current = None
    while i < len(commands):
        best = None
        for entry, request in candidates():
            if entry == 'vol' and (not current or (current['MMiOpt'], current['MicMute']) !=
                                   (request['MMiOpt'], request['MicMute'])):
                continue
            if (entry == 'vol') == (commands[i][1][:2] == START):
                continue
            trial = copy.copy(sim)
            trial.shadow, trial.counters = dict(sim.shadow), list(sim.counters)
            events = routes.run(script, [(entry, request)], trial)[0]
            want = dsp(events)
            if want and [c for _, c in commands[i:i + len(want)]] == want and (best is None or len(want) > best[0]):
                best = len(want), entry, request, events, trial
        if best is None:
            others += 1
            i += 1
            continue
        n, entry, request, events, after = best
        begin, end = commands[i][0], commands[i + n][0] if i + n < len(commands) else 1e9
        bias = next((bool(v & (0x10 if legacy else 0x40)) for t, r, v in reversed(writes)
                     if r == (0x07 if legacy else 0x4D) and t < begin), False)
        ours, theirs = Pmic(legacy, bias), Pmic(legacy, bias)
        want = [w for w in (ours.norm(*e[1:3]) for e in events if e[0] == 'pmic') if w]
        got = [w for w in (theirs.norm(r, v) for t, r, v in writes if begin <= t < min(end, begin + 0.3)) if w]
        same = got[:len(want)] == want
        if not same and entry != 'on' or entry == 'off' and not current:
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
    p.add_argument('--phone', help='whose script it is; the dump\'s model without it')
    p.add_argument('--from', dest='start', type=float, default=0)
    p.add_argument('--to', dest='end', type=float, default=1e9)
    p.add_argument('-v', action='store_true', help='show the writes that differ')
    args = p.parse_args()
    phone = args.phone or routes.model(args.fullflash)
    script = a.phone_script(a.find_sgold_scripts(Path(args.fullflash).read_bytes()), routes.TYPES[phone])
    found, others = requests(script, a.read_trace(args.trace, args.start, args.end, sgold=True))
    bad = 0
    for t, entry, request, wrong in found:
        print(f'{t:10.4f} {name(entry, request)}{": the PMIC writes differ" if wrong else ""}')
        if wrong:
            bad += 1
            if args.v:
                print('    script', wrong[0], '\n    trace ', wrong[1])
    print(f'{phone}: {len(found)} requests of a call, {bad} with other PMIC writes, {others} other DSP commands')
    return 1 if bad or not found else 0


if __name__ == '__main__':
    sys.exit(main())
