#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the DSP FLAC decoder (doc/audiod-decoders.md "FLAC on the DSP").

EL71 and E71 enable DSP FLAC. S75 and S68 keep the ARM decoder. The fixtures are
test/fixtures/audio/gen.sh's FLAC streams and a 1 kHz sine at 44.1 kHz stereo, in /data/flac.
The reference is dr_flac on the host (test/fixtures/audio/flac_pcm.py).

First instance, DSP decoders on:
  - boot: "dsp: flac code loaded" and "audiod: dsp decoders flac-dsp";
  - hashes: every fixture through `fw89 decode` with --backend flac-dsp and with dr_flac, and
    without --backend (the registry's choice: flac-dsp up to 16 bits, dr_flac above), equal to
    the host's; flac-dsp must refuse no frame of a 16-bit stream but while layer 1's packet
    channel runs (it claims FLAC's staging words; its serial lines tell);
  - time: `fw89 decode --time` of a 44.1 kHz stereo stream with each backend (the emulator's
    host-clocked wall time);
  - sine: played with flac-dsp, then with dr_flac (the capture holds only what the DSP plays,
    so the fixture starts and ends with 0.25 s of silence to keep the two apart); in the capture
    both are within 1 % of 1 kHz with no dropout over 5 ms, and every 20 ms window is one clean
    sine (a DSP command that runs too long makes the stock player drop or repeat samples,
    doc/hw/dsp-boot.md fact 16); the CPU load (/proc/cpuload) is read during each;
  - afterwards `fw89 tone 440 3` plays (a 440 Hz tone in the capture) and `fw89 audio vol 8`
    is acknowledged.
Second instance, /data/fw89var/fw89-test.cfg with `audio.dsp_decoders = 0`:
  - "audiod: dsp decoders none", and the registry's choice is dr_flac with the host's hashes.

  test/emu/flac_dsp_test.py [--board el71|e71] [--base FULLFLASH] [--name N] [--no-build]

Exits 77 (skipped) without a fullflash. Report: build/<board>-debug/flac-dsp-test/report.json.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import wave
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(ROOT / 'test/fixtures/audio'))
import audio  # noqa: E402
import flac_pcm  # noqa: E402
from emu import PhoneDeadline, phone_sleep  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
HOST = ROOT / 'build/host'
PCMDEC = HOST / 'audio/pcmdec'
GEN = ROOT / 'test/fixtures/audio/gen.sh'
SINE = 'sine_44k_st.flac'
SINE_HZ, SINE_S, SINE_TOL = 1000.0, 8, 0.01
GAP_MAX_MS = 5.0
PURITY_MIN = 0.98  # per 20 ms window; 0.93 is a 100-sample jump, 0.996 a single sample
TIME_FIXTURE = 'flac_16_44k_st.flac'
SINE_PAD_S = 0.25  # silence before and after, so two plays are apart in the capture
FIXTURE_VERSION = 3  # bump when the sine, the selection or the test settings change
DECODE = re.compile(r'decode: backend=(\S+) us=(\d+) dsp_frames=(\d+) dsp_refused=(\d+) '
                    r'dsp_us=(\d+) dsp_run_us=(\d+) slices=(\d+) max_slice_us=(\d+)')
FLAC_INFO = re.compile(r'dsp-info: flac available=(\d) frames=(\d+) refused=(\d+) slices=(\d+) '
                       r'samples=(\d+) busy_us=(\d+) run_us=(\d+) max_slice_us=(\d+)')


def run(cmd, **kw):
    # Relative paths: newlib's semihosting takes 255 bytes of arguments, few in a worktree.
    cmd = [str(c.relative_to(ROOT) if isinstance(c, Path) and c.is_relative_to(ROOT) else c)
           for c in cmd]
    print('+', ' '.join(cmd), flush=True)
    return subprocess.run(cmd, cwd=ROOT, check=True, **kw)


def emu(*args, capture=False):
    r = subprocess.run(EMU + [str(a) for a in args], cwd=ROOT, capture_output=capture, text=True)
    return r if capture else r.returncode == 0


# --- Fixtures --------------------------------------------------------------------------------

def sine_wav(path):
    t = np.arange(44100 * SINE_S) / 44100
    x = np.round(0.5 * 32767 * np.sin(2 * np.pi * SINE_HZ * t)).astype('<i2')
    pad = np.zeros(int(44100 * SINE_PAD_S), '<i2')
    x = np.concatenate((pad, x, pad))
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(44100)
        w.writeframes(np.repeat(x, 2).tobytes())


def fixtures(work):
    """gen.sh's FLAC streams and the sine, once per generator version; with their references."""
    h = hashlib.sha256(str(FIXTURE_VERSION).encode())
    for f in (GEN, GEN.with_name('variants.py'), GEN.with_name('flacgen.py')):
        h.update(f.read_bytes())
    stamp = work / 'fixtures.json'
    if stamp.exists():
        saved = json.loads(stamp.read_text())
        if saved.get('hash') == h.hexdigest():
            return saved['ref']
    shutil.rmtree(work, ignore_errors=True)
    gen, flac = work / 'gen', work / 'data/flac'
    flac.mkdir(parents=True)
    # The DSP decodes and plays directly on the phone's own outputs only when told to.
    (work / 'data/fw89var').mkdir()
    (work / 'data/fw89var/fw89-test.cfg').write_text('audio.dsp_decoders = 2\n')
    run(['bash', GEN, gen], stdout=subprocess.DEVNULL)
    for f in sorted(gen.glob('flac_*.flac')):
        shutil.copy(f, flac / f.name)
    sine_wav(work / 'sine.wav')
    run(['flac', '-s', '-f', '-8', work / 'sine.wav', '-o', flac / SINE])
    shutil.rmtree(gen)
    (work / 'sine.wav').unlink()
    ref = {}
    for f in sorted(flac.iterdir()):
        frames, sha, rate, ch = flac_pcm.reference(PCMDEC, f)
        ref[f.name] = {'frames': frames, 'sha': sha, 'rate': rate, 'channels': ch,
                       'bps': flac_bps(f)}
    stamp.write_text(json.dumps({'hash': h.hexdigest(), 'ref': ref}))
    return ref


def flac_bps(path):
    """Bits per sample from STREAMINFO."""
    si = path.read_bytes()[8:8 + 34]
    return (((si[12] & 1) << 4) | si[13] >> 4) + 1


def flash(a, data):
    """The image with DATA in /data, next to DATA; emu.py copies it when an instance starts."""
    out = data.with_name(f'{data.name}-flash.bin')
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
         '--base', Path(a.base).resolve(), '--data-dir', data, '--no-samples', '--out', out])
    return out


# --- The phone --------------------------------------------------------------------------------

class Phone:
    def __init__(self, name, board='el71'):
        self.name = name
        self.board = board
        self.log = ROOT / 'build/run' / name / 'serial.log'

    def start(self, image):
        run(EMU + ['start', self.name, '--device', f'siemens-{self.board}', '--flash', image, '--serial',
                   '--wav'])
        return emu('wait', self.name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180)

    def text(self):
        return self.log.read_text(errors='replace')

    def cmd(self, line, expect, timeout=30):
        """The first whole line after the command that starts with EXPECT, or None."""
        r = emu('serial', self.name, '--send', line + r'\r', '--expect',
                f'(?:{expect})[^\\r\\n]*\\r?\\n', '--timeout', timeout, capture=True)
        if r.returncode != 0:
            return None
        m = re.search(r"serial: '(.*?)(?:\\r)?\\n'", r.stdout)
        return m.group(1) if m else ''

    def decode(self, path, backend=None, timing=False):
        """(PCM (frames, sha) or None, the decode line's numbers or the error line)."""
        args = f'fw89 decode {path}' + (f' --backend {backend}' if backend else '')
        args += ' --time' if timing else ''
        out = self.cmd(args, r'decode: (backend=|error)[^\r\n]*', 900)
        m = DECODE.search(out or '')
        if not m:
            return None, out
        pcm = None
        if not timing:
            lines = re.findall(r'PCM (\d+) ([0-9a-f]{64})', self.text())
            pcm = (int(lines[-1][0]), lines[-1][1]) if lines else None
        d = dict(zip(('backend', 'us', 'dsp_frames', 'dsp_refused', 'dsp_us', 'dsp_run_us',
                      'slices', 'max_slice_us'), m.groups()))
        return pcm, {k: (v if k == 'backend' else int(v)) for k, v in d.items()}

    def state(self):
        out = self.cmd('fw89 audio status', r'audio: status state=', 15) or ''
        m = re.search(r'state=(\w+)', out)
        return m.group(1) if m else ''

    def play(self, path, backend, timeout=60):
        """Plays PATH with BACKEND preferred; returns (error or None, CPU load % mid-way)."""
        if self.cmd(f'fw89 play {path} --backend {backend}', r'play: -?\d+') != 'play: 0':
            return f'play {path} --backend {backend} failed', None
        phone_sleep(self.name, SINE_S / 2)
        load = self.cmd('fw89 powerd load', r'powerd: load[^\r\n]*') or ''
        m = re.search(r'([\d.]+)%', load)
        deadline = PhoneDeadline(self.name, timeout)
        while not deadline.expired():
            if self.state() == 'stopped':
                return None, float(m.group(1)) if m else None
            time.sleep(0.5)
        return f'{path} did not end within {timeout} s', None

    def flac_info(self, reset=False):
        out = self.cmd('fw89 dsp-info' + (' flac-reset' if reset else ''),
                       r'dsp-info: flac [^\r\n]*', 15)
        m = FLAC_INFO.search(out or '')
        if not m:
            return None
        return dict(zip(('available', 'frames', 'refused', 'slices', 'samples', 'busy_us',
                         'run_us', 'max_slice_us'), map(int, m.groups())))


# --- Checks -----------------------------------------------------------------------------------

def packet_channel_during(text, command):
    """Whether layer 1's packet channel ran while COMMAND (the last one sent) ran: it claims FLAC's
    staging words then, and FLAC leaves frames to dr_flac (doc/audiod-decoders.md)."""
    at = text.rfind(command)
    before, during = text[:at], text[at:]
    end = during.find('\ndecode: ')
    during = during[:end] if end >= 0 else during
    return 'gprs pdch tn' in during or before.rfind('gprs pdch tn') > before.rfind('gprs pdch off')


def check_hashes(ph, ref, backends, failures, label):
    rows = []
    for name, r in ref.items():
        for backend in backends:
            pcm, d = ph.decode(f'/data/flac/{name}', backend)
            want_dsp = r['bps'] <= 16
            tag = f'{label} {name} {backend or "default"}'
            if pcm is None:
                if backend == 'flac-dsp' and not want_dsp:
                    rows.append((name, backend, 'refused at open (bps > 16)'))
                    continue
                failures.append(f'{tag}: {d}')
                continue
            if pcm != (r['frames'], r['sha']):
                failures.append(f'{tag}: PCM {pcm[0]} {pcm[1][:16]}.. want {r["frames"]} '
                                f'{r["sha"][:16]}..')
            if backend is None and label == 'on':
                want = 'flac-dsp' if want_dsp else 'dr_flac'
                if d['backend'] != want:
                    failures.append(f'{tag}: backend {d["backend"]}, want {want}')
            if backend is None and label == 'off' and d['backend'] != 'dr_flac':
                failures.append(f'{tag}: backend {d["backend"]} with dsp_decoders = 0')
            if d['backend'] == 'flac-dsp' and d['dsp_refused']:
                cmd = f'fw89 decode /data/flac/{name}' + (f' --backend {backend}' if backend else '')
                if packet_channel_during(ph.text(), cmd):
                    rows.append((name, backend or 'default', f'{d["dsp_refused"]} frames refused '
                                 'while the packet channel ran (dr_flac decoded them)'))
                else:
                    failures.append(f'{tag}: {d["dsp_refused"]} frames refused by the DSP')
            seconds = r['frames'] / r['rate']
            margin = seconds * 1e6 / d['dsp_run_us'] if d['dsp_run_us'] else 0
            rows.append((name, backend or 'default',
                         f'{d["backend"]} us={d["us"]} dsp_frames={d["dsp_frames"]} '
                         f'run_us={d["dsp_run_us"]} slices={d["slices"]} '
                         f'max_slice_us={d["max_slice_us"]}'
                         + (f' realtime_x={margin:.1f}' if margin else '')))
    for row in rows:
        print(f'{label}: ' + ' '.join(row))


def main_instance(a, image, ref, failures, report):
    ph = Phone(f'{a.name}-on', a.board)
    try:
        if not ph.start(image):
            failures.append('on: no boot')
            return
        log = ph.text()
        for want in ('dsp: flac code loaded', 'audiod: dsp decoders flac-dsp'):
            if want not in log:
                failures.append(f'on: no "{want}" at boot')
        check_hashes(ph, ref, ('flac-dsp', 'dr_flac', None), failures, 'on')
        for backend in ('dr_flac', 'flac-dsp'):
            _, d = ph.decode(f'/data/flac/{TIME_FIXTURE}', backend, timing=True)
            report[f'time {backend}'] = d
            print(f'time {TIME_FIXTURE} {backend}: {d}')
        ph.flac_info(reset=True)
        for backend in ('flac-dsp', 'dr_flac'):
            err, load = ph.play(f'/data/flac/{SINE}', backend)
            if err:
                failures.append(f'sine {backend}: {err}')
            report[f'load {backend}'] = load
            if backend == 'flac-dsp':
                info = ph.flac_info()
                report['sine flac-dsp'] = info
                print(f'sine flac-dsp: load {load}% dsp {info}')
                if not info or info['frames'] == 0 or info['refused']:
                    failures.append(f'sine flac-dsp: DSP counters {info}')
            else:
                print(f'sine dr_flac: load {load}%')
        tone = ph.cmd('fw89 tone 440 3', r'tone: (done|FAIL)[^\r\n]*', 60)
        print(f'tone: {tone}')
        if not tone or not tone.startswith('tone: done'):
            failures.append(f'tone 440 3: {tone}')
        vol = ph.cmd('fw89 audio vol 8', r'audio: vol -?\d+')
        print(f'vol: {vol}')
        if vol != 'audio: vol 0':
            failures.append(f'audio vol 8: {vol}')
    finally:
        emu('stop', ph.name)
    analyse(ROOT / 'build/run' / ph.name / 'audio.wav', failures)


def sine_purity(x, rate, freq):
    """The lowest share, over 20 ms windows, of a window's energy that one sine of FREQ explains.
    Dropped or repeated samples show as phase jumps, which the gap check can't see."""
    n = int(0.02 * rate)
    t = np.arange(n) / rate
    c, s = np.cos(2 * np.pi * freq * t), np.sin(2 * np.pi * freq * t)
    edge = int(0.05 * rate)
    worst = 1.0
    for i in range(edge, len(x) - n - edge, n):
        w = x[i:i + n]
        e = float(np.dot(w, w))
        if e > 0:
            a, b = float(np.dot(w, c)), float(np.dot(w, s))
            worst = min(worst, 2 * (a * a + b * b) / (n * e))
    return worst


def analyse(wav, failures):
    rate, x = audio.read_wav(wav)
    print(f'capture: {len(x) / rate:.1f} s at {rate} Hz')
    spans = [s for s in audio.tone_spans(x, rate, SINE_HZ) if s.end - s.start > SINE_S / 2]
    if len(spans) != 2:
        failures.append(f'sine: {len(spans)} spans of {SINE_HZ:.0f} Hz longer than '
                        f'{SINE_S / 2} s in the capture, want 2 (flac-dsp, dr_flac)')
    for backend, s in zip(('flac-dsp', 'dr_flac'), spans):
        seg = x[int(s.start * rate):int(s.end * rate)]
        f = audio.dominant_frequency(seg, rate)
        worst = max((g[1] for g in s.gaps), default=0.0)
        purity = sine_purity(seg[:, 0] if seg.ndim > 1 else seg, rate, f)
        print(f'sine {backend}: {s.end - s.start:.2f} s, {f:.1f} Hz, {len(s.gaps)} dropouts, '
              f'longest {worst:.1f} ms, purity {purity:.4f}')
        if purity < PURITY_MIN:
            failures.append(f'sine {backend}: a 20 ms window only {purity:.4f} one sine '
                            f'(limit {PURITY_MIN}): samples dropped or repeated')
        if abs(f - SINE_HZ) > SINE_TOL * SINE_HZ:
            failures.append(f'sine {backend}: {f:.1f} Hz, want {SINE_HZ:.0f} +- 1 %')
        if worst > GAP_MAX_MS:
            failures.append(f'sine {backend}: a {worst:.1f} ms dropout (limit {GAP_MAX_MS} ms)')
    tone = audio.tone_span(x, rate, 440.0)
    if not tone or tone.end - tone.start < 2.5:
        failures.append('tone 440 3: no 3 s tone of 440 Hz in the capture')


def off_instance(a, image, ref, failures):
    ph = Phone(f'{a.name}-off', a.board)
    try:
        if not ph.start(image):
            failures.append('off: no boot')
            return
        if 'audiod: dsp decoders none' not in ph.text():
            failures.append('off: no "audiod: dsp decoders none" with audio.dsp_decoders = 0')
        check_hashes(ph, ref, (None,), failures, 'off')
    finally:
        emu('stop', ph.name)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=['el71', 'e71'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', default='dsp-flac-test', help='emulator instance prefix')
    p.add_argument('--no-build', action='store_true',
                   help='use the existing image and host tools (build/host)')
    a = p.parse_args()
    key = f'FW89_FULLFLASH_{a.board.upper()}'
    a.base = a.base or os.environ.get(key)
    if not a.base:
        print(f'flac_dsp_test: skipped: set {key} or --base')
        sys.exit(77)
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
        if not (HOST / 'CMakeCache.txt').exists():
            run(['cmake', '-S', ROOT / 'test/host', '-B', HOST], stdout=subprocess.DEVNULL)
        run(['cmake', '--build', HOST, '--target', 'pcmdec'], stdout=subprocess.DEVNULL)
    elif not PCMDEC.exists():
        sys.exit(f'flac_dsp_test: {PCMDEC.relative_to(ROOT)} is missing (--no-build)')
    work = ROOT / f'build/{a.board}-debug/flac-dsp-test'
    ref = fixtures(work)
    off = work / 'data-off'
    shutil.rmtree(off, ignore_errors=True)
    shutil.copytree(work / 'data', off)
    (off / 'fw89var').mkdir(exist_ok=True)
    (off / 'fw89var' / 'fw89-test.cfg').write_text('audio.dsp_decoders = 0\n')
    failures, report = [], {}
    try:
        main_instance(a, flash(a, work / 'data'), ref, failures, report)
        off_instance(a, flash(a, off), ref, failures)
    finally:
        shutil.rmtree(off, ignore_errors=True)
    (work / 'report.json').write_text(json.dumps(report, indent=1))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: flac-dsp-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
