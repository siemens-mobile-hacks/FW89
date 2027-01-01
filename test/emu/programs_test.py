#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Programs and apps from .elf files run from RAM (D111 step 3, fw89/program.h).

Flashes build/<board>/ with the SDK's examples and test/emu/programs/ in /data/bin, boots
it and, through the terminal (its debug command mirrors its output to the console) and Files:
  - hello with arguments greets each, echoes a typed line, and Ctrl-C ends it;
  - spin, which loops without calling anything, is forced out by Ctrl-C within a second;
  - fault null, stack, undef, code (a write to its own code, which is read-only) and paged (the
    addresses of a RAM boot's paged section; paging_test.py runs it in one) each end
    with the reason on the terminal and status 128+signal, and the terminal goes on; so does
    fault threads, where a second thread faults while the first one's fault ends the program;
  - huge (24 MiB of data) fails with "not enough memory";
  - leak's blocks are freed when it ends: the heap is back where it was;
  - the terminal runs an .elf by an absolute path, from its working directory ("hello.elf",
    "./hello.elf") and opens counter.elf, a UI app, as an app;
  - paths, a console program, and folders, a UI app, get a folder of their own, from any of their
    threads, run from RAM and installed; a library's is its package's; Notes, one of FW89's
    apps, moves what older firmware kept beside its folder into it. With --card an app's large
    files are on the memory card, and a small one that is there moves to the phone;
  - Files opens hello.elf in the terminal and counter.elf as an app, which counts with Centre,
    is unloaded when closed and opens again; Install is in an .elf's options.
No assertion, no unclaimed fault and no "program: ... did not reach its own code" in the run.
The instance is always stopped; the serial log is build/run/<name>/serial.log.

  test/emu/programs_test.py --board el71 [--name NAME] [--no-build] [--update-goldens]
"""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable

sys.path.insert(0, str(Path(__file__).resolve().parent))
from key_log import QEMU_KEYS  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneClock, PhoneDeadline, phone_sleep  # noqa: E402
ANSI = re.compile(r'\x1b\[[0-9;]*m')
HEAP = re.compile(r'fw89: free heap \d+ used \d+ free (\d+) largest \d+')
PROGRAMS = ('hello', 'counter', 'fault', 'spin', 'huge', 'leak', 'folders', 'paths')
APPS = '/data/fw89var/apps'
HEAP_SLACK = 32 * 1024
STATUS_BAR = {320: 22, 176: 14}  # by screen height (EL71, S75/S68)


def same_below_status(shot, golden):
    """The status bar shows the clock: the rest of the screen must be the golden's exactly."""
    with Image.open(shot) as a, Image.open(golden) as b:
        if a.size != b.size:
            return False
        top = STATUS_BAR[a.size[1]]
        box = (0, top, a.size[0], a.size[1])
        return a.convert('RGB').crop(box).tobytes() == b.convert('RGB').crop(box).tobytes()


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 's75', 'c81', 's68', 'c81'))
    p.add_argument('--name', help='emulator instance (default: programs-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--card', action='store_true',
                   help='with a memory card, for large files; only the folders are tested')
    p.add_argument('--update-goldens', action='store_true',
                   help="save counter's screen as the golden instead of comparing it")
    a = p.parse_args()
    large = '/card/fw89var/apps' if a.card else APPS
    board, name = a.board, a.name or f'programs-{a.board}'
    out = ROOT / 'build/check' / f'programs-{board}{"-card" if a.card else ""}'
    out.mkdir(parents=True, exist_ok=True)
    log_path = ROOT / 'build/run' / name / 'serial.log'
    failures = []

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)

    def emu(*args):
        return run([PY, 'tools/emu/emu.py', *args]).returncode == 0

    def mark():
        return log_path.stat().st_size

    def since(start):
        return [line for line in ANSI.sub('', log_path.read_bytes()[start:].decode(
            'utf-8', 'replace')).splitlines() if line.strip()]

    def wait(regex, start, timeout=10):
        end = PhoneDeadline(name, timeout)
        while not end.expired():
            if any(re.search(regex, line) for line in since(start)):
                return True
            time.sleep(0.2)
        print(f'programs: no {regex!r} within {timeout} s', flush=True)
        return False

    def send(line, expect, timeout=10):
        return emu('serial', name, '--send', line + r'\n', '--expect', expect,
                   '--timeout', str(timeout))

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} programs: {what}', flush=True)
        if not ok:
            failures.append(what)

    def term(line, expect, timeout=10):
        start = mark()
        send(f'fw89 terminal type {line}', r'terminal: (OK|FAIL)')
        return wait(expect, start, timeout), start

    def heap_free():
        start = mark()
        send('fw89 free', r'fw89: free heap')
        found = [m for line in since(start) if (m := HEAP.search(line))]
        return int(found[-1].group(1)) if found else 0

    if not a.no_build:
        if run([PY, 'tools/fw89.py', 'build', '--board', board]).returncode != 0:
            sys.exit(f'FAIL {board}: programs: the build failed')
    gen = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176', 's68': 'sgold2-132x176',
           'c81': 'sgold2-132x176'}[board]
    examples = ROOT / f'build/{gen}/sdk/examples'
    roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
    keys = {role: QEMU_KEYS[roles[role]] for role in ('center', 'soft_right')}
    data = Path(tempfile.mkdtemp(prefix='programs-data-'))
    try:
        (data / 'bin').mkdir()
        for prog in PROGRAMS:
            src = examples / f'{prog}.elf'
            if not src.exists():
                sys.exit(f'FAIL {board}: programs: no {src}')
            shutil.copyfile(src, data / 'bin' / f'{prog}.elf')
        run([PY, 'tools/sdk/fw89pkg.py', 'pkg', '--name', 'folderpack', '--version', '1.0',
             '-o', data / 'bin/folderpack.pkg89',
             examples / 'folders2.elf', examples / 'folderlib.so'], check=True)
        (data / 'fw89var/apps').mkdir(parents=True)
        (data / 'fw89var/apps/notes.0.txt').write_text('old note')
        flash = out / 'flash.bin'
        if run([PY, 'tools/fw89.py', 'flash', '--board', board, '--data-dir', data,
                '--no-samples', '--out', flash]).returncode != 0:
            sys.exit(f'FAIL {board}: programs: the flash failed (is FW89_FULLFLASH_'
                     f'{board.upper()} set?)')
        card = []
        if a.card:
            image = out / 'card.img'
            image.unlink(missing_ok=True)
            run(['mkfs.vfat', '-C', image, 64 * 1024], check=True)
            (data / 'moved').write_text('card')
            run(['mmd', '-i', image, '::fw89var', '::fw89var/apps', '::fw89var/apps/folders'], check=True)
            run(['mcopy', '-i', image, data / 'moved', '::fw89var/apps/folders/moved'], check=True)
            card = ['--sdcard', image]
        emu('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial', *card)
        try:
            emu('serial', name, '--expect', 'input: END released', '--timeout', '150')
            phone_sleep(name, 3)
            begin = mark()
            emu('serial', name, '--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
            check(send('fw89 terminal mirror', r'terminal: OK', 15), 'the terminal mirrors')

            def app_folders():
                def folders(app, start, library=None):
                    """What folders printed: each path in APP's folder, written and read back."""
                    ok = wait(rf'folders: ui {APPS}/{app}/state kept 4$', start) and \
                        wait(rf'folders: large {large}/{app}/cache/picture kept 4$', start) and \
                        wait(rf'folders: thread {APPS}/{app}/a/b/thread kept 4$', start)
                    if a.card and app == 'folders':
                        ok = ok and wait(rf'folders: moved {APPS}/folders/moved card 4$', start)
                    if library:
                        ok = ok and wait(rf'folders: library {APPS}/{library}/lib 0$', start)
                    emu('key', name, keys['soft_right'])
                    phone_sleep(name, 1)
                    return ok
                ok, start = term('/data/bin/paths.elf', rf'paths: {APPS}/paths/sub/file 0$')
                check(ok and wait(r'paths: outside -22$', start), 'a console program has its folder only')
                start = mark()
                send('fw89 files open /data/bin/folders.elf', r'files: (OK|FAIL)')
                check(folders('folders', start), "an app in RAM has its folder, also from a thread")
                for package, line in (('folders.elf', 'folders'), ('folderpack.pkg89', 'folders2')):
                    term(f'install /data/bin/{package}', r'terminal\| .* installed', 60)
                    start = mark()
                    send(f'fw89 files open /app/bin/{line}.elf', r'files: (OK|FAIL)')
                    check(folders(line, start, 'folderpack' if line == 'folders2' else None),
                          f'installed {line} has its folder')
                send('fw89 files open /app/bin/notes.elf', r'files: (OK|FAIL)')
                phone_sleep(name, 1)
                emu('key', name, keys['soft_right'])
                check(send(f'fw89 fs ls {APPS}/notes', r'0\.txt', 5), "Notes moved the old note to its folder")
                if a.card:
                    check(not send(f'fw89 fs ls {large}/folders', r'\bmoved\b', 5),
                          'the small file is not on the card any more')

            if a.card:
                app_folders()
                check(not any('PANIC' in line for line in since(begin)), 'no crash')
                print(f'{"FAIL" if failures else "PASS"} {board}: programs: folders on the card', flush=True)
                sys.exit(1 if failures else 0)

            ok, _ = term('/data/bin/hello.elf alice bob', r'terminal\| hello, bob')
            check(ok, 'hello greets its arguments')
            ok, _ = term('hi there', r'terminal\| you typed: hi there')
            check(ok, 'hello echoes a typed line')
            start = mark()
            send('fw89 terminal ctrl-c', r'terminal: OK')
            check(wait(r'program: hello ended', start, 5), 'Ctrl-C ends hello')

            for line, who in (('cd /data/bin', None), ('hello.elf rel', 'rel'),
                              ('./hello.elf dot', 'dot')):
                if not who:
                    term(line, r'terminal\| ', 3)
                    continue
                ok, start = term(line, rf'terminal\| hello, {who}')
                send('fw89 terminal ctrl-c', r'terminal: OK')
                wait(r'program: hello ended', start, 5)
                check(ok, f'the terminal runs "{line}" from its working directory')
            term('cd /data', r'terminal\| ', 3)

            ok, start = term('/data/bin/spin.elf', r'terminal\| spin: spinning')
            clock = PhoneClock(name)
            send('fw89 terminal ctrl-c', r'terminal: OK')
            ok = ok and wait(r'program: spin ended, status 130', start, 5)
            check(ok and clock.elapsed() < 3, 'Ctrl-C forces spin out of its loop')
            check(wait(r'terminal\| \[ended: 130\]', start, 5), 'the terminal says "[ended: 130]"')

            for how, reason, sig in (('null', r'segmentation fault at 00000000', 139),
                                     ('stack', r'stack overflow', 139),
                                     ('undef', r'illegal instruction', 132),
                                     ('code', r'segmentation fault at [0-9a-f]{8}', 139),
                                     ('paged', r'segmentation fault at a97ff000', 139),
                                     ('paged-write', r'segmentation fault at a9000000', 139),
                                     # Another thread faults while the first exits.
                                     ('threads', r'segmentation fault at 00000000', 139)):
                ok, start = term(f'/data/bin/fault.elf {how}', rf'terminal\| fault: {reason}')
                ok = ok and wait(rf'program: fault ended, status {sig}', start, 5)
                lines = since(start)
                check(ok and not any('survived' in line for line in lines),
                      f'fault {how}: "{reason}", status {sig}')
                ok, start = term('/data/bin/hello.elf again', r'terminal\| hello, again')
                send('fw89 terminal ctrl-c', r'terminal: OK')
                # Until hello has ended, the next line typed is its input.
                wait(r'program: hello ended', start, 5)
                check(ok, f'fault {how}: the terminal runs the next program')

            ok, _ = term('/data/bin/huge.elf', r'terminal\| Not enough memory to run huge')
            check(ok, 'huge fails with "not enough memory"')

            heap0 = heap_free()
            ok, start = term('/data/bin/leak.elf 16', r'terminal\| leak: 16 blocks')
            ok = ok and wait(r'program: leak ended', start, 5)
            phone_sleep(name, 0.5)
            heap1 = heap_free()
            # 1 MiB was allocated: the heap is back to where it was, give or take the services'.
            check(ok and heap1 >= heap0 - HEAP_SLACK,
                  f'leak\'s blocks are freed: heap free {heap0} before, {heap1} after')

            app_folders()

            start = mark()
            send('fw89 files open /data/bin/hello.elf', r'files: (OK|FAIL)')
            check(wait(r'terminal\| hello, world', start, 10), 'Files runs hello in the terminal')
            send('fw89 terminal ctrl-c', r'terminal: OK')
            wait(r'program: hello ended', start, 5)

            start = mark()
            send('fw89 files open /data/bin/counter.elf', r'files: (OK|FAIL)')
            check(send('fw89 ui-state', r'ui-state: counter/main', 5),
                  'Files opens counter as an app')
            emu('key', name, keys['center'])
            emu('key', name, keys['center'])
            phone_sleep(name, 1)
            shot = out / 'counter.png'
            golden = ROOT / f'test/emu/{board}/goldens/programs-counter.png'
            taken = emu('shot', name, shot)
            if taken and a.update_goldens:
                shutil.copyfile(shot, golden)
            check(taken and same_below_status(shot, golden),
                  'counter counts with Centre (goldens/programs-counter.png, below the status bar)')
            emu('key', name, keys['soft_right'])
            check(wait(r'program: counter unloaded', start, 10), 'counter is unloaded when closed')
            check(send('fw89 files open /data/bin/counter.elf', r'files: OK', 5) and
                  send('fw89 ui-state', r'ui-state: counter/main', 5), 'counter opens again')
            emu('key', name, keys['soft_right'])
            wait(r'program: counter unloaded', start, 10)

            start = mark()
            send('fw89 terminal type /data/bin/counter.elf', r'terminal: (OK|FAIL)')
            check(send('fw89 ui-state', r'ui-state: counter/main', 5),
                  'the terminal opens counter.elf, a UI app, as an app')
            emu('key', name, keys['soft_right'])
            wait(r'program: counter unloaded', start, 10)

            # Install is an option on an .elf (its dialog is cancelled again).
            check(send('fw89 files option /data/bin/hello.elf files.install_package',
                       r'files: OK', 5), 'Files offers Install on hello.elf')
            emu('key', name, keys['soft_right'])
            phone_sleep(name, 0.5)

            lines = since(begin)
            bad = [line for line in lines if re.search(
                r'assert|Assertion|up_assert|PANIC|did not reach its own code|arm_dataabort|'
                r'arm_prefetchabort|arm_undefinedinsn', line)]
            check(not bad, f'no assertion or unclaimed fault ({bad[:3]})')
        finally:
            emu('stop', name)
    finally:
        shutil.rmtree(data, ignore_errors=True)
    if failures:
        print(f'FAIL {board}: programs: {len(failures)} failed', flush=True)
        sys.exit(1)
    print(f'PASS {board}: programs', flush=True)


if __name__ == '__main__':
    main()
