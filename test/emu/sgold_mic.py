#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The voice recorder's microphone on an emulated SGOLD phone, compared with that phone's own stock.

  test/emu/sgold_mic.py --board s66 [--phone cx65] [--base FULLFLASH] --name N [--no-build]

Installs the debug image on a copy of the phone's fullflash ($FW89_FULLFLASH_<PHONE> or --base), feeds
the microphone a tone and records 45 s with "fw89 mic", in which the light goes out and a key brings it
back. Every DSP command and PMIC write that FW89 made for it must be the one that the phone's audio
routing script, the one of its mobile type, gives for its voice recorder (tools/re/stock_microphone.py),
with its EELITE's calibration, in the script's order, but for what doc/hw/sgold-s66-dsp.md "The
microphone" names and this prints. The light keeps the microphone's supply on. No frame may be late or
lost, and the recording must hold the tone.

Not tested here: PMIC transfers that fail and a DSP that doesn't answer or stops sending frames, which the
emulator can't do (host tests platform.test_sgold_light_*, platform.test_sgold_mic, audiod.out_sgold),
and the sound of FW89's own filters beyond their response."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from sgold_shell import Console, dsp_started, EMU, ROOT, require, run, wait
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/re'), str(ROOT / 'tools/emu')]
import audio_scripts  # noqa: E402
import emu  # noqa: E402
import stock_microphone  # noqa: E402
import stock_volume  # noqa: E402
from stock_volume import response  # noqa: E402
from tools.boardgen import boardgen, r65_stock  # noqa: E402
from tools.sgold.full import package  # noqa: E402

TONE = 1000
WRITE = re.compile(r'\[\s*([\d.]+)\] \[(DSP|PMIC)\]\s+WRITE\[\d\] ([0-9A-F]{2,8}): ([0-9A-F]+)')
PIPES = {2: 0xF6001042, 4: 0xF600107A}  # a command's words, behind them an older one's
COM_SET, COM_CLR = 0xF600001C, 0xF6000020


def accesses(trace):
    """The DSP commands (time, 'dsp', command, words) and PMIC writes (time, 'pmic', register, value)."""
    out, ram = [], {}
    for line in trace.read_text(errors='replace').splitlines():
        m = WRITE.match(line)
        if not m:
            continue
        t, address, value = float(m[1]), int(m[3], 16), int(m[4], 16)
        if m[2] == 'PMIC':
            out.append((t, 'pmic', address, value))
        elif address == COM_SET and value in PIPES:
            at, words = PIPES[value], []
            while at in ram:
                words.append(ram.pop(at))
                at += 2
            if words:
                out.append((t, 'dsp', words[0], words[1:]))
        elif address == COM_CLR:
            out.append((t, 'flag', value, None))
        elif 0xF6001042 <= address < 0xF6001100:
            ram[address] = value
    return out


def supply_in_07(identification):
    """Whether the microphone's supply is bit 4 of 07, not bit 6 of 4D (PASIC_SetVoltage, S66 A1006D40)."""
    kind, revision = identification & 0x87, identification >> 3 & 15
    return kind == 0x84 and revision in (9, 15) or kind == 0x04 and revision < 3


def compare(what, mine, script, own_filter, calibration):
    """FW89's writes against the script's, each interface in its order; the differences that are meant."""
    problems = []
    # The trace has a write once that repeats the one before it (48 and 4C, twice off).
    pmic = [(r, v) for _, kind, r, v in mine if kind == 'pmic']
    stock = [(e[1], e[2]) for e in script if e[0] == 'pmic']
    stock = [e for i, e in enumerate(stock) if not i or e != stock[i - 1]]
    if pmic != stock:
        problems.append(f'PMIC\n  FW89  {show(pmic)}\n  stock {show(stock)}')
    # 28 and 2A stop calls' speech and the synth: only the newer scripts send them.
    dsp = [(c, w) for _, kind, c, w in mine if kind == 'dsp']
    # The simulator gives the script's default for the calibration.
    stock = [(e[1], calibration if e[1] == 0x29 else e[3]) for e in script if e[0] == 'dsp']
    for c, want in ((0x28, [0, 0, 5, 1]), (0x2A, [1])):
        extra = [i for i, d in enumerate(dsp) if d[0] == c and d[1][:len(want)] == want]
        if (c, want) not in stock:
            require(len(extra) == 1 and extra[0] < 3, f'{what}: {len(extra)} times {c:02X} {hexes(want)}')
            print(f"mic: {what}: {c:02X} {hexes(want)} in the reset, which this phone's script leaves out")
            del dsp[extra[0]]
    if len(dsp) != len(stock):
        problems.append(f'{len(dsp)} DSP commands, {len(stock)} in the script')
    for (c, words), (want_c, want) in zip(dsp, stock):
        if c == want_c == 0x2B and want[1] & 0x7F == 0x08 and own_filter and words[:2] == want[:2]:
            off = [a - b for a, b in zip(response(words[2:], 8000), response(want[2:], 8000))]
            if max(map(abs, off)) > stock_microphone.SLACK:
                problems.append(f'the filter is {max(off, key=abs):+.1f} dB off')
        elif (c, words[:len(want)]) != (want_c, want):
            problems.append(f'DSP {c:02X} {hexes(words)}, stock {want_c:02X} {hexes(want)}')
    return [f'{what}: {p}' for p in problems]


def hexes(words):
    return ' '.join(f'{w:04X}' for w in words)


def show(pairs):
    return ' '.join(f'{r:02X}={v:02X}' for r, v in pairs)


def check_light(mine, legacy_supply):
    """The light's writes in the recording: off, then on, each with the microphone's supply as it is."""
    supply = [v for _, kind, r, v in mine if (kind, r) == ('pmic', 0x07)]
    want = [v | (0x10 if legacy_supply else 0) for v in (0x09, 0x0D)]
    require(supply == want, f'register 07 in the recording: {hexes(supply)}, not {hexes(want)}')
    others = {r for _, kind, r, _ in mine if kind == 'pmic'} - {0x07, 0x0C, 0x12, 0x13, 0x14}
    require(not others, f'the light wrote {hexes(sorted(others))}')


def check_trace(trace, base, board, legacy_supply):
    all_of = accesses(trace)
    start = next(i for i, a in enumerate(all_of) if a[1:3] == ('dsp', 0x19) and a[3][0] & 0x0100)
    stop = next(i for i in range(start + 1, len(all_of)) if all_of[i][1:] == ('dsp', 0x19, [0]))
    first = max(i for i in range(start) if all_of[i][1:3] == ('dsp', 0x19))
    data = base.read_bytes()
    script = audio_scripts.phone_script(audio_scripts.find_sgold_scripts(data), boardgen.R65[board][1])
    require(script, "no routing script of the phone's type in the dump")
    calibration = stock_volume.calibration(script, data)
    on, off = stock_microphone.requests(script, legacy_supply)
    # The recorder's mode is the caller's (0 in the stock, 7 in FW89); the script stores the other words.
    want = [0x7100, *next(e[3] for e in on if e[:3] == ('note', 'store', 'DSetVmPar'))]
    require(all_of[start][3] == want, f'start {hexes(all_of[start][3])}, not {hexes(want)}')
    end = next(i for i in range(stop + 1, len(all_of))
               if all_of[i][1:3] == ('pmic', 0x07 if legacy_supply else 0x4D) and
               all(a[1:3] != ('pmic', 0x55) for a in all_of[i + 1:i + 20]) and
               any(a[1:3] == ('pmic', 0x55) for a in all_of[stop:i])) + 1
    fitted = r65_stock.microphone_filter(board) is not None
    problems = compare('on', all_of[first:start], on, fitted, calibration) + \
        compare('off', all_of[stop + 1:end], off, fitted, calibration)
    frames = [a[0] for a in all_of[start:stop] if a[1:3] == ('flag', 0x4000)]
    steps = [b - a for a, b in zip(frames, frames[1:])]
    print(f'mic: {len(frames)} frames, the first {1000 * (frames[0] - all_of[start][0]):.1f} ms after the '
          f'start, {1000 * min(steps):.1f} to {1000 * max(steps):.1f} ms apart')
    require(max(steps) < .03, 'a frame is missing')
    require(not problems, '\n'.join(problems))
    check_light(all_of[start:stop], legacy_supply)
    print(f'mic: every command and PMIC write as the script of type {script.type} has them, 29 '
          f'{hexes(calibration)}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], default='s66')
    parser.add_argument('--phone', default='s66')
    parser.add_argument('--base', type=Path)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    base = a.base or os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base:
        print(f'skipped: FW89_FULLFLASH_{a.phone.upper()} not set')
        sys.exit(77)
    base = Path(base)
    device = f'siemens-{boardgen.R65_BSP.get(a.phone, a.phone)}' + ('' if a.phone in ('cx75', 'm75') else '+mic')
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash, mic = Path(directory) / 'flash.bin', Path(directory) / 'mic.wav'
        package(a.phone, base.read_bytes(), image.read_bytes(), flash)
        feed = subprocess.Popen([sys.executable, str(ROOT / 'tools/emu/micfeed.py'), str(mic), '--rate',
                                 '16000', '--freq', str(TONE), '--level', '-12'])
        try:
            run(*EMU, 'start', a.name, '--device', device, '--flash', flash, '--rw', '--serial', '--sim', 'none', '--gsm', 'off', '--mic', mic, '--trace-io', 'DSP,PMIC,GPIO,CGU',
                '--trace-time')
            con = Console(a.name)
            wait(con, r'fw89_main: ui 0', timeout=90)
            require(re.search(dsp_started(a.phone, image.read_bytes()), con.text(), re.M),
                    "not the DSP stream of this phone's stock")
            mark = len(con.text())
            emu.serial_send(a.name, b'fw89 mic 45 16000\r')
            wait(con, r'light: off|powerd: screen off', mark, 60)
            run(*EMU, 'key', a.name, 'f2')
            wait(con, r'mic: (PASS|FAIL)', mark, 120)
            wait(con, r'microphone: \d+ frames.*', mark)
            text = con.text()[mark:]
            print(text)
            emu.serial_send(a.name, b'fw89 stack\r')
            wait(con, r'fw89: stack \d+ of \d+', mark)
        finally:
            feed.kill()
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    require('mic: PASS' in text, 'the capture failed')
    require(re.search(r'microphone: \d+ frames, 0 late, 0 lost', text), 'frames late or lost')
    peak, tone = map(int, re.search(r'peak (\d+), rms \d+, (\d+) Hz', text).groups())
    require(peak > 1000 and abs(tone - TONE) < 20, f'{TONE} Hz fed, {tone} Hz at {peak} recorded')
    require('stack high' not in con.text(), 'over 3/4 of a stack used')
    pmic = int(re.search(r'microphone on ok=1 id=([0-9a-f]{2})', text)[1], 16)
    check_trace(con.log.parent / 'trace.log', base, a.phone, supply_in_07(pmic))
    print(f'PASS {a.phone}: microphone')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration) as exc:
        sys.exit(f'FAIL {exc!r}')
