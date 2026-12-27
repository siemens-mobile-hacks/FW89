#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Measure S75 MIDlet startup and replay keypad routes on original JARs.

  test/emu/java_play.py --list
  test/emu/java_play.py ROOT --startup-only --out tmp/startup --jobs 2
  test/emu/java_play.py ROOT --games 1 2 --out tmp/play-test --jobs 2

Build the S75 debug image first, or supply --flash. Each game gets a fresh phone
and card. Compare sheet.png with the action described in the route. A completed
run only means the inputs were sent. Animated menus also produce graphics stats.
See doc/java.md for the route syntax and measurements.
"""
import argparse
import csv
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from java_corpus import CRASH, Phone, ROOT, THROWN
import emu

STARTUP = r'javad: startup pre (\d+) scan (\d+) first (\d+) ms'
ROUTES = Path(__file__).with_suffix('.json')
KEYS = dict(zip('lrudabcf*#', ('left', 'right', 'up', 'down', 'soft_left', 'soft_right',
                              'center', '5', 'star', 'hash')))
KEYS.update({str(i): str(i) for i in range(10)})


def actions(sequence):
    for word in sequence.split():
        if word == 's':
            yield word, None, 0
        elif re.fullmatch(r'w[0-9]+(?:\.[0-9]+)?', word):
            yield word, None, float(word[1:])
        else:
            chord, colon, ms = word.partition(':')
            keys = chord.split('+')
            if (any(k not in KEYS for k in keys) or len(set(keys)) != len(keys)
                    or colon and not re.fullmatch(r'[1-9][0-9]*', ms)):
                raise ValueError(f'invalid input {word!r}')
            yield word, [KEYS[k] for k in keys], int(ms or 100)


def routes(path):
    by_id = {}
    for route in json.loads(path.read_text()):
        i = route['id']
        if type(i) is not int or i < 0 or i in by_id:
            raise ValueError(f'invalid or duplicate game ID {i}')
        for field in ('title', 'status', 'evidence', 'setup', 'play'):
            if not isinstance(route.get(field), str) or not route[field].strip():
                raise ValueError(f'missing {field} for {i}')
        if not re.fullmatch('[a-f0-9]{64}', route['sha256']):
            raise ValueError(f'bad JAR digest for {i}')
        list(actions(route['setup']))
        steps = list(actions(route['play']))
        if not any(keys for _, keys, _ in steps):
            raise ValueError(f'no play inputs for {i}')
        by_id[i] = route
    return by_id


def digest_of(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def locate(root, selected):
    """A moved or renamed archive and duplicate versions should be unambiguous."""
    want = {r['sha256'] for r in selected}
    found = {}
    for jar in sorted(root.rglob('*')):
        if jar.suffix.lower() == '.jar' and jar.is_file():
            digest = digest_of(jar)
            if digest in want:
                found.setdefault(digest, jar)
                if len(found) == len(want):
                    break
    return found


def sheet(folder, pictures):
    from PIL import Image, ImageDraw
    if not pictures:
        return
    cols = min(6, len(pictures))
    image = Image.new('RGB', (138 * cols, 198 * ((len(pictures) + cols - 1) // cols)), '#222222')
    draw = ImageDraw.Draw(image)
    for i, (file, label) in enumerate(pictures):
        x, y = i % cols * 138, i // cols * 198
        with Image.open(file) as shot:
            image.paste(shot, (x, y))
        draw.text((x, y + 177), label, fill='white')
    image.save(folder / 'sheet.png')


def startup(lines):
    for line in lines:
        m = re.search(STARTUP, line)
        if m:
            return dict(pre_scan_ms=int(m[1]), scan_ms=int(m[2]), first_flush_ms=int(m[3]))
    return {}  # Older debug images have no startup report.


def counters(lines):
    stats = dict(java_wait=0, java_wait_us=0)
    for line in lines:
        window = re.search(r'gfx-stats: window (\d+) ms frames (\d+)', line)
        if window:
            stats['window_ms'], stats['ui_frames'] = map(int, window.groups())
        stage = re.search(r'gfx-stats: (java_write|java_direct|java_wait) n (\d+) total (\d+)', line)
        if stage:
            stats[stage[1]] = int(stage[2])
            stats[stage[1] + '_us'] = int(stage[3])
            pixels = re.search(r' px (\d+) ', line)
            if pixels and stage[1] == 'java_direct':
                stats['direct_pixels'] = int(pixels[1])
    if not stats.get('window_ms'):
        raise ValueError('missing or empty graphics window')
    return stats


def command(phone, line, match, timeout=12):
    start = phone.mark()
    emu.serial_send(phone.name, ('fw89 ' + line + '\r').encode())
    emu.serial_expect(phone.name, match, timeout, start)
    return phone.since(start)


def startup_screen(phone, offset, folder):
    """Time the first nonuniform panel sample from sending the launch command."""
    from PIL import Image

    clock = emu.PhoneClock(phone.name)
    emu.serial_send(phone.name, b'fw89 j2me open /card/game.jar\r')
    deadline = emu.PhoneDeadline(phone.name, 40)
    while not any(re.search(STARTUP, line) for line in phone.since(offset)):
        if deadline.expired():
            raise ValueError('no startup report')
        time.sleep(0.01)
    # The UI still has to present the announced frame. A game can also
    # clear its canvas long before it draws the first logo or prompt.
    emu.phone_sleep(phone.name, 0.05)
    path = folder / 'startup.png'
    while not deadline.expired():
        sample_ms = round(clock.elapsed() * 1000)
        emu.shot(phone.name, path)
        with Image.open(path) as image:
            if any(lo != hi for lo, hi in image.convert('RGB').getextrema()):
                return sample_ms
    raise ValueError('only solid frames after startup')


def play(phone, route, folder, pictures):
    clock = emu.PhoneClock(phone.name)

    def shot(label):
        path = folder / f'{len(pictures):02}.png'
        emu.shot(phone.name, path)
        pictures.append((path, f'{path.stem} {label}'))

    with (folder / 'events.csv').open('w', newline='') as f:
        events = csv.writer(f)
        events.writerow(['phone_s', 'section', 'step', 'input'])
        for section in ('setup', 'play'):
            if section == 'play':
                shot('start')
                command(phone, 'gfx-stats reset', 'gfx-stats: reset')
            for j, (word, keys, duration) in enumerate(actions(route[section])):
                events.writerow([round(clock.elapsed(), 3), section, j, word])
                if word == 's':
                    shot(f'{section} {j}')
                elif keys is None:
                    emu.phone_sleep(phone.name, duration)
                else:
                    chord = '-'.join(phone.keys[k] for k in keys)
                    emu.monitor(phone.name, f'sendkey {chord} {duration}')
                    emu.phone_sleep(phone.name, duration / 1000 + 0.35)
    lines = command(phone, 'gfx-stats', 'gfx-stats: done')
    (folder / 'stats.txt').write_text(''.join(line + '\n' for line in lines if 'gfx-stats:' in line))
    shot('end')
    return counters(lines)


def run(route, jar, args):
    i = route['id']
    row = dict(id=i, title=route['title'], status='missing JAR')
    if jar is None:
        return row
    folder = args.out / str(i)
    folder.mkdir()
    (folder / 'route.json').write_text(json.dumps(route, indent=2, ensure_ascii=False) + '\n')
    pictures = []
    with tempfile.TemporaryDirectory(dir=folder) as card:
        card = Path(card)
        shutil.copyfile(jar, card / 'game.jar')
        jad = jar.with_suffix('.jad')
        if jad.is_file():
            shutil.copyfile(jad, card / 'game.jad')
        name = f'{args.name}-{i}-{os.getpid()}'
        phone = Phone(name, 's75', args.flash, card)
        if phone.log.parent.exists():
            return dict(row, status='error', exceptions=f'run directory exists for {name}')
        try:
            if not phone.start():
                raise RuntimeError('phone failed to boot')
            offset = phone.mark()
            if args.startup_shot:
                row['panel_sample_ms'] = startup_screen(phone, offset, folder)
            else:
                command(phone, 'j2me open /card/game.jar', 'j2me: opened', 20)
                if args.startup_only:
                    emu.serial_expect(phone.name, STARTUP, 40, offset)
                else:
                    row.update(play(phone, route, folder, pictures))
            lines = phone.since(offset)
            row.update(startup(lines))
            row['status'] = 'started' if args.startup_only else 'review'
            if any(re.search(r'MIDlet +(exited|failed)|VM fatal error', line) for line in lines):
                row['status'] = 'ended'
            if any(CRASH.search(line) for line in lines):
                row['status'] = 'crash'
            thrown = {m[1] for line in lines if (m := THROWN.search(line))}
            row['exceptions'] = ', '.join(sorted(thrown))
        except (RuntimeError, ValueError, OSError, emu.EmuError) as exc:
            row.update(status='error', exceptions=str(exc))
        finally:
            emu.stop(name, quiet=True)
            if phone.log.exists():
                shutil.copyfile(phone.log, folder / 'serial.log')
            shutil.rmtree(phone.log.parent, ignore_errors=True)
            sheet(folder, pictures)
    print(f'{i} {route["title"]}: {row["status"]} ({folder})', flush=True)
    return row


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('root', type=Path, nargs='?', help='directory containing local JARs')
    p.add_argument('--routes', type=Path, default=ROUTES)
    p.add_argument('--list', action='store_true')
    p.add_argument('--games', type=int, nargs='+', help='numeric IDs from --list')
    p.add_argument('--out', type=Path, default=ROOT / 'tmp/java-play')
    p.add_argument('--name', default=ROOT.name + '-play')
    p.add_argument('--jobs', type=int, default=1)
    p.add_argument('--startup-only', action='store_true',
                   help='stop at the first debug startup report without sending game inputs')
    p.add_argument('--startup-shot', action='store_true',
                   help='with --startup-only, time and save the first nonuniform panel sample')
    p.add_argument('--memory', action='store_true', help='enable emulator memory timing')
    p.add_argument('--flash', type=Path, help='existing S75 debug emulator flash')
    args = p.parse_args()
    if args.startup_shot and not args.startup_only:
        p.error('--startup-shot requires --startup-only')
    try:
        by_id = routes(args.routes)
    except (OSError, ValueError, TypeError, KeyError) as exc:
        p.error(f'{args.routes}: {exc}')
    ids = args.games or list(by_id)
    if len(ids) != len(set(ids)) or not set(ids) <= by_id.keys():
        p.error('choose distinct game IDs from --list')
    selected = [by_id[i] for i in ids]
    if args.list:
        for r in selected:
            print(r['id'], r['title'], r['status'], r['evidence'], sep='\t')
        return 0
    if not args.root or not args.root.is_dir():
        p.error('provide an archive directory')
    if args.jobs < 1 or not re.fullmatch('[a-zA-Z0-9_-]+', args.name):
        p.error('use a positive job count and an alphanumeric name with hyphens or underscores')
    found = locate(args.root, selected)
    if not found:
        print('SKIP java_play: no matching JARs')
        return 77
    args.out = args.out.resolve()
    if args.out.exists() and any(args.out.iterdir()):
        p.error('choose a new or empty output directory')
    args.out.mkdir(parents=True, exist_ok=True)
    if args.flash:
        args.flash = args.flash.resolve(strict=True)
    else:
        args.flash = args.out / 'flash.bin'
        subprocess.run([sys.executable, 'tools/fw89.py', 'flash', '--board', 's75', '--debug',
                        '--no-samples', '--out', args.flash], cwd=ROOT, check=True)
    if args.memory:
        os.environ['PMB887X_MEMORY_TIMING'] = '1'
    info = dict(board='s75', flash_sha256=digest_of(args.flash),
                memory_timing=os.environ.get('PMB887X_MEMORY_TIMING', '0'),
                startup_only=args.startup_only, startup_shot=args.startup_shot, games=ids)
    (args.out / 'run.json').write_text(json.dumps(info, indent=2) + '\n')
    fields = ('id title status window_ms ui_frames java_write java_write_us java_direct '
              'java_direct_us direct_pixels java_wait java_wait_us '
              'pre_scan_ms scan_ms first_flush_ms panel_sample_ms exceptions').split()
    with (args.out / 'results.csv').open('w', newline='') as f, \
            ThreadPoolExecutor(args.jobs) as pool:
        out = csv.DictWriter(f, fields)
        out.writeheader()
        failed = False
        for row in pool.map(lambda r: run(r, found.get(r['sha256']), args), selected):
            out.writerow(row)
            f.flush()
            failed |= row['status'] not in ('review', 'started')
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
