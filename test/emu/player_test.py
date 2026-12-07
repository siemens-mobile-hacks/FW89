#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the media player (doc/tasks/T5.4-player.md): the built-in samples, the
Music app's screens and card playback, on the phone as built (tools/fw89.py flash puts the
samples in /data/music/samples).

Two instances, one after the other:
  - play: no card. Up on the idle screen plays All songs; every sample must play to its end in
    turn (fw89 audio status), and each must be found in the WAV capture against test/host's
    audiod_render of the same file. EL71: on a stereo headset, the correlation through a fitted
    linear response (audiod_test.equalised) must be >= PLAY_MIN for each; the plain correlation
    is printed (the stock graphs at 44.1 and 22.05 kHz filter, doc/audiod.md). S75 (D11): the
    loudspeaker graph's fade-in is skipped and the same check applies.
  - ui: a card with card-tone.wav (made here) in /card/Music. test/emu/player.walk runs through
    the Music screens with screenshot goldens (test/emu/<board>/goldens/player-*.png,
    --update-goldens writes them) and ends by playing the card's track from Folders, which
    must play to its end and be found in the capture.

  test/emu/player_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build]
                          [--update-goldens] [--only play|ui]
"""
import argparse
import hashlib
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
sys.path.insert(0, str(Path(__file__).resolve().parent))
import audio  # noqa: E402
import audiod_test as at  # noqa: E402
import uidemo  # noqa: E402

SAMPLES = ROOT / 'assets/samples'
HOST = ROOT / 'build/host'
RENDER = HOST / 'audio/audiod_render'
WALK = Path(__file__).resolve().parent / 'player.walk'
PLAY_MIN = 0.98
S75_FADE_S = 2.5  # the stock graph fades in (doc/hw/dsp-audio-s75.md fact 14)
CARD_TONE = 'card-tone.wav'
STATUS = re.compile(r'media: status songs=(\d+) scanned=\d+ scanning=(\d)')


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], cwd=ROOT, check=True, **kw)


def card_tone(path):
    """8 s at 32 kHz stereo: different chords left and right over quiet noise."""
    rate, n = 32000, 8 * 32000
    t = np.arange(n) / rate
    rng = np.random.default_rng(89)
    left = sum(np.sin(2 * np.pi * f * t) for f in (262, 330, 392)) / 3
    right = sum(np.sin(2 * np.pi * f * t) for f in (294, 370, 440)) / 3
    x = np.stack([left, right], 1) * 0.5 + rng.normal(0, 0.05, (n, 2))
    x *= np.minimum(1, np.minimum(t, t[-1] - t) / 0.05)[:, None]
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes((np.clip(x, -1, 1) * 32767).astype('<i2').tobytes())


def references(files, ref):
    """Host renders of FILES in REF, made again when a file changes."""
    ref.mkdir(parents=True, exist_ok=True)
    out = {}
    for f in files:
        digest = hashlib.sha256(f.read_bytes()).hexdigest()[:16]
        wav = ref / f'{f.name}.{digest}.wav'
        if not wav.exists():
            run([RENDER, f, wav], stdout=subprocess.DEVNULL)
        rate, y = audio.read_wav(wav)
        out[f.name] = (wav, len(y) * 1000 // rate)
    return out


class Phone(at.Phone):
    def media_status(self):
        m = STATUS.search(self.cmd('fw89 media status', r'media: status songs=[^\r\n]*', 15) or '')
        return (int(m.group(1)), m.group(2) == '1') if m else None

    def wait_library(self, songs, timeout=120):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            st = self.media_status()
            if st and not st[1] and st[0] >= songs:
                return st[0]
            time.sleep(1)
        return None

    def play_queue(self, timeout):
        """Polls audiod until it stops; returns the tracks it played, in order, as
        (format, duration_ms, last position)."""
        seen, deadline = [], time.monotonic() + timeout
        while time.monotonic() < deadline:
            st = self.status()
            if st and (seen or st['state'] == 'playing'):
                key = (st['track'], st['dur'])
                if not seen or seen[-1][0] != key:
                    seen.append([key, st['pos']])
                seen[-1][1] = max(seen[-1][1], st['pos'])
                if st['state'] == 'stopped':
                    break
            time.sleep(0.5)
        return [(dur, pos) for (_, dur), pos in seen]


def start(name, board, flash, sdcard=None):
    args = ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial', '--wav']
    if sdcard:
        args += ['--sdcard', sdcard]
    run(at.EMU + args)
    return at.emu('wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180)


def check_capture(name, board, plays, refs, failures, cursor=None):
    """Finds each (label, reference) of PLAYS in the instance's capture, in order."""
    rate, x = audio.read_wav(ROOT / 'build/run' / name / 'audio.wav')
    if cursor is None:
        active = audio.active_segments(audio.mono(x), rate)
        cursor = max(0, int((active[0][0] - 1.0) * rate)) if active else 0
    skip = int(S75_FADE_S * rate) if board == 's75' else 0
    for label, wav in plays:
        m = at.match(x, rate, wav.parent, wav.stem, cursor)
        if not m:
            failures.append(f'{label}: not found in the capture')
            continue
        s, t = m.s[skip:], m.t[skip:]
        c, e = at.corr(s, t), at.equalised(s, t)
        print(f'{label}: at {m.at / rate:.2f} s, {len(m.s) / rate:.2f} s long; correlation '
              f'L {c[0]:.4f} R {c[1]:.4f}; through a fitted response L {e[0]:.4f} R {e[1]:.4f}; '
              f'{audio.rms_db(audio.mono(m.s)):.1f} dBFS')
        if min(e) < PLAY_MIN:
            failures.append(f'{label}: correlation through a fitted response {min(e):.4f} '
                            f'< {PLAY_MIN}')
        cursor = m.at + len(m.s) - rate


def play_run(a, flash, refs, failures):
    """Every sample from the idle screen's Up (All songs), no card."""
    name = f'{a.name}-play'
    ph = Phone(name, a.board)
    want = sorted(refs)
    try:
        if not start(name, a.board, flash):
            failures.append('play: no "fw89_main: ui" at boot')
            return
        songs = ph.wait_library(len(want))
        print(f'play: library has {songs} songs')
        if songs != len(want):
            failures.append(f'play: library has {songs} songs, want {len(want)}')
            return
        if a.board == 'el71':
            ph.plug('headset-stereo')
            time.sleep(1)
        ph.audio('vol 20')
        ph.key('up')
        total = sum(ms for _, ms in refs.values()) / 1000
        played = ph.play_queue(total + 60)
    finally:
        at.emu('stop', name)
    by_len = {ms: f for f, (_, ms) in refs.items()}
    plays = []
    for dur, pos in played:
        f = min(by_len, key=lambda ms: abs(ms - dur))
        if abs(f - dur) > 100:
            failures.append(f'play: audiod played a {dur} ms track that is no sample')
            continue
        print(f'play: {by_len[f]} played to {pos} of {dur} ms')
        if dur - pos > 500:
            failures.append(f'play: {by_len[f]} stopped at {pos} of {dur} ms')
        plays.append((by_len[f], refs[by_len[f]][0]))
    missing = set(want) - {p for p, _ in plays}
    if missing:
        failures.append(f'play: never played {sorted(missing)}')
    check_capture(name, a.board, plays, refs, failures)


def ui_run(a, flash, card, refs, failures):
    """The walk with a card, then the card's track to its end."""
    name = f'{a.name}-ui'
    ph = Phone(name, a.board)
    walker = uidemo.Phone(name, a.board)
    rundir = ROOT / 'build/run' / name
    try:
        if not start(name, a.board, flash, card):
            failures.append('ui: no "fw89_main: ui" at boot')
            return
        songs = ph.wait_library(len(refs))
        print(f'ui: library has {songs} songs')
        if songs != len(refs):
            failures.append(f'ui: library has {songs} songs, want {len(refs)} (samples and card)')
            return
        walk_failures = []
        uidemo.walk(walker, a, rundir, walk_failures, WALK)
        failures += walk_failures
        if walk_failures:
            return
        played = ph.play_queue(refs[CARD_TONE][1] / 1000 + 30)
    finally:
        at.emu('stop', name)
    print(f'ui: card track played {played}')
    if not played or abs(played[0][0] - refs[CARD_TONE][1]) > 100:
        failures.append(f'ui: the card track did not play ({played})')
        return
    rate, x = audio.read_wav(rundir / 'audio.wav')
    tail = max(0, len(x) - int((refs[CARD_TONE][1] / 1000 + 20) * rate))
    check_capture(name, a.board, [(f'card {CARD_TONE}', refs[CARD_TONE][0])], refs, failures,
                  tail)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance prefix (default: player-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    p.add_argument('--only', choices=['play', 'ui'], help='run one of the two instances')
    a = p.parse_args()
    a.name = a.name or f'player-test-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'player_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    work = out / 'player-test'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    if not (HOST / 'CMakeCache.txt').exists():
        run(['cmake', '-S', ROOT / 'test/host', '-B', HOST], stdout=subprocess.DEVNULL)
    run(['cmake', '--build', HOST, '--target', 'audiod_render'], stdout=subprocess.DEVNULL)
    card = work / 'card'
    card_tone(card / 'Music' / CARD_TONE)
    samples = sorted(f for f in SAMPLES.iterdir() if f.name != 'PROVENANCE')
    refs = references(samples, work / 'ref')
    card_refs = references([card / 'Music' / CARD_TONE], work / 'ref')
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
         '--base', Path(base).resolve()])
    flash = work / 'flash.bin'
    shutil.copy(out / 'flash.bin', flash)
    if (out / 'flash.bin.esn').exists():
        shutil.copy(out / 'flash.bin.esn', flash.with_name('flash.bin.esn'))
    failures = []
    if a.only in (None, 'play'):
        play_run(a, flash, refs, failures)
    if a.only in (None, 'ui'):
        ui_run(a, flash, card, {**refs, **card_refs}, failures)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: player-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
