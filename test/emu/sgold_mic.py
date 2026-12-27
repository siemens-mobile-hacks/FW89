#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The voice recorder's microphone on an emulated SGOLD phone, compared with that phone's own stock.

  test/emu/sgold_mic.py --board s66 [--phone cx65] [--base FULLFLASH] --name N [--no-build]

Installs the debug image on a copy of the phone's fullflash ($FW89_FULLFLASH_<PHONE> or --base), feeds
the microphone a tone and records with "fw89 mic": 45 s at 16 kHz, in which the light goes out and a key
brings it back, 5 s at 8 kHz, and 5 s in which FW89's PCM recorder is mute, so that the mask ROM's AMR
recorder takes over. Every DSP command and PMIC write that FW89 made for them must be the one that the
phone's audio routing script, the one of its mobile type, gives for its voice recorder
(tools/re/stock_microphone.py), with its EELITE's calibration, in the script's order, but for the
recorder's own commands, 16 kHz's words and what else doc/hw/sgold-s66-dsp.md "The microphone" names
and this prints. The light keeps the microphone's supply on. No frame may be late or lost, and each
recording must hold the tone.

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


def wide_script(script):
    """The script's recorder with the converter and its line at 16 kHz, which no stock asks for."""
    out = []
    for e in script:
        if e[:2] == ('pmic', 0x59):
            e = (*e[:2], 0x03, *e[3:])
        elif e[:2] == ('dsp', 0x25) and e[3][0] == 0x000C:  # the reset's stays, also in the stock's player
            words = list(e[3])
            require(words[4] == words[6] == 0x1010, f'command 25 {hexes(words)}')
            words[4] = words[6] = 0x1020
            e = (*e[:3], words, *e[4:])
        out.append(e)
    return out


def compare(what, mine, script, own_filter, calibration, wide=False):
    """FW89's writes against the script's, each interface in its order; the differences that are meant."""
    problems = []
    # A write that repeats the one before it (48 and 4C, twice off) is mostly once in the trace.
    pmic = [(r, v) for _, kind, r, v in mine if kind == 'pmic']
    stock = [(e[1], e[2]) for e in script if e[0] == 'pmic']
    pmic, stock = ([e for i, e in enumerate(x) if not i or e != x[i - 1]] for x in (pmic, stock))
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
        if c == want_c == 0x2B and want[1] & 0x7F == 0x08 and (own_filter or wide) and words[:2] == want[:2]:
            # The two rates' bilinear transforms part above 1 kHz.
            at = [f for f in stock_volume.FREQUENCIES if not wide or f <= 1000]
            off = [a - b for a, b in zip(response(words[2:], 16000 if wide else 8000, at),
                                         response(want[2:], 8000, at))]
            if max(map(abs, off)) > stock_microphone.SLACK + (.3 if wide else 0):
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
    others -= {0x06, 0x0A}  # the SIM's supply: telephony looks for a card
    require(not others, f'the light wrote {hexes(sorted(others))}')


PCM, AMR = 0x0010, 0x7100  # command 19's mode
LOAD, UNHOOK = [0x21, 0x22, 0x23, 0x20], [0x20]  # FW89's recorder into the DSP and out


def check_trace(trace, base, board, legacy_supply):
    everything = accesses(trace)
    starts = [i for i, a in enumerate(everything) if a[1:3] == ('dsp', 0x19) and a[3][0]]
    # The mute one's second start is the mask ROM's recorder.
    recordings = ((PCM, True, True), (PCM, False, False), (PCM, True, False), (AMR, False, False))
    modes = [everything[i][3][0] for i in starts]
    require(modes == [r[0] for r in recordings], f'recorders {hexes(modes)}')
    for earlier, (start, (mode, wide, light)) in enumerate(zip(starts, recordings)):
        check_recording(everything, start, mode, wide, light, base, board, legacy_supply, earlier)


def own_commands(all_of):
    return [a[2] for a in all_of if a[1] == 'dsp' and 0x20 <= a[2] <= 0x23]


def check_recording(all_of, start, mode, wide, light, base, board, legacy_supply, earlier):
    what = f'{"PCM" if mode == PCM else "AMR"} at {16 if wide else 8} kHz'
    stop = next(i for i in range(start + 1, len(all_of)) if all_of[i][1:] == ('dsp', 0x19, [0]))
    first = max(i for i in range(start) if all_of[i][1:3] == ('dsp', 0x19))
    data = base.read_bytes()
    script = audio_scripts.phone_script(audio_scripts.find_sgold_scripts(data), boardgen.R65[board][1])
    require(script, "no routing script of the phone's type in the dump")
    calibration = stock_volume.calibration(script, data)
    on, off = stock_microphone.requests(script, legacy_supply, earlier)
    if wide:
        on = wide_script(on)
        # The stop takes the converter back to 8 kHz.
        at = max(i for i, e in enumerate(off) if e[:2] == ('pmic', 0x55)) + 1
        off = [*off[:at], ('pmic', 0x59, 0x00), *off[at:]]
    # The AMR recorder's mode is the caller's (0 in the stock, 7 in FW89); the script stores the other words.
    want = [mode, *next(e[3] for e in on if e[:3] == ('note', 'store', 'DSetVmPar'))]
    require(all_of[start][3] == want, f'start {hexes(all_of[start][3])}, not {hexes(want)}')
    end = next(i for i in range(stop + 1, len(all_of))
               if all_of[i][1:3] == ('pmic', 0x07 if legacy_supply else 0x4D) and
               all(a[1:3] != ('pmic', 0x55) for a in all_of[i + 1:i + 20]) and
               any(a[1:3] == ('pmic', 0x55) for a in all_of[stop:i])) + 1
    fitted = r65_stock.microphone_filter(board) is not None
    own = own_commands(all_of[first:start]), own_commands(all_of[stop:end])
    frames = [a[0] for a in all_of[start:stop] if a[1:3] == ('flag', 0x4000)]  # the mute one has none
    want_own = ([], []) if mode == AMR else (LOAD, UNHOOK) if frames else (LOAD[:3], [])
    require(own == want_own, f'{what}: own commands {own}')
    all_of = [a if a[1] != 'dsp' or not 0x20 <= a[2] <= 0x23 else (a[0], 'own', a[2], a[3]) for a in all_of]
    problems = compare('on', all_of[first:start], on, fitted, calibration, wide) + \
        compare('off', all_of[stop + 1:end], off, fitted, calibration)
    require(not problems, what + ': ' + '\n'.join(problems))
    print(f'mic: {what}: every command and PMIC write as the script of type {script.type} has them, 29 '
          f'{hexes(calibration)}')
    steps = [b - a for a, b in zip(frames, frames[1:])]
    if not frames:
        return
    print(f'mic: {what}: {len(frames)} frames, the first {1000 * (frames[0] - all_of[start][0]):.1f} ms after the '
          f'start, {1000 * min(steps):.1f} to {1000 * max(steps):.1f} ms apart')
    require(max(steps) < (.015 if wide else .03), 'a frame is missing')
    if light:
        check_light(all_of[start:stop], legacy_supply)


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
            for line in ('fw89 mic 5 8000', 'fw89 mic 5 16000 mute'):
                at = len(con.text())
                emu.serial_send(a.name, line.encode() + b'\r')
                wait(con, r'mic: (PASS|FAIL)', at, 60)
            text = con.text()[mark:]
            print(text)
            emu.serial_send(a.name, b'fw89 stack\r')
            wait(con, r'fw89: stack \d+ of \d+', mark)
        finally:
            feed.kill()
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    require(text.count('mic: PASS') == 3 and 'mic: FAIL' not in text, 'a capture failed')
    ran = re.findall(r'microphone: (\w+ \d+) Hz, \d+ frames, 0 late, 0 lost', text)
    require(ran == ['PCM 16000', 'PCM 8000', 'PCM 16000', 'AMR 8000'], f'not without a loss: {ran}')
    require(re.search(r'no PCM frame in \d+ ms, recording AMR', text), "nothing told of the AMR recorder's turn")
    require(re.search(r's66 microphone at 1[56]\d\d\d Hz', text), 'not at 16 kHz')
    above = re.search(r's66 microphone above 4 kHz (-?\d+) dB, steps (\d+):', text)
    require(above and int(above[1]) < -20 and 40 < int(above[2]) < 60, f'{above and above[0]}: a 1 kHz tone')
    for peak, tone in re.findall(r'peak (\d+), rms \d+, (\d+) Hz', text):
        require(int(peak) > 1000 and abs(int(tone) - TONE) < 20, f'{TONE} Hz fed, {tone} Hz at {peak} recorded')
    require('stack high' not in con.text(), 'over 3/4 of a stack used')
    pmic = int(re.search(r'microphone on ok=1 id=([0-9a-f]{2})', text)[1], 16)
    check_trace(con.log.parent / 'trace.log', base, a.phone, supply_in_07(pmic))
    print(f'PASS {a.phone}: microphone')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration) as exc:
        sys.exit(f'FAIL {exc!r}')
