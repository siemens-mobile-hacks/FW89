#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the media player (doc/mediad.md): the generated fixtures, the
Music app's screens and card playback, on the phone as built (tools/fw89.py flash puts the
samples in /data/music/samples).

Two instances, one after the other:
  - play: no card. The media command plays All songs; every sample must play to its end in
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
  - lag: no card. Now playing on the first sample, then Right (next) LAG_PRESSES times: each
    press's "lag:" line (platform/lagtrace.h, the phone's STM clock) must show the new song's
    frame on the panel within LAG_MAX_MS of the key, at most LAG_AFTER_PLAYING_MS after audiod's
    PLAYING event for the new track, before audiod's decoder first filled its ring (that fill
    runs below the UI, doc/audiod.md), and at most one full rebuild of the screen (Music changes
    it in place when only the song changed). Then Left twice at once: the queue goes back
    two songs and plays.
  - folder: a card whose /.folder (mediad skips dot folders, so the library hasn't it) holds three
    WAV files of 3, 4 and 5 s made here, a MIDI file, cover.png and notes.txt.
    test/emu/player-folder.walk opens the first from Files: each must play to its end and the next
    follow, in Files' order, then the player stops; opened again, the keys and a headset's requests
    step through the folder, and Now playing shows the second's place, tags and cover
    (test/emu/<board>/goldens/player-folder-now.png). Then, on the same phone,
    test/emu/player-folder-broken.walk opens /.x-broken/a-start.wav (20 s), where BROKEN_FILES
    files that can't be opened come before c-end.wav (6 s), which Next reaches. The UI's
    watchdog never fires.
  - open: an MMC card (as the S75's, 12 MHz) made here, with OPEN_SONGS MP3s with ID3 tags and
    cover art in /Music/Open and OPEN_OTHER more in /.open. test/emu/player-open.walk opens two
    songs of each folder from Files, the second one the library doesn't have: each press's "lag:
    file" line (the phone's clock) must show Now playing on the panel within OPEN_MAX_MS of the key
    and before audiod reports the song playing, and at most OPEN_REBUILDS rebuilds of the screen
    after it.

  - keys: only with --only keys, in a folder of its own, so that it can run beside the others. No
    card. test/emu/player-keys.walk: the ways into, through and out of Music, a deleted song and
    Music closed in the switcher.

  test/emu/player_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build]
                          [--update-goldens] [--only play|ui|lag|seek|folder|open|keys]
"""
import argparse
import hashlib
import importlib.util
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import audio  # noqa: E402
import audiod_test as at  # noqa: E402
import files_test  # noqa: E402
import sgold_audio  # noqa: E402
import uidemo  # noqa: E402
import emu  # noqa: E402

HOST = ROOT / 'build/host'
RENDER = HOST / 'audio/audiod_render'
WALK = Path(__file__).resolve().parent / 'player.walk'
KEYS_WALK = Path(__file__).resolve().parent / 'player-keys.walk'
FOLDER_WALK = Path(__file__).resolve().parent / 'player-folder.walk'
# The folder run's files: name, seconds, tone (Hz); sgold_audio's MIDI file is between them.
FOLDER_FILES = (('a-one.wav', 3, 523), ('b-two.wav', 4, 659), ('d-four.wav', 5, 784))
FOLDER_MIDI = 'c-three.mid'
FOLDER_TAGS = {b'INAM': b'The second song', b'IART': b'FW89 test', b'IPRD': b'The folder'}
BROKEN_WALK = Path(__file__).resolve().parent / 'player-folder-broken.walk'
BROKEN_DIR = '.x-broken'
BROKEN_PLAYABLE = (('a-start.wav', 20, 440), ('c-end.wav', 6, 880))
BROKEN_FILES = 50
PLAY_MIN = 0.99
S75_FADE_S = 2.5  # the stock graph fades in (doc/hw/dsp-audio-s75.md fact 14)
CARD_TONE = 'card-tone.wav'
STATUS = re.compile(r'media: status songs=(\d+) scanned=\d+ scanning=(\d)')
FORMAT = re.compile(r'audio: status state=\w+ pos=\d+ dur=\d+ track=\d+ format=(\d+) rate=(\d+)')
# audiod's format numbers (lib/tags enum tags_format) by file extension.
FORMATS = {'mp3': 1, 'm4a': 3, 'flac': 5, 'ogg': 6, 'wav': 7, 'amr': 8}
# Lossy files above 32 kHz (MP3, AAC, Vorbis at 44.1 kHz stereo) reach only 0.95-0.965 against
# the host render, through a fitted response too and at any volume, where 44.1 kHz WAV noise
# reaches 0.9995 (doc/audiod.md) and the mono and resampled samples 0.996-1.0: see
# doc/mediad.md, "Emulator results".
LOSSY, LOSSY_RATE, LOSSY_MIN = {'mp3', 'm4a', 'ogg'}, 32000, 0.93
# The S75's loudspeaker graph is a band-pass (doc/audiod.md) that a 64-tap fit follows only
# roughly on music (0.92-0.995); audiod_test checks its pipeline with noise in the passband.
S75_MIN = 0.9
LAG_PRESSES = 3
LAG_MAX_MS = 1000
LAG_AFTER_PLAYING_MS = 150
LAG_LINE = re.compile(r'lag: next ([^\r\n]*) ms rebuilds (\d+) frames (\d+)')
OPEN_WALK = Path(__file__).resolve().parent / 'player-open.walk'
OPEN_LINE = re.compile(r'lag: file ([^\r\n]*) ms rebuilds (\d+) frames (\d+)')
OPEN_SONGS, OPEN_OTHER = 200, 100
OPEN_SECONDS = 10
OPEN_COVER = 500     # px, a cover as phones' rippers embed it
# The key to Now playing on the panel: 170-340 ms on both boards, 520-690 ms while it waited for
# mediad's opens (doc/ui/README.md, "Opening a song"); room for a loaded host.
OPEN_MAX_MS = 500
OPEN_REBUILDS = 1    # Now playing built again for the events that follow (state, cover)
OPEN_CARD_MIB = 128
OPEN_WAIT_S = 15     # host seconds for the line, which the phone prints within LAG_WAIT_MS
FOLDER_NEXT_S = 1.5  # host seconds a folder's next file may take to play after the last one
# A 1 s hold gives about 4 repeats of 2 s (repeats every 150 ms after 500 ms, platform/input);
# the samples are 17-20 s long.
SEEK_HOLD_MS = 1000
SEEK_END_HOLD_MS = 4000
SEEK_MIN_GAIN_MS = 5000
SEEK_SLACK_MS = 3000  # playback goes on between the key and the status
SEEK_SETTLE_S = 1.5   # the seek happens at the release; audiod applies it in its own time
SEEK_WAIT_S = 20      # up to this long on a loaded host, where the 1.5 s is not enough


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


def tone(path, seconds, hz):
    """A stereo tone at 32 kHz, faded in and out."""
    rate = 32000
    t = np.arange(seconds * rate) / rate
    x = np.sin(2 * np.pi * hz * t) * 0.4 * np.minimum(1, np.minimum(t, t[-1] - t) / 0.05)
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes((np.stack([x, x], 1) * 32767).astype('<i2').tobytes())


def riff_tags(path, tags):
    """Appends a LIST/INFO chunk to a WAV file."""
    items = b''.join(k + struct.pack('<I', len(v) + 1) + v + b'\0' * (2 - len(v) % 2)
                     for k, v in tags.items())
    data = path.read_bytes() + b'LIST' + struct.pack('<I', len(items) + 4) + b'INFO' + items
    path.write_bytes(data[:4] + struct.pack('<I', len(data) - 8) + data[8:])


def folder_files(folder):
    for f, seconds, hz in FOLDER_FILES:
        tone(folder / f, seconds, hz)
    riff_tags(folder / 'b-two.wav', FOLDER_TAGS)
    sgold_audio.midi(folder / FOLDER_MIDI)
    (folder / 'notes.txt').write_text('not audio\n')
    y, x = np.mgrid[0:200, 0:200].astype(np.uint8)
    Image.fromarray(np.stack([x, y, 255 - x], 2)).save(folder / 'cover.png')


def fixture(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def open_card(img):
    """The open run's MMC card: OPEN_SONGS MP3s in /Music/Open and OPEN_OTHER in /.open, each
    OPEN_SECONDS of silent 128 kbit/s frames behind an ID3v2.3 tag with its album's JPEG cover,
    under long names. Made again when missing."""
    if img.exists():
        return img
    media = fixture('media_gen', 'test/fixtures/media/gen.py')
    card = fixture('card_gen', 'test/fixtures/card/gen.py')
    audio = media.mp3_frames(OPEN_SECONDS * 44100 // 1152)[0]
    with tempfile.TemporaryDirectory(dir=img.parent) as tmp:
        for folder, n in (('Music/Open', OPEN_SONGS), ('.open', OPEN_OTHER)):
            d = Path(tmp) / folder
            d.mkdir(parents=True)
            covers = {}
            for i in range(n):
                album = i // 10
                if album not in covers:
                    # A gradient under some grain: about 40 KB, as photos of sleeves are.
                    rng = np.random.default_rng(album)
                    y, x = np.mgrid[0:OPEN_COVER, 0:OPEN_COVER] / OPEN_COVER
                    rgb = np.stack([x, y, (x + y + album / 10) % 1], 2) * 220
                    rgb += rng.normal(0, 12, rgb.shape)
                    covers[album] = media.jpeg(media.Image.fromarray(
                        np.clip(rgb, 0, 255).astype(np.uint8)), quality=85)
                tag = media.id3v2(3, [
                    media.text_frame(3, 'TIT2', f'Song number {i + 1}'),
                    media.text_frame(3, 'TPE1', f'Artist {album}'),
                    media.text_frame(3, 'TALB', f'Album {album}'),
                    media.text_frame(3, 'TRCK', str(i % 10 + 1)),
                    media.frame(3, 'APIC', media.apic_body(3, 'image/jpeg', 3, '',
                                                           covers[album]))])
                name = f'{i + 1:03d} - Artist {album} - A song with a rather long title {i + 1}.mp3'
                (d / name).write_bytes(tag + audio)
        part = img.with_suffix('.tmp')
        size = OPEN_CARD_MIB << 20
        with open(part, 'wb') as f:
            f.truncate(size)
            f.write(card.mbr(size // card.SECTOR))
        card.run(['mkfs.vfat', '-F', '32', '-S', str(card.SECTOR), '-s', '2', '-n', 'FW89OPEN',
                  '--offset', str(card.PART_START), str(part),
                  str((size - card.PART_START * card.SECTOR) // 1024)], stdout=subprocess.DEVNULL)
        card.run(['mcopy', '-s', '-i', card.part_spec(part), str(Path(tmp) / 'Music'),
                  str(Path(tmp) / '.open'), '::'])
        part.rename(img)
    return img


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
        text = self.cmd('fw89 audio status', r'audio: status state=[^\r\n]*' + at.NL, 15)
        st = at.STATUS.search(text or '')
        fm = FORMAT.search(text or '')
        if not st or not fm:
            return None
        return {'state': st.group(1), 'pos': int(st.group(2)), 'dur': int(st.group(3)),
                'track': int(st.group(4)), 'format': int(fm.group(1)), 'rate': int(fm.group(2))}

    def hold(self, role, ms):
        return at.emu('key', self.name, f'{self.keys[role]}:{ms}')

    def media_status(self):
        m = STATUS.search(self.cmd('fw89 media status', r'media: status songs=[^\r\n]*' + at.NL,
                                   15) or '')
        return (int(m.group(1)), m.group(2) == '1') if m else None

    def wait_library(self, songs, timeout=120):
        deadline = emu.PhoneDeadline(self.name, timeout)
        while not deadline.expired():
            st = self.media_status()
            if st and not st[1] and st[0] >= songs:
                return st[0]
            time.sleep(1)
        return None

    def play_queue(self, timeout):
        """Polls audiod until it stops; returns the tracks it played, in order, as
        dicts of format, rate, dur and the last position seen."""
        seen, deadline = [], emu.PhoneDeadline(self.name, timeout)
        while not deadline.expired():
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
    if 'END held at start' in log.read_text(errors='replace') and not at.emu(
            'wait', name, '--serial', 'input: END released', '--timeout', 30):
        return False
    return uidemo.boot_screen_gone(name)


def check_capture(name, board, plays, failures, tail_seconds=None):
    """Finds each (label, reference, source rate) of PLAYS in the instance's capture, in
    order."""
    capture = audio.read_capture(ROOT / 'build/run' / name / 'audio.wav', failures, name)
    if capture is None:
        return
    rate, x = capture
    if tail_seconds is not None:
        cursor = max(0, len(x) - int(tail_seconds * rate))
    else:
        active = audio.active_segments(audio.mono(x), rate)
        cursor = max(0, int((active[0][0] - 1.0) * rate)) if active else 0
    skip = int(S75_FADE_S * rate) if board in ('s75', 'c81') else 0
    for label, wav, src_rate in plays:
        m = at.match(x, rate, wav.parent, wav.stem, cursor)
        if not m:
            failures.append(f'{label}: not found in the capture')
            continue
        s, t = m.s[skip:], m.t[skip:]
        if board in ('s75', 'c81'):
            # One loudspeaker (PMIC:MONO): both channels carry the mix, so the reference is mixed
            # too, as in audiod_test (card-tone.wav has a different chord on each side).
            s, t = (np.repeat(v.mean(axis=1, keepdims=True), 2, axis=1) for v in (s, t))
        want = PLAY_MIN
        if board in ('s75', 'c81'):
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
    """Every sample from the media command (All songs), no card."""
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
            emu.phone_sleep(name, 1)
        ph.audio('vol 20')
        ph.cmd('fw89 media all 0', r'media: all 0', 15)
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
    check_capture(name, a.board, plays, failures)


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
            emu.phone_sleep(name, 1)
        ph.key('center')
        played = ph.play_queue(refs[CARD_TONE][1] / 1000 + 30)
    finally:
        at.emu('stop', name)
    print(f'ui: card track played {played}')
    if not played or abs(played[0]['dur'] - refs[CARD_TONE][1]) > 100:
        failures.append(f'ui: the card track did not play ({played})')
        return
    # QEMU's WAV holds only the time the output was on, so the track is at the end.
    check_capture(name, a.board, [(f'card {CARD_TONE}', refs[CARD_TONE][0], 32000)], failures,
                  tail_seconds=refs[CARD_TONE][1] / 1000 + 3)


def keys_run(a, flash, songs, failures):
    """player-keys.walk on the samples alone."""
    name = f'{a.name}-keys'
    try:
        if not start(name, a.board, flash):
            failures.append('keys: no "fw89_main: ui" at boot')
            return
        found = Phone(name, a.board).wait_library(songs)
        if found != songs:
            failures.append(f'keys: library has {found} songs, want {songs}')
            return
        uidemo.walk(uidemo.Phone(name, a.board), a, ROOT / 'build/run' / name, failures, KEYS_WALK)
    finally:
        at.emu('stop', name)


def lag_steps(text, line=LAG_LINE):
    """The step times of a "lag:" line (None for a step that didn't happen) and its rebuilds."""
    m = line.search(text)
    if not m:
        return None, None
    f = m.group(1).split()
    return {f[i]: None if f[i + 1] == '-' else float(f[i + 1]) for i in range(0, len(f), 2)}, \
        int(m.group(2))


def lag_run(a, flash, failures):
    """Next in Now playing: the new song on the panel together with the start of its playback."""
    name = f'{a.name}-lag'
    ph = Phone(name, a.board)
    log = ROOT / 'build/run' / name / 'serial.log'
    try:
        if not start(name, a.board, flash):
            failures.append('lag: no "fw89_main: ui" at boot')
            return
        if not ph.wait_library(LAG_PRESSES + 1):
            failures.append('lag: no library')
            return
        for role in ('soft_left', 'center', 'center'):  # Music, Songs, the first song
            ph.key(role)
            emu.phone_sleep(name, 1.5)
        emu.phone_sleep(name, 2)
        for i in range(LAG_PRESSES):
            mark = len(log.read_bytes())
            ph.key('right')
            deadline, text = emu.PhoneDeadline(name, 30), ''
            while not deadline.expired() and not LAG_LINE.search(text):
                time.sleep(0.2)
                text = log.read_bytes()[mark:].decode(errors='replace')
            steps, rebuilds = lag_steps(text)
            if not steps:
                failures.append(f'lag: press {i + 1}: no "lag: next" line')
                continue
            print(f'lag: press {i + 1}: {LAG_LINE.search(text).group(0)}')
            flushed, playing, ring = steps.get('flushed'), steps.get('playing'), steps.get('ring')
            if flushed is None or playing is None:
                failures.append(f'lag: press {i + 1}: no new frame or no playback ({steps})')
                continue
            if flushed > LAG_MAX_MS:
                failures.append(f'lag: press {i + 1}: the new song shown {flushed} ms after the '
                                f'key (max {LAG_MAX_MS})')
            if flushed > playing + LAG_AFTER_PLAYING_MS:
                failures.append(f'lag: press {i + 1}: the new song shown {flushed - playing:.1f} '
                                f'ms after its playback started (max {LAG_AFTER_PLAYING_MS})')
            if ring is not None and ring < flushed:
                failures.append(f'lag: press {i + 1}: the frame waited for the decoder\'s ring '
                                f'(full at {ring}, shown at {flushed} ms)')
            if rebuilds > 1:
                failures.append(f'lag: press {i + 1}: {rebuilds} rebuilds of Now playing')
            emu.phone_sleep(name, 1)  # Left restarts a song after 3 s
        # Two at once: the first song's events come after mediad asked for the second.
        def now():
            line = ph.cmd('fw89 media now', r'media: now [^\r\n]*' + at.NL, 15) or ''
            m = re.search(r' pos=(\d+) .* state=(\w+) ', line)
            return (int(m.group(1)), m.group(2)) if m else None
        was = now()
        ph.key('left')
        ph.key('left')
        emu.phone_sleep(name, 3)
        if not was or now() != (was[0] - 2, 'playing'):
            failures.append(f'lag: two presses of Left at once: {was} became {now()}')
    finally:
        at.emu('stop', name)


def seek_run(a, flash, failures):
    """Left and Right held in Now playing: the song seeks (2 s per repeat at first) and stays."""
    name = f'{a.name}-seek'
    ph = Phone(name, a.board)
    try:
        if not start(name, a.board, flash):
            failures.append('seek: no "fw89_main: ui" at boot')
            return
        if not ph.wait_library(1):
            failures.append('seek: no library')
            return
        for role in ('soft_left', 'center', 'center'):  # Music, Songs, the first song
            ph.key(role)
            emu.phone_sleep(name, 1.5)
        emu.phone_sleep(name, 2)

        def settled(ok):
            """The status once OK(status) holds, or the last one after SEEK_WAIT_S: audiod applies a
            seek in its own time, and a loaded host stretches it past SEEK_SETTLE_S."""
            emu.phone_sleep(name, SEEK_SETTLE_S)
            deadline = emu.PhoneDeadline(name, SEEK_WAIT_S)
            st = ph.status()
            while st and not ok(st) and not deadline.expired():
                time.sleep(0.5)
                st = ph.status()
            return st
        before = ph.status()
        if not before or before['state'] != 'playing':
            failures.append(f'seek: nothing playing ({before})')
            return
        # Back first, so the samples (17-20 s) have room for the steps after it.
        ph.hold('left', SEEK_HOLD_MS)
        first = settled(lambda st: st['pos'] <= SEEK_SLACK_MS)
        print(f'seek: left held {SEEK_HOLD_MS} ms: {before["pos"]} -> {first and first["pos"]} ms')
        if not first or first['track'] != before['track']:
            failures.append(f'seek: left held changed the track ({before} -> {first})')
            return
        if first['pos'] > SEEK_SLACK_MS:
            failures.append(f'seek: left held from {before["pos"]} ms left it at {first["pos"]}')
        before = first
        ph.hold('right', SEEK_HOLD_MS)
        fwd = settled(lambda st: st['pos'] >= before['pos'] + SEEK_MIN_GAIN_MS)
        print(f'seek: right held {SEEK_HOLD_MS} ms: {before["pos"]} -> {fwd and fwd["pos"]} ms '
              f'of {before["dur"]}')
        if not fwd or fwd['track'] != before['track']:
            failures.append(f'seek: right held changed the track ({before} -> {fwd})')
            return
        if fwd['pos'] < before['pos'] + SEEK_MIN_GAIN_MS:
            failures.append(f'seek: right held reached {fwd["pos"]} ms from {before["pos"]}')
        ph.hold('left', SEEK_HOLD_MS)
        back = settled(lambda st: st['pos'] <= fwd['pos'] - SEEK_MIN_GAIN_MS + SEEK_SLACK_MS)
        print(f'seek: left held {SEEK_HOLD_MS} ms: {fwd["pos"]} -> {back and back["pos"]} ms')
        if not back or back['track'] != before['track']:
            failures.append(f'seek: left held changed the track ({fwd} -> {back})')
            return
        if back['pos'] > fwd['pos'] - SEEK_MIN_GAIN_MS + SEEK_SLACK_MS:
            failures.append(f'seek: left held went back only to {back["pos"]} ms from '
                            f'{fwd["pos"]}')
        # Held to the end: it stops a second short, so the song doesn't change under the key.
        ph.hold('right', SEEK_END_HOLD_MS)
        end = settled(lambda st: st['track'] != before['track'] or
                      st['pos'] >= before['dur'] - 1000 - SEEK_SLACK_MS)
        print(f'seek: right held {SEEK_END_HOLD_MS} ms: {back["pos"]} -> {end and end["pos"]} ms '
              f'of {back["dur"]}')
        if not end or end['track'] != before['track'] and end['pos'] > SEEK_SLACK_MS:
            failures.append(f'seek: right held to the end: {end}')
        elif end['track'] == before['track'] and end['pos'] < before['dur'] - 1000 - SEEK_SLACK_MS:
            failures.append(f'seek: right held to the end stopped at {end["pos"]} ms')
    finally:
        at.emu('stop', name)


class FolderRun(files_test.Run):
    """player-folder.walk, with its "@" lines."""
    WALK = FOLDER_WALK

    def status(self):
        out = self.cmd('audio status', r'audio: status state=[^\n]*\n', 15) or ''
        m = at.STATUS.search(out)
        return (m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4))) if m else None

    def action(self, where, op, arg):
        if op == 'played':
            want = [int(d) for d in arg.split()]
            seen, deadline, stopped = [], emu.PhoneDeadline(self.name, sum(want) / 1000 + 30), None
            while not deadline.expired():
                st = self.status()
                if st and (seen or st[0] == 'playing'):
                    if not seen or seen[-1][3] != st[3]:
                        seen.append(list(st))
                    seen[-1][0], seen[-1][1] = st[0], max(seen[-1][1], st[1])
                    # audiod stops around the MIDI file until mediad opens the next one: the end
                    # is a stop no next track follows.
                    if st[0] != 'stopped':
                        stopped = None
                    elif stopped is None:
                        stopped = emu.PhoneClock(self.name)
                    elif stopped.elapsed() > FOLDER_NEXT_S:
                        break
                time.sleep(0.3)
            print(f'player_test: folder played {seen}')
            # A WAV's duration is its frames: within a few ms of the seconds made.
            durs = [round(s[2] / 100) * 100 for s in seen]
            if durs != want:
                return self.fail(where, f'played tracks of {durs} ms, want {want}')
            if seen[-1][0] != 'stopped' or seen[-1][2] - seen[-1][1] > 200:
                return self.fail(where, f'the last did not stop at its end ({seen[-1]})')
            return True
        if op == 'track':
            want, deadline, st = int(arg), emu.PhoneDeadline(self.name, 10), None
            while not deadline.expired():
                st = self.status()
                if st and st[0] == 'playing' and abs(st[2] - want) < 100:
                    print(f'player_test: folder at the track of {want} ms ({st})')
                    return True
                time.sleep(0.2)
            return self.fail(where, f'no playing track of {want} ms (last {st})')
        return self.fail(where, f'unknown action @{op}')


class BrokenRun(FolderRun):
    """player-folder-broken.walk, on the phone player-folder.walk left."""
    WALK = BROKEN_WALK


def folder_run(a, flash, card, failures):
    """Files plays the first of four files outside the library; the folder follows."""
    name = f'{a.name}-folder'
    run = FolderRun(a, name, {})
    ph = Phone(name, a.board)
    try:
        if not start(name, a.board, flash, card):
            failures.append('folder: no "fw89_main: ui" at boot')
            return
        print(f'folder: library has {ph.wait_library(1)} songs')
        run.walk()
        if all('differs from' in f for f in run.failures):
            broken = BrokenRun(a, name, {})
            broken.phone = run.phone
            broken.walk()
            run.failures += broken.failures
        log = ROOT / 'build/run' / name / 'serial.log'
        if b'wdt: ui missed' in log.read_bytes():
            run.failures.append('the UI thread missed its watchdog heartbeat')
    finally:
        at.emu('stop', name)
    failures += [f'folder: {f}' for f in run.failures]


class OpenRun(files_test.Run):
    """player-open.walk, with its "@lag" lines."""
    WALK = OPEN_WALK

    def action(self, where, op, arg):
        if op != 'lag':
            return self.fail(where, f'unknown action @{op}')
        m = self.phone.wait(re.compile(OPEN_LINE.pattern.encode()), self.key_mark,
                            OPEN_WAIT_S)
        if not m:
            return self.fail(where, 'no "lag: file" line')
        text = m.group(0).decode(errors='replace')
        print(f'open: {arg}: {text}')
        steps, rebuilds = lag_steps(text, OPEN_LINE)
        flushed, playing = steps.get('flushed'), steps.get('playing')
        if flushed is None or playing is None:
            return self.fail(where, f'no frame or no playback ({steps})')
        if flushed > OPEN_MAX_MS:
            self.fail(where, f'Now playing shown {flushed} ms after the key (max {OPEN_MAX_MS})')
        if flushed > playing:
            self.fail(where, f'Now playing waited for the track to start ({flushed} ms, playing '
                             f'at {playing} ms)')
        if rebuilds > OPEN_REBUILDS:
            self.fail(where, f'{rebuilds} rebuilds of Now playing (max {OPEN_REBUILDS})')
        return True


def open_run(a, flash, card, failures):
    """Files opens songs of a large folder, in the library and outside it, on an MMC card."""
    name = f'{a.name}-open'
    run = OpenRun(a, name, {})
    ph = Phone(name, a.board)
    mmc = ROOT / 'build/run' / f'{name}.img'
    try:
        mmc.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(card, mmc)
        at.emu('stop', name)
        if not at.emu('start', name, '--device', f'siemens-{a.board}', '--flash', flash,
                      '--serial', '--', '-drive', f'if=none,id=mmc0,format=raw,file={mmc}',
                      '-device', 'emmc,drive=mmc0,bus=CARD') or \
                not at.emu('wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 180):
            failures.append('open: no "fw89_main: ui" at boot')
            return
        log = ROOT / 'build/run' / name / 'serial.log'
        if 'END held at start' in log.read_text(errors='replace'):
            at.emu('wait', name, '--serial', 'input: END released', '--timeout', 30)
        if not uidemo.boot_screen_gone(name):
            failures.append('open: the boot screen stayed up, or "Battery low" came up')
        print(f'open: library has {ph.wait_library(OPEN_SONGS, 300)} songs')
        run.walk()
    finally:
        at.emu('stop', name)
        mmc.unlink(missing_ok=True)
    failures += [f'open: {f}' for f in run.failures]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance prefix (default: player-test-<board>)')
    p.add_argument('--no-build', action='store_true',
                   help='use the existing image and host tools (build/host)')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    p.add_argument('--only', choices=['play', 'ui', 'lag', 'seek', 'folder', 'open', 'keys'],
                   help='run one of the instances')
    a = p.parse_args()
    a.name = a.name or f'player-test-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'player_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / a.board
    work = out / ('player-test-keys' if a.only == 'keys' else 'player-test')
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board])
        at.build_host_tools(['audiod_render'])
    elif not RENDER.exists():
        sys.exit(f'player_test: --no-build, but {RENDER.relative_to(ROOT)} does not exist')
    card = work / 'card'
    card_tone(card / 'Music' / CARD_TONE)
    folder_card = work / 'card-folder'
    folder_files(folder_card / '.folder')
    for f, seconds, hz in BROKEN_PLAYABLE:
        tone(folder_card / BROKEN_DIR / f, seconds, hz)
    for i in range(BROKEN_FILES):
        (folder_card / BROKEN_DIR / f'b-{i:02}.wav').write_text('not a WAV file\n' * 8)
    audio_dir = work / 'data'
    tracks = audio_dir / 'music/samples'
    run([sys.executable, ROOT / 'tools/samples/gen.py', '--out', tracks])
    (tracks / 'PROVENANCE').unlink()
    samples = sorted(f for f in tracks.iterdir() if f.name != 'PROVENANCE')
    refs = references(samples, work / 'ref')
    card_refs = references([card / 'Music' / CARD_TONE], work / 'ref')
    flash = work / 'flash.bin'
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board,
         '--base', Path(base).resolve(), '--data-dir', audio_dir, '--out', flash])
    failures = []
    if a.only in (None, 'play'):
        play_run(a, flash, refs, failures)
    if a.only in (None, 'ui'):
        ui_run(a, flash, card, {**refs, **card_refs}, failures)
    if a.only in (None, 'lag'):
        lag_run(a, flash, failures)
    if a.only in (None, 'seek'):
        seek_run(a, flash, failures)
    if a.only == 'keys':
        keys_run(a, flash, len(samples), failures)
    if a.only in (None, 'folder'):
        folder_run(a, flash, folder_card, failures)
    if a.only in (None, 'open'):
        open_run(a, flash, open_card(work / 'open-card.img'), failures)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: player-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
