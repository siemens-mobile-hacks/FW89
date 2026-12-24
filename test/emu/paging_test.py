#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Demand paging of a RAM-boot image from fw89.img on the card (D89,
doc/paging.md), in the emulator's serial-boot mode, for one board.

The debug payload is loaded over the cable by boot.sh (as test/emu/ramboot_test.py does) with a
directory card holding the same payload as fw89.img and short audio files. Checks:
  - the switch: "paging: on: /card/fw89.img in N runs ..." after the card is mounted, and
    `fw89 paging` in state card with its frames, the paged bytes given to the heap and `fw89 free`
    showing a heap at least as large as the returned region;
  - cold pages: after `fw89 paging drop`, every audio file decodes (`fw89 decode FILE --time`:
    the AAC, MP3, Vorbis and FLAC decoders, all paged) and, with --jar, a MIDlet runs for 8 s;
    the counters show page fills from the card, no retry, and no fault from locked code or with
    interrupts off;
  - on the EL71, a program's bad pointer into the paged range ends the program, not the phone;
  - the card pinned: `fw89 fs write /card/fw89.img` is refused with EBUSY (16);
  - removal: SD_SLOT inserted false -> "paging: the card holding fw89.img was removed";
    the next fill stops the phone (a redraw can already trigger it) with
    "PANIC paging: fault at ... has no card" (D89: fatal, and said so).
With --resident the card has no fw89.img: "paging: no /card/fw89.img: all N KiB of paged code
stay resident" and the decodes still work (the S68, which has no card slot, always runs so:
"paging: no card").
Prints "paging: ..." lines with the figures, then PASS or FAIL lines.

  test/emu/paging_test.py --board el71|s75|s68 [--name N] [--no-build] [--base FULLFLASH]
                          [--jar MIDLET.jar] [--resident] [--workloads]
With --workloads, check GSM reception and audio playback. Also walk the menu and play
an H.264/AAC clip on the EL71. The S75 display is unavailable in RAM boot.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
BOOT_SH = ROOT / 'third_party/bsp/boot.sh'
SLOT = '/machine/peripheral/SD_SLOT'
SPEED = 1625000  # as ramboot_test.SPEED['fw89']
UI_UP = {'el71': r'fw89_main: ui 0', 's75': r'fw89_main: ui -19', 's68': r'fw89_main: ui 0'}
NO_CARD = ('s68',)
AUDIO = {
    't.m4a': ['-c:a', 'aac', '-b:a', '64k'],
    't.mp3': ['-c:a', 'libmp3lame', '-b:a', '64k'],
    't.ogg': ['-c:a', 'libvorbis', '-q:a', '2'],
    't.flac': ['-c:a', 'flac'],
}
MIDLET_SECONDS = 8
STATS = re.compile(r'fw89: paging (\w+)( card-gone)? pages (\d+) frames (\d+) mapped (\d+) held (\d+)'
                   r' runs (\d+) heap (\d+)\r?\nfw89: paging soft (\d+) hard (\d+) evictions (\d+)'
                   r' retries (\d+) fill-us (\d+) fill-max-us (\d+)\r?\nfw89: paging locked-code'
                   r' (\d+) pc (\w+) irq-off (\d+) pc (\w+)')
FIELDS = ('state', 'gone', 'pages', 'frames', 'mapped', 'held', 'runs', 'heap', 'soft', 'hard',
          'evictions', 'retries', 'fill_us', 'fill_max_us', 'locked', 'locked_pc', 'irq_off',
          'irq_off_pc')


class Failure(Exception):
    pass


class Phone:
    def __init__(self, name):
        self.name = name
        self.rundir = ROOT / 'build/run' / name
        self.running = False

    def serial(self):
        p = self.rundir / 'serial.log'
        return p.read_text(errors='replace').replace('\r', '') if p.exists() else ''

    def wait(self, pos, pattern, timeout=120):
        end = PhoneDeadline(self.name, timeout)
        while True:
            m = re.search(pattern, self.serial()[pos:])
            if m:
                return m
            if end.expired():
                raise Failure(f'no {pattern!r} within {timeout} s')
            time.sleep(0.2)

    def emu(self, *args):
        r = subprocess.run(EMU + [str(a) for a in args], cwd=ROOT, capture_output=True, text=True)
        if r.returncode:
            raise Failure(f'emu.py {args[0]}: {(r.stdout + r.stderr).strip()[-300:]}')

    def start(self, board, base, card):
        args = ['start', self.name, '--device', f'siemens-{board}', '--flash', base, '--serial',
                '--wait-serial']
        if card:
            args += ['--sdcard', card]
        self.emu(*args)
        self.running = True

    def boot(self, payload, until, timeout=240):
        log = self.rundir / 'boot-sh.log'
        with open(log, 'wb') as out:
            loader = os.environ.get('FW89_RAM_LOADER', BOOT_SH)
            proc = subprocess.Popen([loader, '-d', self.rundir / 'serial.pty', '--speed',
                                     str(SPEED), payload], cwd=ROOT, stdout=out,
                                    stderr=subprocess.STDOUT)
            try:
                end = PhoneDeadline(self.name, timeout)
                while not re.search(until, log.read_text(errors='replace')):
                    if end.expired() or proc.poll() is not None:
                        raise Failure(f'{Path(loader).name}: no {until!r} within {timeout} s')
                    time.sleep(0.2)
            finally:
                proc.terminate()
                proc.wait()

    def cmd(self, line, done, timeout=60):
        pos = len(self.serial())
        self.emu('serial', self.name, '--send', f'fw89 {line}\\r')
        self.wait(pos, done, timeout)
        return self.serial()[pos:]

    def stats(self, drop=False):
        out = self.cmd('paging drop' if drop else 'paging', r'irq-off \d+ pc \w+\n')
        # Other threads' log lines (telephony, the governor) can come between the answer's lines.
        m = STATS.search('\n'.join(line for line in out.splitlines()
                                   if line.startswith('fw89: paging')))
        if not m:
            raise Failure(f'fw89 paging: unexpected output {out[-300:]!r}')
        s = dict(zip(FIELDS, m.groups()))
        return {k: (v if k in ('state', 'gone', 'locked_pc', 'irq_off_pc') else int(v))
                for k, v in s.items()}

    def stop(self):
        if self.running:
            subprocess.run(EMU + ['stop', self.name], cwd=ROOT)
            self.running = False


def make_card(card, payload, with_image, jar):
    if card.exists():
        shutil.rmtree(card)
    card.mkdir(parents=True)
    if with_image:
        shutil.copyfile(payload, card / 'fw89.img')
    for name, codec in AUDIO.items():
        subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y', '-f', 'lavfi', '-i',
                        'sine=frequency=440:sample_rate=44100:duration=3', '-ac', '2', *codec,
                        card / name], check=True)
    if jar:
        shutil.copyfile(jar, card / 'test.jar')


def decode_all(phone, files, failures):
    """Decodes each file; returns the decode times in us."""
    times = {}
    for name in files:
        out = phone.cmd(f'decode /card/{name} --time', r'decode: (backend=[^\n]*|error[^\n]*)\n',
                        timeout=120)
        m = re.search(r'decode: backend=(\S+) us=(\d+)', out)
        if not m:
            failures.append(f'decode {name}: {out.strip()[-200:]!r}')
        else:
            times[name] = int(m.group(2))
    return times


def run_midlet(phone, failures):
    phone.cmd('java midlet /card/test.jar', r'java: (OK|FAIL)[^\n]*\n')
    def now():
        out = phone.cmd('time', r'time: now=\d+ rtc=\d+[^\n]*\n')
        return int(re.search(r'time: now=(\d+)', out)[1])

    target = now() + MIDLET_SECONDS
    deadline = PhoneDeadline(phone.name, 90)
    while now() < target:
        if deadline.expired():
            raise Failure('phone clock did not advance during the MIDlet')
        time.sleep(0.5)
    out = phone.cmd('java status', r'java: status [^\n]*\n')
    phone.cmd('java stop', r'(javad: [^\n]* in \d+ ms|java: stop [^\n]*)\n', timeout=60)
    state = re.search(r'java: status (\w+)', out)
    if not state or state[1] != 'running':
        failures.append('the MIDlet did not start')
    return state.group(1) if state else '?'


def show(label, s, before=None):
    d = {k: s[k] - before[k] for k in ('soft', 'hard', 'evictions', 'fill_us')} if before else s
    avg = d['fill_us'] // d['hard'] if d['hard'] else 0
    print(f'paging: {label}: soft {d["soft"]} hard {d["hard"]} evictions {d["evictions"]} '
          f'fill {d["fill_us"] / 1000:.1f} ms (avg {avg} us, max {s["fill_max_us"]} us) '
          f'held {s["held"]}/{s["frames"]}', flush=True)


def check_clean(s, failures):
    for key, what in (('retries', 'card reads repeated'), ('locked', 'faults from locked code'),
                      ('irq_off', 'faults with interrupts off or the scheduler locked')):
        if s[key]:
            pc = s['locked_pc'] if key == 'locked' else s['irq_off_pc'] if key == 'irq_off' else ''
            failures.append(f'{s[key]} {what}{" (last PC " + pc + ")" if pc else ""}')


def heap_arena(phone):
    out = phone.cmd('free', r'fw89: free heap \d+[^\n]*\n')
    m = re.search(r'fw89: free heap (\d+) used (\d+) free (\d+) largest (\d+)', out)
    if not m:
        raise Failure(f'unexpected heap report: {out[-200:]!r}')
    print(f'paging: {m.group(0)}', flush=True)
    return int(m[1])


def run_resident(a, phone, payload, card, failures):
    no_card = a.board in NO_CARD
    phone.start(a.board, a.base, None if no_card else card)
    phone.boot(payload, UI_UP[a.board])
    why = r'no card' if no_card else r'no /card/fw89\.img'
    m = phone.wait(0, rf'paging: {why}: all (\d+) KiB of paged code stay resident\n', 60)
    s = phone.stats()
    arena = heap_arena(phone)
    print(f'paging: resident ({m.group(0).strip()}), heap {arena}, {s["pages"]} pages, '
          f'{s["mapped"]} mapped', flush=True)
    if s['state'] != 'resident':
        failures.append(f'state {s["state"]}, not resident')
    if not no_card:
        decode_all(phone, AUDIO, failures)
        s = phone.stats()
        show('resident after the decodes', s)
        if s['hard']:
            failures.append(f'{s["hard"]} page fills while resident')
    if a.jar and not no_card:
        print(f'paging: midlet {run_midlet(phone, failures)}', flush=True)
    check_clean(phone.stats(), failures)


def workloads(phone, board, failures):
    before = phone.stats()
    phone.wait(0, r'telephony: unregistered 001-01 signal [1-4]', 120)
    phone.cmd('audio stats reset', r'audio: stats 0\n')
    phone.cmd('audio play /card/t.mp3', r'audio: play 0\n')
    if board == 'el71':
        from key_log import QEMU_KEYS
        phone.cmd('test-cfg trace=1 noanim=1 hold=1', r'ui: shown home keys \d+\n')
        pos = len(phone.serial())
        phone.emu('key', phone.name, QEMU_KEYS['NAV_CENTER'] + ':120')
        phone.wait(pos, r'ui: shown menu keys \d+\n', 20)
        pos = len(phone.serial())
        phone.emu('key', phone.name, QEMU_KEYS['END_CALL'] + ':100')
        phone.wait(pos, r'ui: shown home keys \d+\n', 20)
    for _ in range(40):
        out = phone.cmd('audio status', r'audio: status state=\w+[^\n]*\n')
        if 'state=stopped' in out:
            break
        time.sleep(0.5)
    else:
        raise Failure('MP3 playback did not finish')
    out = phone.cmd('audio stats', r'audio: stats underruns=\d+[^\n]*\n')
    m = re.search(r'audio: stats underruns=(\d+) underrun_ms=(\d+) blocks=(\d+)', out)
    if not m or int(m[1]) or not int(m[3]):
        failures.append(f'audio playback: {out[-200:]}')
    show('GSM camped, MP3 playback' + (', menu' if board == 'el71' else ''), phone.stats(), before)
    if board == 'el71':
        before = phone.stats()
        phone.emu('serial', phone.name, '--send', r'fw89 video open /card/test.mp4\r')
        for _ in range(60):
            time.sleep(0.5)
            out = phone.cmd('video state', r'video: [^\n]+\n')
            m = re.search(r'video: test.mp4 (\w+) pos \d+ dur \d+ shown (\d+)', out)
            if m and m[1] in ('ended', 'failed'):
                break
        if not m or m[1] != 'ended' or not int(m[2]):
            failures.append(f'video playback: {out[-200:]}')
        show('H.264/AAC', phone.stats(), before)
        phone.emu('key', phone.name, QEMU_KEYS['END_CALL'] + ':100')


def run_faults(phone, failures):
    """A read behind the paged section and a write to it, from a program on the card (D111)."""
    phone.cmd('terminal mirror', r'terminal: OK\n')
    for how, addr in (('paged', 'a97ff000'), ('paged-write', 'a9000000')):
        pos = len(phone.serial())
        phone.cmd(f'terminal type /card/fault.elf {how}', r'terminal: OK\n')
        phone.wait(pos, rf'terminal\| fault: segmentation fault at {addr}', 30)
        phone.wait(pos, r'program: fault ended, status 139', 30)
        print(f'paging: fault {how}: the program ended, the phone goes on', flush=True)
    check_clean(phone.stats(), failures)


def run_card(a, phone, payload, failures):
    phone.start(a.board, a.base, phone.rundir.with_name(phone.name + '-card'))
    t0 = time.monotonic()
    phone.boot(payload, UI_UP[a.board])
    m = phone.wait(0, r'paging: on: /card/fw89\.img in (\d+) runs, (\d+) KiB paged, (\d+) KiB of '
                      r'frames \((\d+) in use\), (\d+) KiB to the heap\n', 120)
    print(f'{m.group(0).strip()} ({time.monotonic() - t0:.0f} s after the load began)',
          flush=True)
    s = phone.stats()
    arena = heap_arena(phone)
    show('boot to idle', s)
    if s['state'] != 'card' or not 0 < s['held'] <= s['frames'] < s['pages'] or \
            s['heap'] != s['pages'] * 4096:
        failures.append(f'after the switch: {s}')
    if arena < s['heap']:
        failures.append(f'heap {arena} smaller than the {s["heap"]} bytes given to it')

    before = phone.stats(drop=True)
    times = decode_all(phone, AUDIO, failures)
    s = phone.stats()
    show(f'cold decodes ({", ".join(f"{k} {v // 1000} ms" for k, v in times.items())})', s, before)
    if s['hard'] <= before['hard']:
        failures.append('no page read from the card for the cold decodes')
    warm = decode_all(phone, ['t.mp3'], failures)
    s2 = phone.stats()
    show(f'warm mp3 decode ({warm.get("t.mp3", 0) // 1000} ms)', s2, s)

    if a.board == 'el71':
        run_faults(phone, failures)
    if a.workloads:
        workloads(phone, a.board, failures)
    if a.jar:
        before = phone.stats(drop=True)
        state = run_midlet(phone, failures)
        s = phone.stats()
        show(f'MIDlet start and {MIDLET_SECONDS} s ({state})', s, before)
    check_clean(phone.stats(), failures)

    out = phone.cmd('fs write /card/fw89.img 16 1', r'fs: (write [^\n]* ok|FAIL[^\n]*)\n')
    if not re.search(r'fs: FAIL [^\n]* 16\n', out):
        failures.append(f'fw89.img not refused for writing: {out.strip()[-200:]!r}')

    # A UI refresh can fault on a glyph as soon as storaged publishes removal. Otherwise
    # force the next fill via the paged Java heap query, which needs no file on the card.
    phone.stats(drop=True)
    pos = len(phone.serial())
    phone.emu('mon', phone.name, 'qom-set', SLOT, 'inserted', 'false')
    phone.wait(pos, r'paging: the card holding fw89\.img was removed[^\n]*\n', 30)
    if 'PANIC paging:' not in phone.serial()[pos:]:
        phone.emu('serial', phone.name, '--send', r'fw89 free\r')
    m = phone.wait(pos, r'PANIC paging: fault at [0-9a-f]{8}[^\n]*has no card[^\n]*\n', 60)
    print(f'paging: removed card: {m.group(0).strip()}', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 's68'))
    p.add_argument('--name')
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--jar', help='a MIDlet suite to run from the card (never committed)')
    p.add_argument('--workloads', action='store_true', help='also run playback and GSM checks')
    p.add_argument('--resident', action='store_true', help='a card without fw89.img')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    a.base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not a.base:
        raise SystemExit(f'--base or $FW89_FULLFLASH_{a.board.upper()}')
    if not a.no_build:
        subprocess.run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board,
                        '--ram', '--debug'], cwd=ROOT, check=True)
    payload = ROOT / f'build/{a.board}-ram-debug/fw89-{a.board}.bin'
    resident = a.resident or a.board in NO_CARD
    phone = Phone(a.name or f'paging-{a.board}')
    card = phone.rundir.with_name(phone.name + '-card')
    make_card(card, payload, not resident, a.jar)
    if a.board == 'el71' and not resident:
        shutil.copyfile(payload.parent / 'sdk/examples/fault.elf', card / 'fault.elf')
    if a.workloads and not resident and a.board == 'el71':
        subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y', '-f', 'lavfi', '-i',
                        'testsrc2=s=176x144:r=10:d=4', '-f', 'lavfi', '-i',
                        'sine=frequency=440:sample_rate=16000:duration=4', '-c:v', 'libx264',
                        '-profile:v', 'baseline', '-g', '10', '-c:a', 'aac', card / 'test.mp4'],
                       check=True)
    failures = []
    try:
        if resident:
            run_resident(a, phone, payload, card, failures)
        else:
            run_card(a, phone, payload, failures)
    except Failure as e:
        failures.append(str(e))
    finally:
        phone.stop()
    text = phone.serial()
    for line in text.splitlines():
        if 'PANIC' in line and 'has no card' not in line:
            failures.append(f'console: {line.strip()}')
    for f in failures:
        print('FAIL:', f)
    print(f'PASS {a.board}: paging' if not failures else 'FAIL')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
