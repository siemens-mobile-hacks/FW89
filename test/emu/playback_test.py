#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Music plays without a break while the phone is busy (doc/audiod.md, "Playback under load").

  test/emu/playback_test.py [--board el71] [--output speaker|headset|sbc|aac]
                            [--kinds mp3,aac,flac,wav,amr,awb]
                            [--loads quiet,keys,...] [--seconds 40] [--gsm off|on] [--no-build]
                            [--no-memory-timing] [--allow N] [--keep-wav] [--air STALL_MS,EVERY_S]
                            [--controls N] [--source card|data] [--spansion]

Plays noise that never repeats and follows the captured sound through it (tools/emu/continuity.py):
silence put in, sound left out or played twice fails, whatever the phone counts. The phone's own
counters are printed beside it, and a break they missed fails too. sbc and aac are a Bluetooth headset
with that codec: the sound is decoded from its packets, and its buffer must not run dry, although the
air takes its time and stands still now and then (test/emu/bt_air.py). Time is the phone's throughout, so
a busy host doesn't matter to the phone's own outputs. The simulated headset runs on the host: when that
returns the phone's buffers more than 60 ms late, a gap within 1.5 s after it is printed but doesn't fail.
The loads:

  quiet     nothing, the screen goes dark
  keys      the menu and lists are walked without a pause
  apps      programs are opened and closed
  data      /data is written, every program and erase of the flash held for HOLD_US
  erase     the same with the holds of a slow erase
  program   a reader suspends live NOR programs on /data and verifies the returned bytes
  card      a file on the card is written and read
  scan      the media library is scanned again and again
  radio     GSM is switched on and off
  volume    the volume goes up and down
  screen    the screen goes dark and comes back by a key
  picture   large pictures are opened
  java      a MIDlet that never rests is started and stopped
  usb       the cable is plugged and pulled
  mix       all of them by turns, for a long run

--part KIND runs a single format. The SGOLD NOR checks boot once per format with --part mp3-128
and --part wav, playing from internal flash (--source data).

--controls N instead plays a queue of the KINDS while the menu is walked and does N things to it:
pause, seek, next, previous, a song's end, a headset's plug. After each, the song and the place that are
heard must be the ones the phone reports, within 2 s.

--handover plays a tone of each kind to the headset instead, with GSM off, and with --gsm on switches
GSM on meanwhile: the packet channel of the GPRS attach takes the DSP, and the ARM goes on with the
song. The headset must get every sample once (the tone's phase), at the same level, without a click.
"""
import argparse
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import numpy as np  # noqa: E402

import audio  # noqa: E402
import bt_peer  # noqa: E402
import bt_air  # noqa: E402
import continuity  # noqa: E402
import emu  # noqa: E402
import uidemo  # noqa: E402
from audiod_test import EMU, NL, Phone, run  # noqa: E402
from bluetooth_test import check_screen  # noqa: E402
from phone_smoke import SGOLD, install, make_disk  # noqa: E402

KINDS = {
    'mp3': ('mp3', 44100, ['-c:a', 'libmp3lame', '-b:a', '320k']),
    'mp3-vbr': ('mp3', 44100, ['-c:a', 'libmp3lame', '-q:a', '2']),
    'mp3-128': ('mp3', 44100, ['-c:a', 'libmp3lame', '-b:a', '128k']),
    'mp3-48': ('mp3', 48000, ['-c:a', 'libmp3lame', '-b:a', '192k']),
    'aac': ('m4a', 44100, ['-c:a', 'aac', '-b:a', '256k']),
    'aac-48': ('m4a', 48000, ['-c:a', 'aac', '-b:a', '128k']),
    'flac': ('flac', 44100, ['-c:a', 'flac', '-sample_fmt', 's16']),
    'flac-48': ('flac', 48000, ['-c:a', 'flac', '-sample_fmt', 's16']),
    'amr': ('amr', 8000, ['enc-nb', '7']),
    'awb': ('awb', 16000, ['enc-wb', '8']),
    'wav': ('wav', 44100, ['-c:a', 'pcm_s16le']),
    # A cover of about 1 MB before the sound, as downloaded songs have.
    'mp3-art': ('mp3', 44100, ['-i', 'COVER', '-map', '0:a', '-map', '1:v', '-c:a', 'libmp3lame', '-b:a',
                               '320k', '-c:v', 'copy', '-id3v2_version', '3', '-disposition:v',
                               'attached_pic']),
}
# Keep the reference in the loudspeaker's passband (doc/audiod.md, "Tests").
BANDS = {board: (800, 1800) for board in ('s75', *SGOLD)}
LOADS = ('hold', 'quiet', 'keys', 'apps', 'data', 'erase', 'card', 'scan', 'volume')
MIX = ('keys', 'hold', 'data', 'apps', 'card', 'screen', 'picture', 'scan', 'volume', 'java', 'erase', 'radio',
       'usb')
WIRELESS = ('sbc', 'aac')
TONE_HZ = 997
TONE_DB = 0.5
CLICK_DB = 15


class Load:
    """Runs one load until stop()."""
    def __init__(self, ph, name, loads=MIX):
        self.ph, self.name, self.on, self.steps, self.loads = ph, name, True, 0, loads
        self.thread = threading.Thread(target=self.work, daemon=True)
        self.thread.start()

    def say(self, line, expect, timeout=60):
        if self.ph.cmd(f'fw89 {line}', expect + r'[^\r\n]*' + NL, timeout) is None:
            print(f'  no answer to {line}')

    def step(self):
        n = self.steps
        if self.name == 'mix':
            # Each for a few steps, so that every load also meets what the one before left behind.
            self.one(self.loads[n // 4 % len(self.loads)], n)
        else:
            self.one(self.name, n)

    def one(self, name, n):
        ph = self.ph
        if name == 'quiet':
            time.sleep(0.3)
        elif name == 'keys':
            # Retrace the menu moves and return home once. A second right softkey
            # invokes the idle shortcut, which can open the E71's power menu.
            walk = ['center', 'down', 'down', 'right', 'center', 'down', 'down', 'soft_right', 'up',
                    'up', 'left', 'soft_right']
            ph.key(walk[n % len(walk)])
            emu.phone_sleep(ph.name, 0.25)
        elif name == 'apps':
            # Not Music: closing it pauses the song (doc/ui/README.md).
            self.say(f'app-open {("files", "pictures", "settings", "calculator", "calendar")[n % 5]}',
                     'app-open: ')
            emu.phone_sleep(ph.name, 0.6)
            ph.key('soft_right')
            emu.phone_sleep(ph.name, 0.4)
        elif name in ('data', 'erase'):
            self.say(f'rww 4 {15000 if name == "data" else 100000}', 'rww: ops', 100)
        elif name == 'program':
            self.say('rww program', r'(?:rww: program|fs: FAIL)', 180)
        elif name == 'hold':
            # A thread above audiod keeps the CPU: as long as a slow handler might.
            self.say('cpu-hold 60 500 4' if n % 2 == 0 else 'cpu-hold 120 700 3', 'cpu-hold: ')
        elif name == 'card':
            self.say('fs write /card/load.bin 1500000 1' if n % 2 == 0 else
                     'fs check /card/load.bin 1500000 1',
                     'fs: (write|check|FAIL)', 120)
        elif name == 'scan':
            self.say('media rescan', r'media: rescan -?\d+')
            time.sleep(0.5)
        elif name == 'radio':
            self.say('radio on' if n % 2 == 0 else 'radio off', 'radio: ')
            emu.phone_sleep(ph.name, 4)
        elif name == 'volume':
            self.say(f'audio vol {(6, 9, 12, 9)[n % 4]}', r'audio: vol -?\d+')
        elif name == 'screen':
            emu.phone_sleep(ph.name, 14)
            ph.key('up')
        elif name == 'picture':
            self.say(f'app-open pictures /card/photo{n % 2}.jpg', 'app-open: ')
            emu.phone_sleep(ph.name, 2)
            ph.key('soft_right')
        elif name == 'java':
            self.say('java midlet /card/Java/busy.jar' if n % 2 == 0 else 'java stop', 'java: ')
            emu.phone_sleep(ph.name, 5 if n % 2 == 0 else 1)
        elif name == 'usb':
            ph.plug('data-cable' if n % 2 == 0 else ph.rest)
            emu.phone_sleep(ph.name, 4)

    def work(self):
        while self.on:
            self.step()
            self.steps += 1

    def stop(self):
        self.on = False
        self.thread.join(200)


def fixtures(board, kinds, seconds, tmp, tone=False, source='card'):
    made = {}
    for i, size in enumerate(('2048x1536', '1600x1200')):
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i', f'nullsrc=s={size},geq=random(1)*255:128:128',
                        '-frames:v', '1', '-q:v', '6', tmp / f'card/photo{i}.jpg'], check=True)
    (tmp / 'card/Java').mkdir()
    shutil.copy(ROOT / 'test/java/busy.jar', tmp / 'card/Java')
    for seed, kind in enumerate(kinds, 1):
        ext, rate, options = KINDS[kind]
        src, out, ref = tmp / f'{kind}.src.wav', tmp / source / f'{kind}.{ext}', tmp / f'{kind}.ref.wav'
        sound = continuity.noise(seconds, rate, BANDS.get(board, (300, 6000)), seed, 0.2)
        if tone:
            sound = 0.5 * np.sin(2 * np.pi * TONE_HZ / rate * np.arange(seconds * rate))
            sound = np.column_stack((sound, sound))
        audio.write_wav(src, rate, sound)
        cover = tmp / 'card/photo0.jpg'
        options = [cover if o == 'COVER' else o for o in options]
        ffmpeg = ['ffmpeg', '-v', 'error', '-y', '-i']
        if kind in ('amr', 'awb'):
            raw = tmp / f'{kind}.raw'
            subprocess.run([*ffmpeg, src, '-ac', '1', '-f', 's16le', raw], check=True)
            subprocess.run([ROOT / 'build/host/audio/amrtool', *options, '0', raw, out], check=True)
        else:
            subprocess.run([*ffmpeg, src, *options, out], check=True)
        subprocess.run([*ffmpeg, out, '-c:a', 'pcm_s16le', ref], check=True)
        made[kind] = (f'/{source}/{out.name}', ref)
    return made


def counters(ph):
    text = ph.stats()
    return {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', text)}, text


def alive(name):
    return emu.phone_us(name) is not None


def wireless(sound, name, rate, tmp, kind, load, keep):
    """What the headset got: (rate, samples, what is wrong with it)."""
    media = sound.take()
    if not media:
        return rate, None, ['no packets'], None
    out = tmp / 'heard.wav'
    bt_air.decode(media, out)
    heard = bt_air.follow(media, rate)
    held = [(a, b) for a, b in list(sound.air.held) if b >= media[0][0]]
    dry = [t for t in heard.dry if not sound.air.excuses(t)]
    stopped = [b for _, b in list(sound.air.stopped) if b >= media[0][0]]
    print(f'  headset: {len(media)} packets, {heard.length:.1f} s, {heard.lost} lost, buffer ran dry '
          f'{len(heard.dry)} times, lowest {heard.low_ms} ms')
    if dry:
        print('  dry at ' + ', '.join(f'{t - media[0][0]:.2f} s' for t in dry[:20]))
    if held:
        print(f'  the host held the headset up {len(held)} times, for up to '
              f'{max(b - a for a, b in held) * 1000:.0f} ms: '
              f'{sum(bt_air.near(t, held) for t in heard.dry)} of these gaps')
    if stopped:
        print(f'  the radio stood still {len(stopped)} times for {sound.air.stall:.1f} s: '
              f'{sum(bt_air.near(t, sound.air.stopped) for t in heard.dry)} of these gaps')
    if keep:
        shutil.copy(out, ROOT / 'build/run' / name / f'{kind}-{load}.wav')
    bad = [f'{heard.lost} packets lost'] * bool(heard.lost) + [f'ran dry {len(dry)} times'] * bool(dry)
    return *audio.read_wav(out), bad, lambda s: sound.air.excuses(heard.when(s))


def filters(ph):
    line = ph.cmd('fw89 dsp-info', r'dsp-info: filters [^\r\n]*' + NL, 15)
    sbc = ph.cmd('fw89 dsp-info', r'dsp-info: sbc frames=\d+ ', 15)
    return {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', (line or '') + ' ' + (sbc or ''))}


def scenario(ph, kind, load, fixture, a, wav, sound=None):
    """The breaks heard, or None if the song did not play."""
    path, ref = fixture
    before = filters(ph) if a.check_filters else {}
    ph.cmd('fw89 audio stats reset', r'audio: stats -?\d+', 15)
    log = (ph.dir / 'serial.log').stat().st_size
    if sound:
        sound.take()
    start = wav.stat().st_size if wav.exists() else 0
    if ph.audio(f'play {path}') != 0:
        return None
    # The load begins under way: a start under load is a case of its own.
    emu.phone_sleep(ph.name, 1)
    work = Load(ph, load, ph.loads)
    deadline, state = emu.PhoneDeadline(ph.name, a.seconds + 30), None
    emu.phone_sleep(ph.name, a.seconds - 3)
    while not deadline.expired():
        state = ph.status()
        if state and state['state'] != 'playing':
            break
        time.sleep(0.3)
    work.stop()
    emu.phone_sleep(ph.name, 0.5)
    state = ph.status() or state
    counted, text = counters(ph)
    ref_rate, r = audio.read_wav(ref)
    bad, excused = [], lambda s: False
    if sound:
        rate, part, bad, excused = wireless(sound, ph.name, 44100, ref.parent, kind, load, a.keep_wav)
        if part is None:
            return bad
    else:
        rate, x = audio.read_wav(wav)
        part = x[max(0, start - 44) // 4:]
        if a.keep_wav:
            audio.write_wav(wav.with_name(f'{kind}-{load}.wav'), rate, part)
    if a.check_filters:
        after = filters(ph)
        delta = {k: after[k] - before[k] for k in before.keys() & after.keys()}
        print(f'  DSP: {delta}')
        for key in ({'amr': 'pitch_nb', 'awb': 'pitch_wb'}.get(kind),
                    {'aac': 'aac_corr', 'sbc': 'frames'}.get(a.output)):
            if key and delta.get(key, 0) <= 0:
                bad.append(f'no DSP {key}')
    report = continuity.follow(part, rate, r, ref_rate)
    print(f'{kind} {load} ({work.steps} steps): {report}')
    print(f'  phone: {text.strip()}')
    text = (ph.dir / 'serial.log').read_bytes()[log:].decode(errors='replace')
    if load == 'program':
        suspends = re.findall(r'rww: program [^\r\n]*? ([1-9]\d*) suspends, longest \d+ us, right OK', text)
        if not suspends or len(suspends) != work.steps:
            bad.append(f'{len(suspends)} verified program runs for {work.steps} steps')
        print(f'  NOR: {sum(map(int, suspends))} program suspends')
    if 'telephony: radio on -' in text or 'dsp: hung' in text:
        bad.append('the DSP failed')
    short = a.seconds - 1.0 - report.played
    heard = [e for e in report.events if e.kind != 'lost' and not excused(e.at)]
    for line in re.findall(r'audiod: (?:local|bluetooth) ms[^\r\n]*', text):
        print(f'  log: {line[8:]}')
        if gaps := int(re.search(r'gaps=(\d+)', line)[1]):
            counted['gaps'] = counted.get('gaps', 0) + gaps
    if short > 1:
        bad.append(f'{short:.1f} s of the song missing')
    if len(heard) > a.allow:
        bad.append(f'{len(heard)} breaks')
    if heard and not counted.get('underruns') and not counted.get('gaps'):
        bad.append('the phone counted none')
    if not state or state['state'] != 'stopped':
        bad.append(f'state {state}')
    return bad


def follow_tone(x, rate):
    """Of every 2 ms: level (dB of the median), place against an unbroken tone (samples), and what
    isn't the tone (dB of it)."""
    n = rate // 500
    x = x[:len(x) // n * n].reshape(-1, n)
    t = 2 * np.pi * TONE_HZ / rate * np.arange(x.size).reshape(x.shape)
    found = np.empty((len(x), 2))
    rest = np.empty(len(x))
    for i, part in enumerate(x):
        basis = np.column_stack((np.cos(t[i]), np.sin(t[i])))
        found[i] = np.linalg.lstsq(basis, part, rcond=None)[0]
        rest[i] = np.sqrt(np.mean((part - basis @ found[i]) ** 2))
    level = np.hypot(*found.T)
    typical = np.median(level)
    z = found[:, 1] + 1j * found[:, 0]
    place = np.unwrap(np.angle(z * np.conj(np.median(z.real[:250]) + 1j * np.median(z.imag[:250]))))
    return (20 * np.log10(np.maximum(level, 1e-9) / typical), place * rate / (2 * np.pi * TONE_HZ),
            20 * np.log10(np.maximum(rest, 1e-9) / typical))


def handover(ph, kind, fixture, a, sound):
    """What is wrong with a tone that the headset gets while GSM comes on."""
    ph.cmd('fw89 radio off', r'radio: [^\r\n]*' + NL, 30)
    emu.phone_sleep(ph.name, 3)
    log = (ph.dir / 'serial.log').stat().st_size
    sound.take()
    if ph.audio(f'play {fixture[0]}') != 0:
        return ['did not play']
    emu.phone_sleep(ph.name, 3)
    status = ph.cmd('fw89 audio status', r'audio: status [^\r\n]*direct=[^\r\n]*' + NL, 15) or ''
    if 'direct=1' not in status:
        return [f'not on the DSP: {status}']
    if a.gsm == 'on':
        ph.cmd('fw89 radio on', r'radio: [^\r\n]*' + NL, 30)
    deadline = emu.PhoneDeadline(ph.name, a.seconds + 30)
    while (ph.status() or {}).get('state') != 'stopped':
        if deadline.expired():
            return ['did not end']
        time.sleep(0.5)
    emu.phone_sleep(ph.name, 0.5)
    rate, x, bad, excused = wireless(sound, ph.name, 44100, fixture[1].parent, kind, 'handover', a.keep_wav)
    if x is None:
        return bad
    text = (ph.dir / 'serial.log').read_bytes()[log:].decode(errors='replace')
    left = 'direct output off' in text
    for line in re.findall(r'(?:audiod: |telephony: gprs pdch)[^\r\n]*', text):
        print(f'  log: {line}')
    x = audio.mono(x)
    played = len(x) / rate
    edge = rate // 2
    level, place, rest = follow_tone(x[edge:-edge], rate)
    moved = np.abs(place) > 0.5
    print(f'{kind} handover: left the DSP {left}, {played:.2f} s, level {level.min():+.2f} to '
          f'{level.max():+.2f} dB, moved {place[np.argmax(np.abs(place))]:+.2f} samples, '
          f'{np.count_nonzero(moved) * 2} ms of it, noise {np.median(rest):.0f} dB, at most '
          f'{rest.max():.0f} dB at {np.argmax(rest) / 500 + 0.5:.3f} s')
    if a.gsm == 'on' and not left:
        bad.append('no packet channel took the DSP')
    if abs(played - a.seconds) > 0.1:
        bad.append(f'{played:.2f} s of {a.seconds} s')
    if np.abs(level).max() > TONE_DB:
        bad.append('the level moved')
    if moved.any():
        bad.append('samples lost or repeated')
    if rest.max() > np.median(rest) + CLICK_DB:
        bad.append('a click')
    return bad


def now(ph):
    out = ph.cmd('fw89 media now', r'media: now track=[^\r\n]*' + NL, 20) or ''
    m = re.search(r'pos=(-?\d+) len=\d+ state=(\w+) position=(\d+)', out)
    return (int(m[1]), m[2], int(m[3]) / 1000) if m else None


def tail(wav, seconds):
    with wav.open('rb') as f:
        head = f.read(44)
        rate, size = struct.unpack_from('<I', head, 24)[0], int(seconds * struct.unpack_from('<I', head, 24)[0]) * 4
        end = 44 + (wav.stat().st_size - 44) // 4 * 4
        f.seek(max(44, end - size))
        return rate, np.frombuffer(f.read(size), '<i2').reshape(-1, 2).mean(axis=1) / 32768


def heard_as_told(ph, wav, refs, want):
    """Until the captured sound is the song and place that the phone tells: seconds, or what is wrong."""
    t0, last = emu.phone_us(ph.name), None
    deadline = emu.PhoneDeadline(ph.name, 6)
    while not deadline.expired():
        a = now(ph)
        rate, x = tail(wav, 0.3)
        b = now(ph)
        took = ((emu.phone_us(ph.name) - t0) % (1 << 32)) / 1e6
        found = [audio.correlate(r, 1, x, 1) for r in refs]
        best = max(range(len(refs)), key=lambda i: found[i].ncc)
        place = (found[best].offset + len(x)) / rate
        last = f'phone {a}..{b}, heard song {best} at {place:.2f} s, ncc {found[best].ncc:.2f}'
        # mediad's position moves once a second.
        told = a and b and a[1] == b[1] == 'playing' and a[0] == b[0] and a[2] - 0.5 < place < b[2] + 1.6
        if told and best == a[0] and found[best].ncc > 0.4 and want in (None, best):
            return took
    return last


def controls(ph, a, refs, wav, seconds):
    rng, bad, slowest, done = random.Random(1), [], 0, {}
    if ph.cmd('fw89 media all 0', 'media: all 0' + NL, 30) is None:
        return ['no queue']
    keys, plugged = Load(ph, 'keys'), a.output == 'headset'
    try:
        for i in range(a.controls + 1):
            state = now(ph)
            song, want = state[0] if state else 0, None
            over = not state or state[1] == 'stopped' or (song + 1 == len(refs) and state[2] > seconds - 9)
            what = 'start' if not i or over else rng.choice(['pause', 'seek', 'next', 'prev', 'end', 'plug'])
            if what == 'pause':
                ph.audio('pause')
                emu.phone_sleep(ph.name, rng.choice((0.05, 0.5, 6)))
                ph.audio('resume')
            elif what == 'seek':
                ph.audio(f'seek {rng.randrange(1000, (seconds - 9) * 1000)}')
            elif what == 'next' and song + 1 < len(refs):
                want = song + 1
                ph.cmd('fw89 media next', r'media: next -?\d+' + NL, 20)
            elif what == 'prev':
                # Within the first seconds it goes to the song before, later to the start.
                ph.cmd('fw89 media prev', r'media: prev -?\d+' + NL, 20)
            elif what == 'end' and song + 1 < len(refs):
                want = song + 1
                ph.audio(f'seek {(seconds - 1) * 1000 - 500}')
                emu.phone_sleep(ph.name, 2.5)
            elif what == 'plug':
                plugged = not plugged
                ph.plug('headset-stereo' if plugged else 'none')
                emu.phone_sleep(ph.name, 1.5)
                if not plugged:  # which pauses, as it should
                    ph.audio('resume')
            elif i:  # the start again, also when the queue has ended
                ph.cmd('fw89 media all 0', 'media: all 0' + NL, 30)
                want = 0
            got = heard_as_told(ph, wav, refs, want)
            done[what] = done.get(what, 0) + 1
            if isinstance(got, str):
                bad.append(f'{i} {what}: {got}')
                print('  ', bad[-1])
            else:
                slowest = max(slowest, got)
    finally:
        keys.stop()
    print(f'controls: {done}, heard after {slowest:.2f} s at most, {len(bad)} wrong')
    return bad


def session(a, name, tmp, files, failures, path=None, sock=None):
    clock = radio = sound = None
    extra = [] if a.gsm == 'on' else ['--gsm', 'off']
    if path:
        # The link starts long after the emulator: the clock reads nothing until then.
        clock = bt_air.Clock(name)
        emu.phone_us = clock.us
        stall, every = map(float, a.air.split(','))
        radio = bt_air.Radio(tmp / 'air', path, clock, stall, every)
        extra += ['--bt-socket', tmp / 'air']
    device = f'siemens-{a.board}' + ('+spansion' if a.spansion else '')
    run(EMU + ['start', name, '--device', device, '--flash', tmp / 'flash.bin', '--serial',
               '--wav', '--sdcard', tmp / 'card', *extra])
    try:
        ph = Phone(name, a.board, uidemo.SGOLD_KEYS if a.board in SGOLD else None)
        # An empty one when the cable is pulled: a wired headset stays.
        ph.rest = 'headset-stereo' if a.output == 'headset' else 'none'
        ph.loads = [x for x in MIX if not (x == 'usb' and a.output == 'headset')]
        if not ph.cmd('', r'fw89_main: ui 0', 240) and 'fw89_main: ui 0' not in \
                (ph.dir / 'serial.log').read_text(errors='replace'):
            raise RuntimeError('no boot')
        emu.phone_sleep(name, 5)
        if a.output == 'headset' and not ph.plug('headset-stereo'):
            raise RuntimeError('no headset')
        if path:
            # Here and not in a process of its own, so that the radio's clock misses one reading only.
            def key(role):
                with clock.monitor:
                    emu.monitor(name, f'sendkey {ph.keys[role]} 120')
                emu.phone_sleep(name, 0.62)
            ph.key = key
            sound = bt_air.Sound(sock)
            sound.clock, sound.air = clock, radio
            keys = uidemo.Phone(name, a.board)
            if err := keys.command('test-cfg trace=1 hold=1 noanim=1 lang=en theme=dark'):
                raise RuntimeError(err)
            bt_air.connect(keys, sound, check_screen)
            bt_air.choose(keys, sound, a.output)
            while keys.path != 'home':  # the loads' keys start there, away from Disconnect
                if err := keys.key('soft_right'):
                    raise RuntimeError(err)
        ph.audio('vol 12')
        if a.controls:
            wav = ph.dir / 'audio.wav'
            order = sorted(files.values())
            deadline = emu.PhoneDeadline(name, 60)
            while not re.search(rf'songs={len(files)} \S+ scanning=0', ph.cmd(
                    'fw89 media status', r'media: status [^\r\n]*' + NL, 20) or '') and not deadline.expired():
                time.sleep(0.5)
            ph.audio(f'play {order[0][0]}')  # so that the capture has a header
            emu.phone_sleep(name, 1)
            rate = tail(wav, 0.1)[0]
            refs = [audio.mono(audio.resample(*reversed(audio.read_wav(ref)), rate)) for _, ref in order]
            failures += controls(ph, a, refs, wav, a.seconds)
            return
        for kind in a.kinds.split(','):
            if not alive(name):
                raise RuntimeError('the phone is off')
            if a.handover:
                bad = handover(ph, kind, files[kind], a, sound)
                sound.check()
                failures += [f'{kind} handover: {", ".join(bad)}'] * bool(bad)
                sys.stdout.flush()
                continue
            for load in a.loads.split(','):
                bad = scenario(ph, kind, load, files[kind], a, ph.dir / 'audio.wav', sound)
                if bad is None:
                    bad = ['did not play']
                if sound:
                    sound.check()
                if bad:
                    failures.append(f'{kind} {load}: {", ".join(bad)}')
                    print('  FAIL', failures[-1])
                sys.stdout.flush()
        if radio:
            print(f'air: {radio.packets} packets, {radio.stalls} stalls')
    finally:
        subprocess.run([*map(str, EMU), 'stop', name], check=False)
        if radio:
            clock.on = False
            radio.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--board', default='el71')
    ap.add_argument('--spansion', action='store_true', help='use the S75 or C81 Spansion flash pair')
    ap.add_argument('--name')
    ap.add_argument('--output', choices=('speaker', 'headset', *WIRELESS), default='speaker')
    ap.add_argument('--source', choices=('card', 'data'), help='where to play the test tracks from')
    ap.add_argument('--kinds', '--part', default='mp3,aac,flac,wav')
    ap.add_argument('--loads', default=','.join(LOADS))
    ap.add_argument('--seconds', type=int, default=40)
    ap.add_argument('--gsm', choices=('off', 'on'), default='off')
    ap.add_argument('--allow', type=int, default=0)
    ap.add_argument('--no-build', action='store_true')
    ap.add_argument('--no-memory-timing', action='store_true')
    ap.add_argument('--check-filters', action='store_true', help='require DSP AMR and Bluetooth filters')
    ap.add_argument('--keep-wav', action='store_true')
    ap.add_argument('--cfg', default='', help='lines of fw89-test.cfg, separated by ";"')
    ap.add_argument('--controls', type=int, default=0, metavar='N')
    ap.add_argument('--handover', action='store_true', help='a tone to the headset while GSM comes on')
    ap.add_argument('--air', default='150,5', help='a headset: the air stands still for MS every S seconds; '
                    'after more than 500 ms the sound must be whole again within 1.5 s')
    a = ap.parse_args()
    if a.spansion and a.board not in ('s75', 'c81'):
        ap.error('--spansion needs --board s75 or c81')
    if a.handover and a.output != 'sbc':
        ap.error('--handover needs --output sbc')
    name = a.name or f'{ROOT.name}-playback-{a.board}'
    var = f'FW89_FULLFLASH_{a.board.upper()}'
    if not os.environ.get(var):
        print(f'skipped {a.board}: {var} not set')
        return 77
    target = 'sgold-132x176' if a.board in SGOLD else a.board
    if not a.no_memory_timing:
        os.environ['PMB887X_MEMORY_TIMING'] = '1'
    fw89 = [sys.executable, ROOT / 'tools/fw89.py']
    if not a.no_build:
        run(fw89 + ['build', '--board', target])
    failures = []
    with tempfile.TemporaryDirectory(prefix='fw89-play-', dir=ROOT / 'build') as tmp:
        tmp = Path(tmp)
        for d in ('data', 'card'):
            (tmp / d).mkdir()
        (tmp / 'card/fw89-test.cfg').write_text(a.cfg.replace(';', '\n') + '\n')
        source = a.source or ('data' if a.board == 's68' or a.board in SGOLD else 'card')
        files = fixtures(a.board, a.kinds.split(','), a.seconds, tmp, a.handover, source)
        if a.board in SGOLD:
            install(a.board, Path(os.environ[var]), ROOT / 'build' / target, tmp / 'flash.bin')
            make_disk(a.board, tmp / 'flash.bin', tmp / 'data')
        else:
            run(fw89 + ['flash', '--board', a.board, '--base', os.environ[var],
                        '--out', tmp / 'flash.bin', '--data-dir', tmp / 'data'])
        if a.output not in WIRELESS:
            session(a, name, tmp, files, failures)
        else:
            with bt_peer.peer(tmp / 'net', expose_socket=True) as (path, sock):
                bt_peer.command(sock, 0x0c24, bytes.fromhex('180404'))
                session(a, name, tmp, files, failures, path, sock)
    for f in failures:
        print('FAIL', f)
    print(f'playback: {len(failures)} failures')
    return bool(failures)


if __name__ == '__main__':
    sys.exit(main())
