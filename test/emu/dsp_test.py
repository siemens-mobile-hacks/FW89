#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the DSP manager and PCM output (doc/dsp-manager.md).

For one board: builds FW89's image, makes a flash from the user's fullflash and runs
  - tone: "fw89 tone 440 3" captured as WAV: 440 Hz +-1 %, 3 s +-50 ms, no dropout over 5 ms
    (tools/emu/audio.py tone_spans); "fw89 dsp-info" shows the accepted stream and no pipe
    errors. EL71 only: two more tones at steps 8 and 10, whose levels must differ by the
    documented 3 dB per step (6 dB) within 1 dB, and the loudspeaker route in the PMIC trace;
  - headset (EL71): boots with --accessory headset-stereo, which takes the serial console, and
    holds the play/pause key (on the EL71 the front key [2,6], the bsp's MUSIC, F5): the debug
    build then plays the tone on the headset. The PMIC trace must show SWITCH_MUX_5 = 0x0C,
    STEREO_CONTROL = 0x22 and GAIN_7_8 = 0x80 | gain of the default step, and the WAV the 3 s
    tone;
  - corrupted: one byte of the image's own DSP stream changed in a copy of the flash (the image's
    SHA-256 resealed): the boot log must refuse it ("dsp: refused: stream sha256 ... is not
    accepted"), and the debug console must still answer (dsp-info with the error, tone failing
    cleanly).
Every run's flash has every other copy of the stream zeroed (the image's embedded stock
resources; flash map 5 has no stock region): the DSP boots from the copy the image carries (D12,
tools/dsp_bundle.py) and never from the phone's flash.
The S75 runs the tone (without the volume part) and the corrupted check only (D11). Every
instance is stopped.

  test/emu/dsp_test.py --board el71|s75 [--name N] [--no-build] [--only tone|headset|corrupted]
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
import audio  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools'))
import dsp_bundle  # noqa: E402
sys.path.insert(0, str(ROOT / 'test/emu'))
import data_image  # noqa: E402
from key_log import qemu_keys  # noqa: E402
import emu  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

PMIC_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[PMIC\] WRITE\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')
FLASH_BASE = 0xA0000000
IMAGE = 0x80000  # the fw region, where the image starts
FREQ, SECONDS = 440, 3.0
# Default step and its PMIC gain codes (the EL71 script's, doc/hw/dsp-audio-el71.md facts 38-39).
EL71_STEP, EL71_SPEAKER_GAIN, EL71_HEADSET_GAIN = 10, 0x08, 0x1D
VOLUME_STEPS, VOLUME_DB = (8, 10), 6.0
EDGE_MAX_S = 0.1  # shorter spans are the edge of a stream's stop, not tones (check_tones)


def play_pause_key(board):
    """The key with boards/BOARD.toml's play_pause role, by the emulator's name for its contact."""
    roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
    return qemu_keys(board, {'play_pause': roles['play_pause']})['play_pause']


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def serial(name, cmd, expect, timeout=60):
    return emu_ok('serial', name, '--send', cmd + r'\r', '--expect', expect, '--timeout', timeout)


def pmic_writes(rundir):
    trace = (rundir / 'trace.log').read_text(errors='replace').splitlines()
    return [(float(m.group(1)), int(m.group(2), 16), int(m.group(3), 16))
            for m in map(PMIC_WRITE.match, trace) if m]


def check_tones(wav, count, failures, label):
    """The first COUNT tones in the capture; each checked for frequency and dropouts."""
    if not wav.is_file():
        failures.append(f'{label}: no audio captured in {wav.name}')
        return []
    rate, x = audio.read_wav(wav)
    # The WAV holds only what the PCM stream played, so consecutive tones are apart by the
    # silence the firmware pads them with: 15 to 45 ms, by the phase of the PCM blocks when the
    # command came. Split at 10 ms, above the 5 ms dropout limit.
    spans = audio.tone_spans(x, rate, FREQ, split_ms=10.0)
    # After a tone the stream plays on silence until it stops, and the output drifts by up to
    # about -29 dBFS of DC meanwhile, longer the later the next command comes (host load): the
    # step to the capture's zeros at the stop is then a span of a step or two. The tones are 1 s
    # or longer.
    edges = [s for s in spans if s.end - s.start < EDGE_MAX_S]
    spans = [s for s in spans if s.end - s.start >= EDGE_MAX_S]
    for s in edges:
        print(f'{label}: a stop edge at {s.start:.3f} s, not a tone ({s.level_db:.1f} dBFS)',
              flush=True)
    if len(spans) < count:
        failures.append(f'{label}: {len(spans)} tones in the WAV, expected {count}')
        return spans
    for i, s in enumerate(spans[:count]):
        part = audio.mono(x)[int(s.start * rate):int(s.end * rate)]
        f = audio.dominant_frequency(part, rate)
        longest = max((g[1] for g in s.gaps), default=0.0)
        print(f'{label} tone {i + 1}: {f:.1f} Hz, {s.end - s.start:.3f} s from {s.start:.3f} s, '
              f'{s.level_db:.1f} dBFS, {len(s.gaps)} dropouts, longest {longest:.1f} ms',
              flush=True)
        if abs(f - FREQ) > FREQ * 0.01:
            failures.append(f'{label} tone {i + 1}: {f:.1f} Hz, expected {FREQ} Hz +-1 %')
        if longest > 5:
            failures.append(f'{label} tone {i + 1}: dropout of {longest:.1f} ms')
    return spans


def check_order(writes, expected, failures, label):
    """EXPECTED (reg, value) pairs appear in this order among the PMIC writes."""
    at = 0
    for reg, val in expected:
        while at < len(writes) and (writes[at][1], writes[at][2]) != (reg, val):
            at += 1
        if at == len(writes):
            failures.append(f'{label}: no PMIC write {reg:02X} = {val:02X} in order')
            return
        at += 1
    print(f'{label}: PMIC ' + ', '.join(f'{r:02X}={v:02X}' for r, v in expected), flush=True)


def start(name, flash, board, *extra):
    run(EMU + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
               '--wav', '--trace-io', 'PMIC', '--trace-time', *extra])


def info_ok(text, failures, label):
    m = re.search(r'dsp-info: state=(-?\d+) mask=0x([0-9a-f]+)', text)
    if not m or m.group(1) != '0' or m.group(2) != '0801':
        failures.append(f'{label}: dsp-info shows no running 0801 DSP')
    if 'accepted=1' not in text:
        failures.append(f'{label}: stream hash not accepted')
    for p, rej, tmo in re.findall(r'dsp-info: pipe(\d) sent=\d+ rejected=(\d+) timeouts=(\d+)',
                                  text):
        if int(tmo):
            failures.append(f'{label}: pipe {p}: {tmo} timeouts')
    m = re.search(r'dsp-info: pcm blocks=(\d+) requests=(\d+) underruns=(\d+)', text)
    if m:
        print(f'{label}: pcm blocks {m.group(1)}, requests {m.group(2)}, underruns {m.group(3)}',
              flush=True)


def check_tone(a, out, flash, failures):
    name = a.name or f'dsp-test-{a.board}'
    rundir = ROOT / 'build/run' / name
    volume = a.board == 'el71'
    start(name, flash, a.board)
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: dsp -?\d+', '--timeout', 90):
            failures.append('tone: no "fw89_main: dsp" line')
            return
        done = r'tone: (done|FAIL)[^\r\n]*\r?\n'
        if not serial(name, f'fw89 tone {FREQ} {SECONDS:g}', done):
            failures.append('tone: no "tone: done"')
        if volume:
            for step in VOLUME_STEPS:
                if not serial(name, f'fw89 tone {FREQ} 1 {step}', done):
                    failures.append(f'tone: no "tone: done" at step {step}')
        serial(name, 'fw89 dsp-info', r'dsp-info: pcm[^\r\n]*\r?\n', 10)
    finally:
        emu_ok('stop', name)
    text = (rundir / 'serial.log').read_text(errors='replace')
    for line in text.splitlines():
        if line.startswith('tone: FAIL') or line.startswith('dsp: refused'):
            failures.append(line.strip())
    m = re.search(r'dsp: booted [^\r\n]*', text)
    print(m.group(0) if m else 'no "dsp: booted" line', flush=True)
    info_ok(text, failures, 'tone')
    spans = check_tones(rundir / 'audio.wav', 3 if volume else 1, failures, 'tone')
    if spans:
        d = spans[0].end - spans[0].start
        if abs(d - SECONDS) > 0.05:
            failures.append(f'tone: {d:.3f} s, expected {SECONDS:g} s +-50 ms')
    if volume and len(spans) >= 3:
        diff = spans[2].level_db - spans[1].level_db
        print(f'volume: step {VOLUME_STEPS[0]} {spans[1].level_db:.2f} dBFS, step '
              f'{VOLUME_STEPS[1]} {spans[2].level_db:.2f} dBFS, {diff:.2f} dB '
              f'(documented {VOLUME_DB:.1f} dB)', flush=True)
        if abs(diff - VOLUME_DB) > 1:
            failures.append(f'volume: {diff:.2f} dB between steps, expected {VOLUME_DB} +-1')
        check_order(pmic_writes(rundir), [(0x4F, 0x03), (0x42, 0x02),
                                          (0x50, 0x80 | EL71_SPEAKER_GAIN)], failures, 'speaker')


def check_headset(a, out, flash, failures):
    name = (a.name or f'dsp-test-{a.board}') + '-hs'
    rundir = ROOT / 'build/run' / name
    start(name, flash, a.board, '--accessory', 'headset-stereo')
    try:
        # No console: dsp_init's last step, the PMIC's audio modes (SUPPLY_MODE), shows it ran.
        deadline = emu.PhoneDeadline(name, 90)
        while not deadline.expired():
            if any(reg == 0x0A for _, reg, _ in pmic_writes(rundir)):
                break
            emu.phone_sleep(name, 1)
        else:
            failures.append('headset: no PMIC audio mode write (DSP not started?)')
            return
        emu.phone_sleep(name, 2)
        emu_ok('key', name, play_pause_key(a.board) + ':1000')
        deadline = emu.PhoneDeadline(name, 30)
        while not deadline.expired():
            writes = pmic_writes(rundir)
            if any(reg == 0x55 and val == 0x0C for _, reg, val in writes) and \
                    writes[-1][1:] == (0x4D, 0x00):
                break
            emu.phone_sleep(name, 1)
    finally:
        emu_ok('stop', name)
    check_order(pmic_writes(rundir), [(0x55, 0x0C), (0x43, 0x22),
                                      (0x53, 0x80 | EL71_HEADSET_GAIN), (0x53, 0xB9)],
                failures, 'headset')
    spans = check_tones(rundir / 'audio.wav', 1, failures, 'headset')
    if spans and abs(spans[0].end - spans[0].start - SECONDS) > 0.05:
        failures.append(f'headset: {spans[0].end - spans[0].start:.3f} s, expected {SECONDS:g} s')


def bundled(data, board):
    """(offset, length) of the stream the image carries (tools/dsp_bundle.py) in the flash."""
    tag = dsp_bundle.marker(board)
    at = data.find(tag, IMAGE)
    if at < 0 or data.find(tag, at + 1) >= 0:
        sys.exit(f'dsp_test: no single bundled DSP stream in the image ({tag!r})')
    stream = dsp_bundle.chain(data, at + len(tag))
    if not stream:
        sys.exit('dsp_test: the bundled DSP stream is malformed')
    return at + len(tag), len(stream)


def reseal(data):
    """The image's SHA-256 after a change inside it, so only the DSP's own check sees it."""
    size = struct.unpack_from('<I', data, IMAGE + 0x5c)[0]
    data[IMAGE + 0x64:IMAGE + 0x84] = bytes(32)
    data[IMAGE + 0x64:IMAGE + 0x84] = hashlib.sha256(data[IMAGE:IMAGE + size]).digest()


def strip_streams(flash, board):
    """Zeroes every copy of the stream in the flash but the image's own: the image's embedded
    stock resources, so the DSP can boot only from the bundled
    copy (D12)."""
    data = bytearray(flash.read_bytes())
    at, length = bundled(data, board)
    stream = bytes(data[at:at + length])
    zeroed = []
    pos = data.find(stream)
    while pos >= 0:
        if pos != at:
            data[pos:pos + length] = bytes(length)
            zeroed.append(f'0x{pos + FLASH_BASE:08X}')
        pos = data.find(stream, pos + 1)
    if not zeroed:
        sys.exit('dsp_test: no copy of the stream outside the bundled one to zero (embedded resources?)')
    reseal(data)
    flash.write_bytes(data)
    print(f'stripped: the stream zeroed at {", ".join(zeroed)}; the image\'s own at '
          f'0x{at + FLASH_BASE:08X}', flush=True)


def corrupt(flash, out, board):
    data = bytearray(flash.read_bytes())
    at, length = bundled(data, board)
    at += length // 2
    data[at] ^= 0x01
    reseal(data)
    out.write_bytes(data)
    print(f'corrupted: flipped bit 0 of the bundled stream byte at 0x{at + FLASH_BASE:08X}',
          flush=True)


def check_corrupted(a, out, flash, failures):
    name = (a.name or f'dsp-test-{a.board}') + '-bad'
    rundir = ROOT / 'build/run' / name
    bad = out / 'flash-test-dsp-bad.bin'
    corrupt(flash, bad, a.board)
    start(name, bad, a.board)
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: dsp -?\d+', '--timeout', 90):
            failures.append('corrupted: no "fw89_main: dsp" line')
            return
        if not serial(name, 'fw89 dsp-info', r'dsp-info: pcm[^\r\n]*\r?\n', 10):
            failures.append('corrupted: console does not answer dsp-info')
        if not serial(name, f'fw89 tone {FREQ} 1', r'tone: (done|FAIL)[^\r\n]*\r?\n', 20):
            failures.append('corrupted: console does not answer tone')
    finally:
        emu_ok('stop', name)
    text = (rundir / 'serial.log').read_text(errors='replace')
    m = re.search(r'dsp: refused: stream sha256 [0-9a-f]+\.\.\. is not accepted[^\r\n]*', text)
    if not m:
        failures.append('corrupted: no "dsp: refused: stream sha256 ... is not accepted" line')
    else:
        print(f'corrupted: {m.group(0)}', flush=True)
    if 'fw89_main: dsp -13' not in text:
        failures.append('corrupted: fw89_main does not report -13 (EACCES)')
    if not re.search(r'tone: FAIL start 13', text):
        failures.append('corrupted: tone does not fail with EACCES')
    if 'dsp: booted' in text:
        failures.append('corrupted: the DSP was booted anyway')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance prefix (default: dsp-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--only', choices=['tone', 'headset', 'corrupted'])
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'dsp_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / a.board
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board])
    flash = out / 'flash-test-dsp.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json',
         '--base', str(Path(base).resolve()), '--image', out / f'fw89-{a.board}.img',
         '--out', flash] + data_image.args(a.board, out / 'gen/flashmap.json'))
    strip_streams(flash, a.board)
    checks = {'tone': check_tone, 'corrupted': check_corrupted}
    if a.board == 'el71':
        checks['headset'] = check_headset
    failures = []
    for check, fn in checks.items():
        if a.only in (None, check):
            fn(a, out, flash, failures)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: dsp-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
