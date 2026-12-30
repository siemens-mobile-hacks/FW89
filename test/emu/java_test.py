#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89's Java VM in the emulator (doc/java.md), on the image.

Flashes build/<board>/ (built by scripts/check.sh, or by itself with
tools/fw89.py build --board BOARD) with test/java's jars, boots it and checks:
  - the CLDC program: "fw89 java run hello-cldc.jar HelloCLDC" prints its lines up to
    "HelloCLDC: exit 0", with the free memory after its collections, and javad reports
    "HelloCLDC exited 0";
  - a run that fails in the VM (a main class that does not exist) is reported "failed", and
    the next run works: the same program again;
  - a fatal error of the VM ends the run and the phone goes on (the file "fatal" in the
    jar directory makes the next run report one: "failed -5"), then the CLDC program runs;
  - what used to stop the phone ends the MIDlet and the phone goes on (doc/java.md): a
    wake-up while the event loop waits (wake.jar: its 40 runnables ran) and a method that is
    in no class of the jar (missing.jar: NoSuchMethodError); then the CLDC program runs;
  - a benchmark's frame loop, repaint() then callSerially() of itself (serial.jar, as
    JBenchmark), paints every frame and ends;
  - a MIDlet in a folder with a Cyrillic name (/data/Games) runs;
  - Files opens a jar on the card (Games/hello-cldc.jar, its .jad beside it): it runs in
    Java, and Back from its output returns to Files; one whose name is too long to run in place
    is installed with its .jad (a shorter name) into a folder named after its MIDlet-Name in
    /data/Java when asked, and runs from there; one without a MIDlet shows what the VM said;
  - a MIDlet whose thread never waits (busy.jar) leaves the phone answering: the status and
    the UI answer, and powerd keeps its heartbeat; a stop reaches it (its destroyApp() ends
    the thread: "BusyMIDlet: stopped").
  - a game written for the Siemens key codes (keys.jar) gets them, one written for Nokia's
    (nokia.jar) gets Nokia's, and its FullCanvas, DirectGraphics and Sound work; a
    GameCanvas(true) (suppress.jar) still gets every key, the Siemens phones' way;
  - what the phones' own MIDlets rely on (stock.jar): a back buffer made by showNotify's
    thread exists at the first paint, the IMEI is 15 digits, Siemens' OptionsMenu sends
    SELECT_COMMAND, a MIDlet that ends itself gets no second destroyApp, FW89's own files and
    the devices are out of its reach in every spelling (JSR-75 and Siemens' File), and the
    Siemens API with -6 and -7 in the code keeps the Siemens key set;
  - a game for a 132x176 phone that never asks for the size (small.jar) is scaled to fill the
    EL71's screen and fills the S75's and S68's screen (D74, "Scaling"); a key reaches it; with
    "fw89 j2me scale small off" it is centred at its size, black around it; with "fw89 j2me
    centre small 128x128" it is a 128x128 canvas, scaled to 240x240 on the EL71;
  - javad makes no stock folders for games at boot; a suite in a folder of the card's Java
    folder is listed, and a .jad opened runs the jar its MIDlet-Jar-URL names;
  - a program that draws as fast as it can (flood.jar) leaves the keys their turn: END leaves it
    and the phone answers; OutOfMemoryError reaches the program that catches it; System.out
    prints UTF-8;
  - a suite's own class under a vendor's name that extends one of the jar's is used (vendor.jar),
    any other of FW89's names is FW89's;
  - a form opens at its top and a menu (an IMPLICIT list) has no boxes (screens.jar);
  - the card pulled and put back: the apps list follows;
  - the MIDlet: "fw89 j2me run hello" starts it, its canvas has the screen's size, and the
    phone's screen is test/emu/<board>/goldens/java-hello.png exactly (--update writes it);
    a digit key reaches it (presses 1 on the screen).
The instance is always stopped; the serial log is build/run/<name>/serial.log.

--nojit runs it all with /data/fw89var/java/nojit (the interpreter only, D80).

  test/emu/java_test.py --board el71 [--name NAME] [--update] [--no-build] [--nojit]
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable

sys.path.insert(0, str(Path(__file__).resolve().parent))
from key_log import QEMU_KEYS, qemu_keys  # noqa: E402
from uidemo import boot_screen_gone, emu_golden, wait_registered  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

GOLDENS = ROOT / 'test/emu'
LONG_JAR = 'a-program-whose-name-is-too-long-for-java'  # 45 bytes with ".jar"
# find_place (apps/files/jarinst.c) only reserves a numbered suffix on a collision.
INSTALLED_BASE = 39 - 4
SIZES = {'el71': (240, 320), 's75': (132, 176), 's68': (132, 176), 'c81': (132, 176)}
NO_CARD = ('s68',)
# microedition.platform with the "Phone name" option on Siemens, and com.siemens.OSVersion
# (services/java/src/stock_version.h).
SIEMENS_PLATFORM = {'el71': 'SIE-EL71/45', 's75': 'SIE-S75/52', 's68': 'SIE-S68/52', 'c81': 'SIE-C81/51'}
ANSI = re.compile(r'\x1b\[[0-9;]*m')
CLDC_LINES = ['HelloCLDC: start', 'HelloCLDC: configuration CLDC-1.1', 'HelloCLDC: platform '
              'FW89 (phoneME CLDC HotSpot)', 'HelloCLDC: sqrt 2 = 1.4142135623730951',
              'HelloCLDC: STRING', 'HelloCLDC: utf-8 12 true', 'HelloCLDC: append ok',
              'HelloCLDC: io ok', 'HelloCLDC: resources ok', 'HelloCLDC: digests ok',
              'HelloCLDC: receivers ok', 'HelloCLDC: exit 0']
# The SGOLD2 emulator's hardware bytecodes (H) and software handlers (S).
JAZELLE_SCAN = (
    'HHHHHHHHHHHHHHHSHHSSSHHHHHHHHHHH',
    'HHHHHHHHHHHHHHHHHHHHHHHHHHHHHHHH',
    'HHHHHHHHHHHHHHHHHHHSHHHHHHHHHHHH',
    'HHSSHHSSHHSSSSSSSSSSHHHSHSHSHSHH',
    'HHHHHHSSHSSSSSSSSHHHHSSSSHHHHHHH',
    'HHHHHHHHHHSSSSSSSSSSSSSSSSSSSSHS',
    'SSSSSSHHSSSSSSSSSSSSSSSSSSSSSSSS',
    'SSSSSSSSSSSSSSSSSSSSSSSSSSSSSS--',
)


def lines(path, start):
    return [line for line in ANSI.sub('', path.read_bytes()[start:].decode('utf-8', 'replace'))
            .splitlines() if line.strip()]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=sorted(SIZES))
    p.add_argument('--name', help='emulator instance (default: java-<board>)')
    p.add_argument('--update', action='store_true', help='write the golden')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--nojit', action='store_true', help='the interpreter only (/data/fw89var/java/nojit)')
    a = p.parse_args()
    board, name = a.board, a.name or f'java-{a.board}'
    # The test's own files (check.sh's parallel tests must not write build/<board>'s).
    work = ROOT / 'build/check' / name
    flash_bin = work / 'flash.bin'
    failures = []

    def run(cmd, **kw):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, **kw)

    def serial(*args):
        return run([PY, 'tools/emu/emu.py', 'serial', name] + list(args)).returncode == 0

    def mark():
        return (ROOT / 'build/run' / name / 'serial.log').stat().st_size

    def shot(path):
        return run([PY, 'tools/emu/emu.py', 'shot', name, path]).returncode == 0

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} {what}', flush=True)
        if not ok:
            failures.append(what)

    if not a.no_build:
        env = dict(os.environ, FW89_FULLFLASH_EL71=os.environ.get('FW89_FULLFLASH_EL71', ''),
                   FW89_FULLFLASH_S75=os.environ.get('FW89_FULLFLASH_S75', ''))
        if run([PY, 'tools/fw89.py', 'build', '--board', board],
               env=env).returncode != 0:
            sys.exit(f'FAIL {board}: java: the build failed')
    data = Path(tempfile.mkdtemp(prefix='java-data-'))
    card = Path(tempfile.mkdtemp(prefix='java-card-'))
    try:
        # A jar anywhere else: Files opens it in Java.
        (card / 'Games').mkdir()
        for f in ('hello-cldc.jar', 'hello-cldc.jad'):
            shutil.copyfile(ROOT / 'test/java' / f, card / 'Games' / f)
        # Give the long-name suite its own identity. The installed hello-cldc.jar has
        # the original name and vendor, so an unchanged copy would test replacement.
        shutil.copyfile(ROOT / 'test/java/hello-cldc.jar', card / 'Games' / f'{LONG_JAR}.jar')
        long_jad = (ROOT / 'test/java/hello-cldc.jad').read_bytes()
        long_jad = long_jad.replace(b'FW89 HelloCLDC', b'FW89 Long Name')
        long_jad = long_jad.replace(b'hello-cldc.jar', f'{LONG_JAR}.jar'.encode())
        (card / 'Games' / f'{LONG_JAR}.jad').write_bytes(long_jad)
        # A jar without a MIDlet: it ends before it draws.
        (card / 'Nothing').mkdir()
        with zipfile.ZipFile(card / 'Nothing/no-midlet.jar', 'w') as z:
            z.writestr('empty.txt', '')
        # A suite in a folder of its own in the card's "java" (spelt so that FAT keeps a long
        # name, matched exactly by NuttX: the list matches it ignoring case), and a .jad of
        # another name whose MIDlet-Jar-URL is a download's: opening it runs that jar.
        renamed = card / 'jAvA' / 'Renamed'
        renamed.mkdir(parents=True)
        shutil.copyfile(ROOT / 'test/java/hello-cldc.jar', renamed / 'cldc-v2.jar')
        jad = (ROOT / 'test/java/hello-cldc.jad').read_text()
        jad = re.sub(r'(?m)^MIDlet-Jar-URL:.*$', 'MIDlet-Jar-URL: http://example.invalid/d/cldc-v2.jar?x=1',
                     jad) if 'MIDlet-Jar-URL' in jad else jad + 'MIDlet-Jar-URL: http://example.invalid/d/cldc-v2.jar?x=1\n'
        (renamed / 'CLDC240.jad').write_text(jad)
        (data / 'Java').mkdir()
        (data / 'fw89var' / 'java').mkdir(parents=True)
        # The first run ends in a fatal error of the VM (doc/java.md).
        (data / 'fw89var' / 'java' / 'fatal').touch()
        if a.nojit:
            (data / 'fw89var' / 'java' / 'nojit').touch()
        for f in (ROOT / 'test/java').iterdir():
            if f.suffix in ('.jar', '.jad'):
                shutil.copyfile(f, data / 'Java' / f.name)
        # Leave the bytecode intact but hide its CLDC StackMap attribute.
        # HelloCLDC.main has branches that require maps.
        with zipfile.ZipFile(data / 'Java/hello-cldc.jar') as src, \
                zipfile.ZipFile(data / 'Java/badmap.jar', 'w') as dst:
            code = src.read('HelloCLDC.class')
            dst.writestr('HelloCLDC.class', code.replace(b'\0\x08StackMap', b'\0\x08OtherMap'))
        # The stock firmware's place for a suite: a folder of its own under /data/Games.
        stock = data / 'Games' / 'StockCLDC'
        stock.mkdir(parents=True)
        for f in ('hello-cldc.jar', 'hello-cldc.jad'):
            shutil.copyfile(ROOT / 'test/java' / f, stock / f'stockcldc{Path(f).suffix}')
        # A path that is not ASCII, as the VM's class path and as the launcher's argument.
        cyrillic = data / 'Games' / '\u0422\u0435\u0441\u0442'
        cyrillic.mkdir()
        shutil.copyfile(ROOT / 'test/java/wake.jar', cyrillic / 'unicode.jar')
        flash_bin.parent.mkdir(parents=True, exist_ok=True)
        flash = run([PY, 'tools/fw89.py', 'flash', '--board', board,
                     '--data-dir', data, '--no-samples', '--out', flash_bin])
        if flash.returncode != 0:
            sys.exit(f'FAIL {board}: java: the flash failed (is FW89_FULLFLASH_'
                     f'{board.upper()} set?)')
        run([PY, 'tools/emu/emu.py', 'start', name, '--device', f'siemens-{board}', '--flash',
             flash_bin, '--serial', '--sdcard', card])
        try:
            serial('--expect', 'input: END released', '--timeout', '120')
            emu.phone_sleep(name, 3)
            serial('--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
            check(boot_screen_gone(name), 'java: boot screen gone, no "Battery low"')

            def program(main, jar='hello-cldc.jar'):
                start = mark()
                got = serial('--send', f'fw89 java run {jar} {main}' + r'\n',
                             '--expect', r'javad: .* (exited|failed) -?\d+ in \d+ ms',
                             '--timeout', '60')
                log = lines(ROOT / 'build/run' / name / 'serial.log', start)
                return got and log, log

            ok, log = program('HelloCLDC')
            # What the VM said is on the console; how the run ended is in its output.
            start = mark()
            got = serial('--send', r'fw89 java output' + r'\n',
                         '--expect', r'java: output \d+ bytes', '--timeout', '10')
            log += lines(ROOT / 'build/run' / name / 'serial.log', start)
            check(ok and got and any('HelloCLDC failed -5 in ' in l for l in log) and
                  any('VM Error, Internal Error' in l for l in log) and
                  any('ShouldNotReachHere()' in l for l in log) and
                  any('VM fatal error: breakpoint' in l for l in log),
                  'java: a fatal error of the VM ends the run')
            ok, log = program('HelloCLDC')
            check(ok and all(line in log for line in CLDC_LINES) and
                  any(re.fullmatch(r'HelloCLDC: free \d+ after gc, kept 299', l) for l in log) and
                  any('HelloCLDC exited 0 in ' in l for l in log), 'java: CLDC program')
            version = SIEMENS_PLATFORM[board].split('/')[1]
            check(f'HelloCLDC: encoding ISO8859_1 locale en-US OSVersion {version}' in log,
                  f'java: encoding ISO8859_1, locale en-US, com.siemens.OSVersion {version} (D68)')
            ok, log = program('HelloCLDC', 'badmap.jar')
            check(ok and any('Inconsistent or missing stackmap at target' in l for l in log)
                  and any('badmap.jar HelloCLDC exited 1 in ' in l for l in log)
                  and 'HelloCLDC: start' not in log,
                  'java: missing stack maps rejected before main')
            ok, log = program('NoSuch')
            check(ok and any('NoSuch failed' in l for l in log) and
                  any('NoClassDefFoundError' in l for l in log), 'java: a failed run is reported')
            ok, log = program('HelloCLDC')
            check(ok and 'HelloCLDC: exit 0' in log and any('HelloCLDC exited 0 in' in l
                                                           for l in log),
                  'java: the run after a failed one')

            def console(cmd, timeout=20):
                start = mark()
                got = serial('--send', cmd + r'\n', '--expect', r'java: (OK|FAIL)',
                             '--timeout', str(timeout))
                return got, lines(ROOT / 'build/run' / name / 'serial.log', start)

            got, log = console('fw89 java jazelle selftest')
            passed = [l for l in log if re.match(r'jazelle: selftest \S+ +ok:', l)]
            check(got and 'java: OK' in log and len(passed) == 9 and
                  any(re.match(r'jazelle: selftest spill +ok: exit table ', l) for l in log) and
                  any(re.match(r'jazelle: selftest config +ok: exit fatal r0 00000001 ', l)
                      for l in log),
                  'java: the Jazelle handlers entered directly')
            got, log = console('fw89 java jazelle tests', 60)
            null_load = '01 03 2e fe'
            check(got and 'java: OK' in log and
                  f'jazelle: null code {null_load}' in log and
                  f'jazelle: cached code 04 05 06 07 08 {null_load}' in log and
                  any(re.match(r'jazelle: null +exit N op 2e off 2 ', l) for l in log) and
                  any(re.match(r'jazelle: cached +exit N op 2e off 7 ', l) for l in log) and
                  any(re.match(r'jazelle: fast +exit H op cb off 1 ', l) for l in log),
                  'java: Jazelle null array operands and completion of the probe suite')
            got, log = console('fw89 java jazelle scan', 60)
            rows = [l for l in log if re.match(r'jazelle: scan [0-9a-f]{2}-', l)]
            expected = [f'jazelle: scan {32 * i:02x}-{32 * i + 31:02x} {row}'
                        for i, row in enumerate(JAZELLE_SCAN)]
            check(got and 'java: OK' in log and rows == expected, 'java: the Jazelle opcode scan')
            got, _ = console('fw89 java jazelle on')
            ok, log = program('HelloCLDC')
            got2, _ = console('fw89 java jazelle off')
            check(got and got2 and ok and all(line in log for line in CLDC_LINES) and
                  'javad: Jazelle on' in log and
                  any(re.match(r'javad: Jazelle off: \d+ preempts, [1-9]\d* configurations, ', l)
                      for l in log) and
                  any('HelloCLDC exited 0 in ' in l for l in log),
                  'java: a run with Jazelle on')

            # The Files steps open jars on the card (S68: no slot, D69).
            if board in NO_CARD:
                print('SKIP java: Files and the card steps, the phone has no card slot (D69)',
                      flush=True)
            else:
                # Files (the idle screen's right soft key): the card (the last drive), Games, hello-cldc.jar (after
                # the long name's two files and its .jad); Back returns to Files.
                roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
                keys = qemu_keys(board, roles)
                for k in ('soft_right', 'up', 'center', 'center', 'down', 'down', 'down', 'center'):
                    run([PY, 'tools/emu/emu.py', 'key', name, keys[k]])
                    emu.phone_sleep(name, 1)
                got = serial('--expect', r'javad: /card/Games/hello-cldc.jar HelloCLDC exited 0 in ',
                             '--timeout', '60')
                emu.phone_sleep(name, 1)
                run([PY, 'tools/emu/emu.py', 'key', name, keys['soft_right']])
                emu.phone_sleep(name, 1)
                got = got and serial('--send', r'fw89 ui-state' + r'\n',
                                     '--expect', r'ui-state: files/', '--timeout', '5')
                check(got, 'java: Files runs a jar on the card, Back returns to Files')

                # The long name, two rows up (its .jad comes first): Install copies both to
                # a folder of /data/Java named after its MIDlet-Name, under a shorter name, and it
                # runs from there as a CLDC program.
                for k in ('up', 'up', 'center', 'soft_left'):
                    run([PY, 'tools/emu/emu.py', 'key', name, keys[k]])
                    emu.phone_sleep(name, 1)
                got = serial('--expect', rf'javad: /data/Java/FW89 Long Name/{LONG_JAR[:INSTALLED_BASE]}\.jar HelloCLDC exited 0 in ',
                             '--timeout', '60')
                run([PY, 'tools/emu/emu.py', 'key', name, keys['soft_right']])
                emu.phone_sleep(name, 1)
                check(got, 'java: Files installs a jar whose name is too long, with its .jad, and runs it')

                # A MIDlet left running (the switcher names it, END goes to the idle screen);
                # another jar from Files asks to stop it, then runs.
                got = serial('--send', r'fw89 j2me run game' + r'\n', '--expect', 'j2me: started',
                             '--timeout', '30')
                emu.phone_sleep(name, 3)
                for k in ('app_switcher', 'left'):
                    run([PY, 'tools/emu/emu.py', 'key', name, keys[k]])
                    emu.phone_sleep(name, 1)
                tmp = work
                check(shot(tmp / 'switcher.png'), 'java: screenshot of the switcher')
                run([PY, 'tools/emu/emu.py', 'key', name, keys['end']])
                emu.phone_sleep(name, 1)
                run([PY, 'tools/emu/emu.py', 'key', name, keys['soft_right']])
                emu.phone_sleep(name, 1)
                for k in ('down', 'down', 'center'):
                    run([PY, 'tools/emu/emu.py', 'key', name, keys[k]])
                    emu.phone_sleep(name, 1)
                check(shot(tmp / 'stop-question.png'), 'java: screenshot of the stop question')
                run([PY, 'tools/emu/emu.py', 'key', name, keys['soft_left']])
                got = got and serial('--expect', r'javad: /data/Java/game\.jar MIDlet  exited',
                                     '--timeout', '30')
                got = got and serial('--expect',
                                     r'javad: /card/Games/hello-cldc\.jar HelloCLDC exited 0 in ',
                                     '--timeout', '60')
                run([PY, 'tools/emu/emu.py', 'key', name, keys['soft_right']])
                emu.phone_sleep(name, 1)
                check(got, 'java: another jar asks to stop the running MIDlet, then runs')

                got = serial('--send', r'fw89 files open /card/Nothing/no-midlet.jar\n',
                             '--expect', r'no MIDlet-1', '--timeout', '60')
                emu.phone_sleep(name, 2)
                got = got and serial('--send', r'fw89 ui-state\n',
                                     '--expect', r'ui-state: j2me/run\b', '--timeout', '10')
                run([PY, 'tools/emu/emu.py', 'key', name, keys['soft_right']])
                emu.phone_sleep(name, 1)
                got = got and serial('--send', r'fw89 ui-state\n',
                                     '--expect', r'ui-state: files/folder\b', '--timeout', '10')
                check(got, 'java: a jar without a MIDlet opened in Files says why, Back returns there')
                run([PY, 'tools/emu/emu.py', 'key', name, keys['end']])
                emu.phone_sleep(name, 1)

            def suite(jar):
                """Starts a MIDlet suite after a stop, waits for its end: the console
                lines since its start."""
                start = mark()
                serial('--send', r'fw89 java stop' + r'\n', '--timeout', '3')
                got = serial('--send', f'fw89 j2me run {jar}' + r'\n',
                             '--expect', r'javad: .* (exited|failed) -?\d+ in \d+ ms',
                             '--timeout', '60')
                return got, lines(ROOT / 'build/run' / name / 'serial.log', start)

            got, out = suite('stockcldc')
            check(got and any('javad: /data/Games/StockCLDC/stockcldc.jar' in l and
                              ' exited 0 in ' in l for l in out),
                  'java: a suite in /data/Games/<folder>/ is listed and runs')

            # FW89's folder for games is Java, which came with the data here; javad makes no stock
            # folders (doc/java-games.md).
            boot = lines(ROOT / 'build/run' / name / 'serial.log', 0)
            check('javad: /data/Java' in boot and
                  not any(l.startswith('javad: made') for l in boot),
                  'java: javad makes no folders for games besides Java')
            if board not in NO_CARD:
                start = mark()
                got = serial('--send', r'fw89 j2me list' + r'\n', '--expect', r'j2me: stockcldc ',
                             '--timeout', '10')
                check(got and any(l.startswith('j2me: cldc-v2 ')
                                  for l in lines(ROOT / 'build/run' / name / 'serial.log', start)),
                      'java: a suite in a folder of the card\'s Java folder is listed')
                serial('--send', r'fw89 java stop' + r'\n', '--timeout', '3')
                got = serial('--send', r'fw89 j2me open /card/jAvA/Renamed/CLDC240.jad' + r'\n',
                             '--expect', r'javad: /card/jAvA/Renamed/cldc-v2\.jar HelloCLDC exited 0 in ',
                             '--timeout', '60')
                check(got, 'java: a .jad opened runs the jar its MIDlet-Jar-URL names')

            w, h = SIZES[board]
            start = mark()
            got = serial('--send', r'fw89 j2me run hello' + r'\n', '--expect', 'j2me: started',
                         '--timeout', '30')
            got = got and serial('--expect', f'HelloMIDlet: canvas {w}x{h} free',
                                 '--timeout', '30')
            check(got, 'java: MIDlet started')
            check('HelloMIDlet: weak ok' in lines(ROOT / 'build/run' / name / 'serial.log', start),
                  'java: a repeated GC clears a weak reference on the MIDlet heap')
            emu.phone_sleep(name, 2.5)
            golden_dir = GOLDENS / board / 'goldens'
            tmp = work
            tmp.mkdir(parents=True, exist_ok=True)
            actual = tmp / 'hello.png'
            reg = wait_registered(name)
            check(reg is None, f'java: {reg or "on the network (registered, or camped when receive only)"}')
            check(shot(actual), 'java: screenshot')
            if a.update:
                golden_dir.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(actual, golden_dir / 'java-hello.png')
                print(f'wrote {golden_dir / "java-hello.png"}')
            check(run([PY, 'tools/emu/emu.py', 'compare', actual,
                       emu_golden(board, 'java-hello.png')]).returncode == 0,
                  'java: the MIDlet screen is golden/java-hello.png')
            run([PY, 'tools/emu/emu.py', 'key', name, '5'])
            emu.phone_sleep(name, 1)
            check(shot(tmp / 'hello-key.png'), 'java: screenshot after the key')
            check(run([PY, 'tools/emu/emu.py', 'compare', tmp / 'hello-key.png',
                       emu_golden(board, 'java-hello.png')]).returncode != 0,
                  'java: the key changed the screen')
            # A stop returns once the MIDlet has ended, not after javad's whole wait
            # (JAVA_MIDLET_STOP_MS, 2 s).
            start = mark()
            got = serial('--send', r'fw89 java stop' + r'\n', '--expect', r'java: stop \d+ ms',
                         '--timeout', '10')
            took = [int(m.group(1)) for l in lines(ROOT / 'build/run' / name / 'serial.log', start)
                    if (m := re.fullmatch(r'java: stop (\d+) ms', l))]
            check(got and took and took[0] < 1000,
                  f'java: a stop returns once the MIDlet has ended ({took} ms)')
            # After the golden: a MIDlet that ended leaves its toast while the UI is held.
            got, out = suite('unicode')
            check(got and any('javad: /data/Games/\u0422\u0435\u0441\u0442/unicode.jar MIDlet ' in l and
                              ' exited 0 in ' in l for l in out),
                  'java: a suite in a folder with a Cyrillic name runs')
            ok, log = suite('wake')
            check(ok and any('wake.jar MIDlet  exited 0 in ' in l for l in log) and
                  any('WakeMIDlet: 40 runnables' in l for l in log),
                  'java: wake-ups while the event loop waits')
            # JBenchmark's frames: repaint() and callSerially() of itself; each phase painted.
            ok, log = suite('serial')
            frames = [int(m.group(1)) for l in log
                      if (m := re.search(r'SerialMIDlet: phase \d frames (\d+) in \d+ ms', l))]
            check(ok and len(frames) == 2 and min(frames) >= 5 and
                  any('serial.jar MIDlet  exited 0 in ' in l for l in log),
                  f'java: frames by repaint() and callSerially() ({frames})')
            ok, log = suite('missing')
            check(ok and any('missing.jar MIDlet  exited 1 in ' in l for l in log) and
                  any('NoSuchMethodError' in l for l in log),
                  'java: a method that is in no class of the jar')
            ok, log = program('HelloCLDC')
            check(ok and 'HelloCLDC: exit 0' in log, 'java: the phone goes on after it')

            def keyed(jar, ready, keys, end):
                """Runs a MIDlet, presses keys once it is ready and the end key: the console
                lines up to its end."""
                start = mark()
                serial('--send', r'fw89 java stop' + r'\n', '--timeout', '3')
                got = serial('--send', f'fw89 j2me run {jar}' + r'\n', '--expect', ready,
                             '--timeout', '60')
                emu.phone_sleep(name, 1.5)
                for k in keys + [end]:
                    run([PY, 'tools/emu/emu.py', 'key', name, k])
                    time.sleep(0.6)
                got = got and serial('--expect', r'javad: .* (exited|failed) -?\d+ in \d+ ms',
                                     '--timeout', '20')
                return got, lines(ROOT / 'build/run' / name / 'serial.log', start)

            # The key codes FW89 picks from a suite's code (doc/java.md, "Key codes").
            ok, log = keyed('keys', 'KeysMIDlet: codes', ['up', 'f1', 'kp_enter', '5'], 'f2')
            want = ['MIDP: keys siemens', 'KeysMIDlet: codes up -59 down -60 left -61 right -62 '
                    'fire -26', 'KeysMIDlet: key -59 game 1 name NAVI-UP', 'KeysMIDlet: key -1 game 8',
                    'KeysMIDlet: key -26 game 8', 'KeysMIDlet: key 53 game 8',
                    'KeysMIDlet: key -4 game 8']
            check(ok and all(any(w in l for l in log) for w in want) and
                  any('keys.jar MIDlet  exited 0 in ' in l for l in log),
                  'java: a Siemens game gets the Siemens key codes')
            ok, log = keyed('nokia', 'NokiaMIDlet: pixels', ['up', 'f1', 'kp_enter'], 'f2')
            want = ['MIDP: keys nokia', 'NokiaMIDlet: pixels ok', 'NokiaMIDlet: key -1 game 1',
                    'NokiaMIDlet: key -6 game 0', 'NokiaMIDlet: key -5 game 8']
            check(ok and all(any(w in l for l in log) for w in want) and
                  any('nokia.jar MIDlet  exited 0 in ' in l for l in log),
                  "java: a Nokia game gets Nokia's key codes and UI API")
            # A GameCanvas(true) gets every key with the Siemens set, as the stock phones give
            # it (Chess Master's "Enable Sounds?").
            ok, log = keyed('suppress', 'SuppressMIDlet: ready', ['up', 'kp_enter', 'f2'], 'f1')
            want = ['SuppressMIDlet: key -59', 'SuppressMIDlet: key -26', 'SuppressMIDlet: key -4',
                    'SuppressMIDlet: sound yes']
            check(ok and all(any(w in l for l in log) for w in want) and
                  any('suppress.jar MIDlet  exited 0 in ' in l for l in log),
                  'java: a game canvas that suppresses key events still gets the keys')
            # What the phones' own MIDlets rely on (doc/java.md, "The phones' own MIDlets").
            ok, log = keyed('stock', 'StockMIDlet: menu', ['kp_enter'], 'f2')
            want = ['MIDP: keys siemens', 'StockMIDlet: imei 15 digits',
                    f'StockMIDlet: properties true {SIEMENS_PLATFORM[board][-2:]} en HH:mm null',
                    'StockMIDlet: files own user',
                    'StockMIDlet: painted the buffer', 'StockMIDlet: chose 1',
                    'StockMIDlet: destroyApp 1', 'stock.jar MIDlet  exited 0 in ']
            bad = ['StockMIDlet: files own user ', 'StockMIDlet: destroyApp 2', 'callback threw', 'destroyApp threw']
            check(ok and all(any(w in l for l in log) for w in want) and
                  not any(b in l for b in bad for l in log),
                  "java: the stock MIDlets' needs: first paint, IMEI, OptionsMenu, one destroyApp, "
                  "properties in any case, files; FW89's own files are refused")

            # D74: a game for a 132x176 phone that never asks for the size (small.jar) is
            # centred at that size on a larger screen, and fills a screen of its size; its
            # "Centre on screen" option centres it at the size chosen.
            def small(path):
                start = mark()
                serial('--send', r'fw89 java stop' + r'\n', '--timeout', '3')
                got = serial('--send', r'fw89 j2me run small' + r'\n',
                             '--expect', 'SmallMIDlet: painted', '--timeout', '60')
                emu.phone_sleep(name, 1.5)
                got = got and shot(path)
                return got, lines(ROOT / 'build/run' / name / 'serial.log', start)

            def fit(gw, gh, sw, sh):
                """fw89.midp.Centre.place(FIT, ...): x, y, width, height."""
                k = min(sw // gw, sh // gh)
                dw, dh = gw * k, gh * k
                if dw < sw and dh < sh:
                    if sw * gh <= sh * gw:
                        dw, dh = sw, (gh * sw + gw // 2) // gw
                    else:
                        dw, dh = (gw * sh + gh // 2) // gh, sh
                    dw, dh = min(dw, sw), min(dh, sh)
                    if dw * 4 < gw * 5 and dh * 4 < gh * 5:
                        dw, dh = gw * k, gh * k
                return (sw - dw) // 2, (sh - dh) // 2, dw, dh

            def placed(path, x, y, w, h, colour, corners=True):
                """The game at (x, y), w x h: red corners (the top left only when it was cut),
                colour inside, black around it within the screen."""
                from PIL import Image
                im = Image.open(path).convert('RGB')

                def near(p, c):
                    return all(abs(a - b) <= 12 for a, b in zip(p, c))
                red = (255, 0, 0)
                at = [(x, y, red), (x + w // 2, y + h // 2, colour)]
                if corners:
                    at += [(x + w - 1, y, red), (x, y + h - 1, red), (x + w - 1, y + h - 1, red)]
                else:
                    at += [(x + w - 1, y + h - 1, colour)]
                around = [(x - 1, y), (x, y - 1), (x + w, y + h - 1), (x + w - 1, y + h)]
                around = [p for p in around if 0 <= p[0] < im.width and 0 <= p[1] < im.height]
                return (all(near(im.getpixel((px, py)), c) for px, py, c in at) and
                        all(near(im.getpixel(p), (0, 0, 0)) for p in around))

            blue, green = (0x20, 0x60, 0xc0), (0x20, 0xa0, 0x40)
            # Scaled to fit by default (doc/java.md "Scaling"): on the EL71 a 132x176 game
            # fills the screen; on the S75 and S68 it is the screen's size.
            x, y, sw_, sh_ = fit(132, 176, w, h)
            ok, log = small(tmp / 'small.png')
            check(ok and any('MIDP: screen auto scale fit' in l for l in log) and
                  any('MIDP: game size 132x176' in l for l in log) and
                  (sw_ == 132 or any(f'MIDP: scaled 132x176 to {sw_}x{sh_}' in l for l in log)) and
                  placed(tmp / 'small.png', x, y, sw_, sh_, blue),
                  f'java: a 132x176 game that never asks for the size fills {x},{y} {sw_}x{sh_}')
            run([PY, 'tools/emu/emu.py', 'key', name, '5'])
            emu.phone_sleep(name, 1.5)
            check(shot(tmp / 'small-key.png') and placed(tmp / 'small-key.png', x, y, sw_, sh_, green),
                  'java: a key reaches the scaled game')
            got = serial('--send', r'fw89 j2me scale small off' + r'\n',
                         '--expect', r'j2me: scale small off 0', '--timeout', '5')
            ox, oy = (w - 132) // 2, (h - 176) // 2
            ok, log = small(tmp / 'small-off.png')
            check(got and ok and any('MIDP: screen auto scale off' in l for l in log) and
                  placed(tmp / 'small-off.png', ox, oy, 132, 176, blue),
                  f'java: unscaled, the 132x176 game is centred at {ox},{oy}')
            got = serial('--send', r'fw89 j2me scale small smooth' + r'\n',
                         '--expect', r'j2me: scale small smooth 0', '--timeout', '5')
            x, y, sw_, sh_ = fit(132, 176, w, h)
            ok, log = small(tmp / 'small-smooth.png')
            check(got and ok and any('MIDP: screen auto scale smooth' in l for l in log) and
                  placed(tmp / 'small-smooth.png', x, y, sw_, sh_, blue),
                  f'java: "Smooth" scales the 132x176 game to {x},{y} {sw_}x{sh_} too')
            got = serial('--send', r'fw89 j2me scale small fit' + r'\n',
                         '--expect', r'j2me: scale small fit 0', '--timeout', '5')
            got = got and serial('--send', r'fw89 j2me centre small 128x128' + r'\n',
                                 '--expect', r'j2me: centre small 128x128 0', '--timeout', '5')
            ok, log = small(tmp / 'small-128.png')
            x, y, sw_, sh_ = fit(128, 128, w, h)
            check(got and ok and any('MIDP: screen 128x128' in l for l in log) and
                  placed(tmp / 'small-128.png', x, y, sw_, sh_, blue, corners=False),
                  f'java: "Centre on screen" at 128x128 shows it at {x},{y} {sw_}x{sh_}')
            serial('--send', r'fw89 j2me centre small auto' + r'\n', '--timeout', '5')
            serial('--send', r'fw89 j2me scale small fit' + r'\n', '--timeout', '5')
            # D68: FW89's platform string unless the suite's "Phone name" option says Siemens.
            platform = SIEMENS_PLATFORM[board]
            got = serial('--send', r'fw89 j2me platform small siemens' + r'\n',
                         '--expect', r'j2me: platform small siemens 0', '--timeout', '5')
            ok, log = small(tmp / 'small-siemens.png')
            got = got and serial('--send', r'fw89 j2me platform small auto' + r'\n',
                                 '--expect', r'j2me: platform small auto 0', '--timeout', '5')
            ok2, log2 = small(tmp / 'small-auto.png')
            check(got and ok and ok2 and f'MIDP: platform {platform}' in log and
                  'MIDP: platform FW89 (phoneME CLDC HotSpot)' in log2,
                  f'java: "Phone name" Siemens gives {platform}, automatic FW89\'s own')
            serial('--send', r'fw89 java stop' + r'\n', '--timeout', '5')

            # powerd switches the phone off when it misses its heartbeat for ten seconds.
            start = mark()
            got = serial('--send', r'fw89 j2me run busy' + r'\n', '--expect', 'j2me: started',
                         '--timeout', '30')
            emu.phone_sleep(name, 13)
            got = got and serial('--send', r'fw89 java status' + r'\n',
                                 '--expect', r'java: status running', '--timeout', '5')
            got = got and serial('--send', r'fw89 ui-state' + r'\n',
                                 '--expect', r'ui-state: ', '--timeout', '5')
            log = lines(ROOT / 'build/run' / name / 'serial.log', start)
            check(got and any(l.startswith('java: status running') for l in log) and
                  any(l.startswith('ui-state:') for l in log) and
                  not any('missed its heartbeat' in l for l in log),
                  'java: the phone answers while a MIDlet never waits')
            start = mark()
            got = serial('--send', r'fw89 java stop' + r'\n', '--expect', r'java: stop \d+ ms',
                         '--timeout', '10')
            log = lines(ROOT / 'build/run' / name / 'serial.log', start)
            check(got and any('BusyMIDlet: stopped' in l for l in log),
                  'java: a MIDlet that never waits is stopped')

            # A game that draws, prints and lights the screen as fast as it can (flood.jar): the
            # messages it makes leave the keys their turn, and END leaves it.
            start = mark()
            got = serial('--send', r'fw89 j2me run flood' + r'\n', '--expect',
                         r'FloodMIDlet: frame [1-9]\d*', '--timeout', '60')
            emu.phone_sleep(name, 11)
            serial('--send', r'fw89 gfx-stats reset' + r'\n', '--timeout', '1')
            emu.phone_sleep(name, 2)
            serial('--send', r'fw89 gfx-stats' + r'\n', '--expect', 'gfx-stats: done',
                   '--timeout', '5')
            rate = [float(m[1]) for l in lines(ROOT / 'build/run' / name / 'serial.log', start)
                    if (m := re.search(r'gfx-stats: window .*\((\d+\.\d+)/s\)', l))]
            check(bool(rate) and 15 <= rate[-1] <= 36,
                  f'java: at most a frame every 30 ms goes to the screen ({rate[-1:]}/s)')
            got = got and serial('--send', r'fw89 ui-state' + r'\n',
                                 '--expect', r'ui-state: j2me/run\b', '--timeout', '5')
            run([PY, 'tools/emu/emu.py', 'key', name, 'f4'])
            emu.phone_sleep(name, 2)
            got = got and serial('--send', r'fw89 ui-state' + r'\n',
                                 '--expect', r'ui-state: home', '--timeout', '5')
            got = got and serial('--send', r'fw89 java stop' + r'\n',
                                 '--expect', r'java: stop \d+ ms', '--timeout', '10')
            log = lines(ROOT / 'build/run' / name / 'serial.log', start)
            check(got and not any('missed its heartbeat' in l for l in log),
                  'java: END leaves a MIDlet that draws as fast as it can')
            check(any('FloodMIDlet: caught OutOfMemoryError' in l for l in log),
                  'java: a MIDlet catches its OutOfMemoryError and goes on')
            check(any('FloodMIDlet: \u043f\u043e-\u0440\u0443\u0441\u0441\u043a\u0438' in l for l in log),
                  'java: what a program prints is UTF-8')

            # A suite's own class of a vendor's name that extends a class of its jar is used, a
            # copy of FW89's is not (vendor.jar; doc/java-vendor-api.md).
            start = mark()
            got = serial('--send', r'fw89 j2me run vendor' + r'\n', '--expect',
                         'VendorMIDlet: painted', '--timeout', '60')
            log = lines(ROOT / 'build/run' / name / 'serial.log', start)
            check(got and any("VendorMIDlet: canvas the jar's" in l for l in log) and
                  any("VendorMIDlet: sound FW89's" in l for l in log),
                  "java: a suite's own vendor class that FW89's can't stand in for")
            serial('--send', r'fw89 java stop' + r'\n', '--timeout', '5')

            # A form opens at its top, though its field is further down; a menu has no boxes.
            from PIL import Image
            got = serial('--send', r'fw89 j2me run screens' + r'\n', '--expect',
                         'ScreensMIDlet: form', '--timeout', '60')
            # The form switches to the list after five phone seconds. Capture directly
            # so starting another Python interpreter cannot use up the remaining time.
            emu.phone_sleep(name, 1)
            if got:
                emu.shot(name, tmp / 'form.png')
            check(got and (255, 0, 0) in set(Image.open(tmp / 'form.png').convert('RGB').getdata()),
                  'java: a form opens at its top')
            got = serial('--expect', 'ScreensMIDlet: list', '--timeout', '30')
            emu.phone_sleep(name, 2)
            got = got and shot(tmp / 'list.png')
            rows = Image.open(tmp / 'list.png').convert('RGB').crop((0, h // 4, w - 4, h * 3 // 4))
            check(got and (0, 0, 0) not in set(rows.getdata()), 'java: a menu has no tick boxes')
            serial('--send', r'fw89 java stop' + r'\n', '--timeout', '5')

            if board not in NO_CARD:
                # Apps with the card's jars, the card out, and in again.
                got = serial('--send', r'fw89 j2me open /card/jAvA/Renamed/CLDC240.jad' + r'\n',
                             '--expect', r'HelloCLDC exited 0 in ', '--timeout', '60')
                emu.phone_sleep(name, 2)
                run([PY, 'tools/emu/emu.py', 'key', name, 'f2'])
                emu.phone_sleep(name, 2)
                got = got and serial('--send', r'fw89 apps dir /card/jAvA' + r'\n', '--expect',
                             'apps: OK dir', '--timeout', '10')

                def jars_shown(what):
                    emu.phone_sleep(name, 4)
                    if not shot(work / f'{what}.png'):
                        return None
                    im = Image.open(work / f'{what}.png').convert('RGB')
                    return im.crop((0, im.height // 8, im.width, im.height * 7 // 8)).tobytes()

                def card_slot(inserted):
                    run([PY, 'tools/emu/emu.py', 'mon', name, 'qom-set',
                         '/machine/peripheral/SD_SLOT', 'inserted', inserted])
                    emu.phone_sleep(name, 4)

                before = jars_shown('card-in')
                card_slot('false')
                without = jars_shown('card-out')
                card_slot('true')
                again = jars_shown('card-again')
                check(got and before and before == again and before != without,
                      "java: the open list follows the card")

        finally:
            run([PY, 'tools/emu/emu.py', 'stop', name])
    finally:
        shutil.rmtree(data, ignore_errors=True)
        shutil.rmtree(card, ignore_errors=True)
    for f in failures:
        print(f'FAIL {board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {board}: java')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
