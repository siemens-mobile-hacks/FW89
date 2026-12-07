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
    is printed (the stock graphs at 44.1 kHz filter, doc/audiod.md); lossy files at 44.1 kHz
    need only LOSSY_MIN. S75 (D11): no headset in the emulator, so on the loudspeaker graph, its
    fade-in skipped, at S75_MIN.
  - ui: a card with card-tone.wav (made here) in /card/Music. test/emu/player.walk runs through
    the Music screens with screenshot goldens (test/emu/<board>/goldens/player-*.png,
    --update-goldens writes them) and ends in the card's folder; then (EL71: on a headset) its
    track is played with the centre key, must play to its end and be found in the capture.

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
PLAY_MIN = 0.99
S75_FADE_S = 2.5  # the stock graph fades in (doc/hw/dsp-audio-s75.md fact 14)
CARD_TONE = 'card-tone.wav'
STATUS = re.compile(r'media: status songs=(\d+) scanned=\d+ scanning=(\d)')
FORMAT = re.compile(r'audio: status state=\w+ pos=\d+ dur=\d+ track=\d+ format=(\d+) rate=(\d+)')
# audiod's format numbers (lib/tags enum tags_format) by file extension.
FORMATS = {'mp3': 1, 'm4a': 3, 'flac': 5, 'ogg': 6, 'wav': 7, 'amr': 8}
# Lossy files above 32 kHz (MP3, AAC, Vorbis at 44.1 kHz stereo) reach only about 0.965 against
# the host render, through a fitted response too and at any volume, where 44.1 kHz WAV noise
# reaches 0.9995 (doc/audiod.md) and the mono and resampled samples 0.996-1.0: see
# doc/mediad.md, "Emulator results".
LOSSY, LOSSY_RATE, LOSSY_MIN = {'mp3', 'm4a', 'ogg'}, 32000, 0.95
# The S75's loudspeaker graph is a band-pass (doc/audiod.md) that a 64-tap fit follows only
# roughly on music (0.92-0.995); audiod_test checks its pipeline with noise in the passband.
S75_MIN = 0.9


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], cwd=ROOT, check=True, **kw)


def card_tone(path):
    """8 s at 32 kHz stereo: different chords left and right over quiet noise, inside the S75
    loudspeaker graph's passband (0.7-2 kHz)."""
    rate, n = 32000, 8 * 32000
    t = np.arange(n) / rate
    rng = np.random.default_rng(89)
    left = sum(np.sin(2 * np.pi * f * t) for f in (1047, 1319, 1568)) / 3
    right = sum(np.sin(2 * np.pi * f * t) for f in (1175, 1480, 1760)) / 3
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
    def status(self):
        text = self.cmd('fw89 audio status', r'audio: status state=[^\r\n]*', 15)
        st = at.STATUS.search(text or '')
        fm = FORMAT.search(text or '')
        if not st or not fm:
            return None
        return {'state': st.group(1), 'pos': int(st.group(2)), 'dur': int(st.group(3)),
                'track': int(st.group(4)), 'format': int(fm.group(1)), 'rate': int(fm.group(2))}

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
        dicts of format, rate, dur and the last position seen."""
        seen, deadline = [], time.monotonic() + timeout
        while time.monotonic() < deadline:
            st = self.status()
            if st and (seen or st['state'] == 'playing'):
                if not seen or seen[-1]['track'] != st['track']:
                    seen.append(dict(st))
                seen[-1]['pos'] = max(seen[-1]['pos'], st['pos'])
                if st['state'] == 'stopped':
                    break
            time.sleep(0.5)
        return seen


def start(name, board, flash, sdcard=None):
    args = ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial', '--wav']
    if sdcard:
        args += ['--sdcard', sdcard]
    run(at.EMU + args)
    if not at.emu('wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180):
        return False
    # Keys count once the END the emulator holds at start-up is released (key_log.ONLINE_MS).
    log = ROOT / 'build/run' / name / 'serial.log'
    if 'END held at start' in log.read_text(errors='replace'):
        return at.emu('wait', name, '--serial', 'input: END released', '--timeout', 30)
    return True


def check_capture(name, board, plays, refs, failures, cursor=None):
    """Finds each (label, reference, source rate) of PLAYS in the instance's capture, in
    order."""
    rate, x = audio.read_wav(ROOT / 'build/run' / name / 'audio.wav')
    if cursor is None:
        active = audio.active_segments(audio.mono(x), rate)
        cursor = max(0, int((active[0][0] - 1.0) * rate)) if active else 0
    skip = int(S75_FADE_S * rate) if board == 's75' else 0
    for label, wav, src_rate in plays:
        m = at.match(x, rate, wav.parent, wav.stem, cursor)
        if not m:
            failures.append(f'{label}: not found in the capture')
            continue
        s, t = m.s[skip:], m.t[skip:]
        want = PLAY_MIN
        if board == 's75':
            want = S75_MIN
        elif src_rate > LOSSY_RATE and wav.stem.split('.')[1] in LOSSY:
            want = LOSSY_MIN
        c, e = at.corr(s, t), at.equalised(s, t)
        print(f'{label}: at {m.at / rate:.2f} s, {len(m.s) / rate:.2f} s long; correlation '
              f'L {c[0]:.4f} R {c[1]:.4f}; through a fitted response L {e[0]:.4f} R {e[1]:.4f}; '
              f'{audio.rms_db(audio.mono(m.s)):.1f} dBFS')
        if min(e) < want:
            failures.append(f'{label}: correlation through a fitted response {min(e):.4f} '
                            f'< {want}')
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
    by_format = {FORMATS[f.rsplit('.', 1)[1]]: f for f in refs}
    plays = []
    for i, p in enumerate(played):
        f = by_format.get(p['format'])
        if not f or abs(refs[f][1] - p['dur']) > 100:
            failures.append(f'play: audiod played a track that is no sample ({p})')
            continue
        print(f'play: {f} ({p["rate"]} Hz) played to {p["pos"]} of {p["dur"]} ms')
        # The last must reach its end; the others go on gaplessly between two polls.
        if i == len(played) - 1 and p['dur'] - p['pos'] > 200:
            failures.append(f'play: {f} stopped at {p["pos"]} of {p["dur"]} ms')
        plays.append((f, refs[f][0], p['rate']))
    missing = set(want) - {p[0] for p in plays}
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
        if a.board == 'el71':
            ph.plug('headset-stereo')
            time.sleep(1)
        ph.key('center')
        played = ph.play_queue(refs[CARD_TONE][1] / 1000 + 30)
    finally:
        at.emu('stop', name)
    print(f'ui: card track played {played}')
    if not played or abs(played[0]['dur'] - refs[CARD_TONE][1]) > 100:
        failures.append(f'ui: the card track did not play ({played})')
        return
    # QEMU's WAV holds only the time the output was on, so the track is at the end.
    rate, x = audio.read_wav(rundir / 'audio.wav')
    tail = max(0, len(x) - int((refs[CARD_TONE][1] / 1000 + 3) * rate))
    check_capture(name, a.board, [(f'card {CARD_TONE}', refs[CARD_TONE][0], 32000)], refs, failures,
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
