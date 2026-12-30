#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the same dsp-bench as on a handset, then read the FAT report and audio capture.

Without a cell: on a handset too the network settles first, and a packet channel through a whole
play leaves the DSP nothing to do. aac_dsp_test.py --handover plays through packet channels.
"""
import argparse
import os
import sys
from pathlib import Path

import video_test as v
from flac_dsp_test import ROOT, audio, run, sine_purity

sys.path.insert(0, str(ROOT / 'tools'))
import dsp_profile_media as media
import dsp_profile_report as report


CASES = {'quick': 12, 'audio': 38, 'video': 38, 'all': 74,
         'helix-audio': 34, 'helix-video': 18, 'helix': 50}


def check_report(path, wav, suite):
    text = path.read_text()
    lines, failed = report.summarize(text)
    _, cases, done = report.parse(text)
    for line in lines:
        if 'FAIL' in line or 'gain=' in line:
            print(line)
    count = CASES[suite]
    if done or failed or len(cases) != count:
        raise ValueError(f'check {path} ({len(cases)}/{count} cases)')
    durations = []
    for c in cases:
        meta = c['case']
        if meta['kind'] == 'idle':
            continue
        durations.append(3 if meta['kind'] == 'audio' else 12)
        if meta['load'] == 'trace':
            if meta['kind'] == 'audio' and 'hash' not in c:
                raise ValueError('missing offline checksum')
            if not c.get('trace'):
                raise ValueError('missing DSP counters')
            for row in c['trace']:
                if row['id'] in (55, 56, 57, 58, 59) and row['irq'] != row['threads'] + row['chain']:
                    raise ValueError(f'incomplete IRQ accounting {row}')
    failures = []
    capture = audio.read_capture(wav, failures, 'dsp-bench')
    if capture is None:
        raise ValueError(failures[0])
    rate, samples = capture
    spans = [s for s in audio.tone_spans(samples, rate, 997) if s.end - s.start > 0.25]
    if len(spans) != len(durations):
        raise ValueError(f'{len(spans)} tones for {len(durations)} plays')
    worst = 1.0
    for i, (span, seconds) in enumerate(zip(spans, durations)):
        if span.gaps or abs(span.end - span.start - seconds) > 0.25:
            raise ValueError(f'play {i + 1}, expected {seconds} s of tone, got {span}')
        if suite.startswith('helix'):
            segment = samples[int(span.start * rate):int(span.end * rate)]
            freq = audio.dominant_frequency(segment, rate)
            channels = segment.T if segment.ndim == 2 else [segment]
            purity = min(sine_purity(channel, rate, freq) for channel in channels)
            if abs(freq - 997) > 10 or purity < 0.98:
                raise ValueError(f'play {i + 1}, distorted tone {freq:.2f} Hz, purity {purity:.5f}')
            worst = min(worst, purity)
    if suite.startswith('helix'):
        print(f'capture: minimum tone purity {worst:.5f}')
    print(f'PASS {len(cases)} cases, {len(spans)} continuous tones, {path}')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=('el71', 's75', 'c81'), required=True)
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--name')
    p.add_argument('--suite', choices=CASES, default='quick')
    a = p.parse_args()
    os.environ['PMB887X_MEMORY_TIMING'] = '1'
    name = a.name or 'dsp-bench-' + a.board
    work = ROOT / 'build' / (a.board) / Path(name).name
    flash, card = work / 'flash.bin', work / 'card.img'
    folder = ROOT / 'build/run' / name
    base = os.getenv('FW89_FULLFLASH_' + a.board.upper())
    if not base:
        return 77
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board])
    (work / 'empty').mkdir(parents=True, exist_ok=True)
    media.generate(work / 'media', True)
    v.make_card(card, work / 'empty')
    for src, dst in [('Audio', '::'), ('Videos/dsp', '::/Videos/')]:
        v.files_test.mtools(['mcopy', '-s', '-i', v.gen.part_spec(card), str(work / 'media' / src), dst])
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board,
         '--base', Path(base).resolve(), '--out', flash])
    try:
        if not v.start(name, a.board, flash, card, ('--gsm', 'off')):
            raise ValueError('boot or card mount failed')
        if a.suite == 'quick':
            # Pausing or leaving Music doesn't release its track. Check the
            # refusal preserves playback state, then use the handset workaround.
            for cmd, expected in [
                ('audio open /card/Audio/dsp/a16.aac', 'audio: open 0'),
                ('dsp-bench quick', 'dsp-bench: audio paused, run audio stop first'),
                ('audio status', 'audio: status state=paused'),
                ('audio stop', 'audio: stop 0'),
                ('audio status', 'audio: status state=stopped'),
            ]:
                if not v.uidemo.emu_ok('serial', name, '--send', 'fw89 ' + cmd + r'\r',
                                       '--expect', expected, '--timeout', 15):
                    raise ValueError(f'failed benchmark setup command {cmd}')
        if not v.uidemo.emu_ok('serial', name, '--send', 'fw89 dsp-bench ' + a.suite + r'\r',
                               '--expect', r'dsp-bench: start ', '--timeout', 30):
            raise ValueError('command failed')
        if not v.uidemo.emu_ok('wait', name, '--serial', r'dsp-bench: done ', '--timeout',
                               480 if a.suite == 'quick' else 2400):
            raise ValueError('benchmark timed out')
    finally:
        v.uidemo.emu_ok('stop', name)
    path = work / 'dsp001.txt'
    v.files_test.mtools(['mcopy', '-o', '-i', v.gen.part_spec(folder / 'sdcard.img'),
                         '::/dsp001.txt', str(path)])
    check_report(path, folder / 'audio.wav', a.suite)


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError) as e:
        sys.exit(f'FAIL {e}')
