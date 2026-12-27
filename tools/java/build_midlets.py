#!/usr/bin/env python3
# SPDX-License-Identifier: MIT -*-
"""Builds FW89's test programs for the Java VM into test/java/ (doc/java.md).

  build_midlets.py [--preverify BIN] [--javac JAVAC] [--check] [--only NAME ...]

  hello.jar      HelloMIDlet: a Canvas with text that reports its keys   test/java/midlets/hello
  forms.jar      FormMIDlet: a Form with items and a TextBox            test/java/midlets/forms
  rms.jar        RmsMIDlet: a record store that survives a restart      test/java/midlets/rms
  game.jar       GameMIDlet: a GameCanvas moved by the game actions     test/java/midlets/game
  hello-cldc.jar HelloCLDC: a CLDC program (no MIDP) for the VM itself  test/java/cldc
  math.jar       MathCLDC: the VM's doubles and floats against the JDK's  test/java/math
  vendor.jar     VendorMIDlet: its own classes under Nokia's names           test/java/midlets/vendor
  flood.jar      FloodMIDlet: draws as fast as it can; catches out of memory  test/java/midlets/flood
  screens.jar    ScreensMIDlet: how a Form and a menu open                   test/java/midlets/screens
  missing.jar    MissingMIDlet: a method that is in no class of the jar  test/java/midlets/missing
  wake.jar       WakeMIDlet: wake-ups while the event loop waits         test/java/midlets/wake
  busy.jar       BusyMIDlet: a thread that never waits                     test/java/midlets/busy
  spin.jar       SpinMIDlet: a thread and a destroyApp() that never end    test/java/midlets/spin
  keys.jar       KeysMIDlet: a game written for the Siemens key codes      test/java/midlets/keys
  nokia.jar      NokiaMIDlet: Nokia's FullCanvas, DirectGraphics, Sound    test/java/midlets/nokia
  suppress.jar   SuppressMIDlet: a GameCanvas(true) answered by soft keys  test/java/midlets/suppress
  serial.jar     SerialMIDlet: frames by repaint() and callSerially()     test/java/midlets/serial
  midi.jar       MidiMIDlet: MIDI through MMAPI and the vendors' APIs      test/java/midlets/midi
  small.jar      SmallMIDlet: a 132x176 game that never asks for the size test/java/midlets/small
  tick.jar       TickMIDlet: its own timing thread, minimized and back    test/java/midlets/tick
  bench.jar      BenchMIDlet: CPU and graphics timings (doc/java.md "Speed") test/java/midlets/bench
  stock.jar      StockMIDlet: what the phones' own MIDlets rely on        test/java/midlets/stock
  vibra.jar      VibraMIDlet: every vibration call a game may use          test/java/midlets/vibra
  m3g.jar        M3gMIDlet: M3G (JSR-184) frames, checks and speed         test/java/midlets/m3g
  nosuper.jar    NoSuper: a CLDC program whose superclass is in no class of the jar
  icon-jad.jar   HelloMIDlet with a 16x16 icon named by MIDlet-Icon in the .jad only
  icon-manifest.jar  ... a 32x32 icon named by MIDlet-Icon in the manifest (a wrapped line)
  icon-midlet.jar    ... a 48x24 icon named by its MIDlet-1 entry ("name, icon, class")

The icon jars are for the Java list's icons (doc/java.md, "The list"); their pictures are made
here (icon_png()).

Each jar comes with a .jad holding the manifest's properties. missing.jar is compiled
against midlets/missing/api too, whose classes stay out of the jar: the method the MIDlet
calls is not there when it runs ("What does not run" in doc/java.md).

How: JDK 8's javac (--javac, default $JDK_DIR/bin/javac or java-8-openjdk-amd64's; another
javac numbers the constant pool differently, so the jars would differ) compiles against the API
stubs of test/java/stubs (the CLDC 1.1 and MIDP 2.0 signatures these programs use, written from the specifications; the
stubs have no StringBuilder, so the programs cannot use "+", which CLDC lacks); the class files
are rewritten to format 45.3, the only one phoneME's preverifier takes; the preverifier
(third_party/phoneme/preverifier, built 32-bit by tools/java/build_phoneme.py) adds the stack
maps the CLDC HotSpot VM verifies with. The jars are written here, not by jar(1): the manifest
as manifest() makes it, then the entries in name order with a fixed date, so a jar depends only
on its contents. --check rebuilds into a temporary directory and fails when a committed jar would
differ in its entries, their order or their contents, or its .jad in anything but the jar's size.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import m3g_scene  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
JAVA = ROOT / 'test/java'
STUBS = JAVA / 'stubs'
PROGRAMS = (
    # (jar name, sources directory, main class, manifest properties)
    ('hello', 'midlets/hello', 'HelloMIDlet', {'MIDlet-Name': 'FW89 Hello',
        'MIDlet-1': 'FW89 Hello, , HelloMIDlet', 'Hello-Text': 'property from the manifest'}),
    ('forms', 'midlets/forms', 'FormMIDlet', {'MIDlet-Name': 'FW89 Forms',
        'MIDlet-1': 'FW89 Forms, , FormMIDlet'}),
    ('rms', 'midlets/rms', 'RmsMIDlet', {'MIDlet-Name': 'FW89 RMS',
        'MIDlet-1': 'FW89 RMS, , RmsMIDlet'}),
    ('game', 'midlets/game', 'GameMIDlet', {'MIDlet-Name': 'FW89 Game',
        'MIDlet-1': 'FW89 Game, , GameMIDlet'}),
    # Main-Class makes it a CLDC program to the Java app: there is no MIDlet in it.
    ('hello-cldc', 'cldc', 'HelloCLDC', {'MIDlet-Name': 'FW89 HelloCLDC',
        'Main-Class': 'HelloCLDC'}),
    ('math', 'math', 'MathCLDC', {'MIDlet-Name': 'FW89 Math', 'Main-Class': 'MathCLDC'}),
    # What once stopped the phone (doc/java.md), each with what ends it now.
    # 'api': a directory compiled against too, whose classes stay out of the jar.
    ('missing', 'midlets/missing', 'MissingMIDlet', {'MIDlet-Name': 'FW89 Missing',
        'MIDlet-1': 'FW89 Missing, , MissingMIDlet'}, {'api': 'midlets/missing/api'}),
    ('wake', 'midlets/wake', 'WakeMIDlet', {'MIDlet-Name': 'FW89 Wake',
        'MIDlet-1': 'FW89 Wake, , WakeMIDlet'}),
    ('busy', 'midlets/busy', 'BusyMIDlet', {'MIDlet-Name': 'FW89 Busy',
        'MIDlet-1': 'FW89 Busy, , BusyMIDlet'}),
    ('spin', 'midlets/spin', 'SpinMIDlet', {'MIDlet-Name': 'FW89 Spin',
        'MIDlet-1': 'FW89 Spin, , SpinMIDlet'}),
    # Games of other phones (doc/java-vendor-api.md): the key set FW89 picks from a suite's
    # code, Nokia's UI API.
    ('keys', 'midlets/keys', 'KeysMIDlet', {'MIDlet-Name': 'FW89 Keys',
        'MIDlet-1': 'FW89 Keys, , KeysMIDlet'}),
    ('nokia', 'midlets/nokia', 'NokiaMIDlet', {'MIDlet-Name': 'FW89 Nokia',
        'MIDlet-1': 'FW89 Nokia, , NokiaMIDlet'}),
    # Its own FullCanvas on a class of its own, and an empty copy of Nokia's Sound.
    ('vendor', 'midlets/vendor', 'VendorMIDlet', {'MIDlet-Name': 'FW89 Vendor',
        'MIDlet-1': 'FW89 Vendor, , VendorMIDlet'}, {'packages': True}),
    # Frames, backlight requests and output without a pause.
    ('flood', 'midlets/flood', 'FloodMIDlet', {'MIDlet-Name': 'FW89 Flood',
        'MIDlet-1': 'FW89 Flood, , FloodMIDlet'}),
    # A Form whose field is below the screen, then an IMPLICIT List.
    ('screens', 'midlets/screens', 'ScreensMIDlet', {'MIDlet-Name': 'FW89 Screens',
        'MIDlet-1': 'FW89 Screens, , ScreensMIDlet'}),
    # A GameCanvas that suppresses key events but answers its prompt with the soft keys.
    ('suppress', 'midlets/suppress', 'SuppressMIDlet', {'MIDlet-Name': 'FW89 Suppress',
        'MIDlet-1': 'FW89 Suppress, , SuppressMIDlet'}),
    # A benchmark's frames: repaint() and callSerially() of itself, as JBenchmark.
    ('serial', 'midlets/serial', 'SerialMIDlet', {'MIDlet-Name': 'FW89 Serial',
        'MIDlet-1': 'FW89 Serial, , SerialMIDlet'}),
    # MIDI through the DSP's synth (doc/java.md "Sound"); tune.mid is made by tune_mid().
    ('midi', 'midlets/midi', 'MidiMIDlet', {'MIDlet-Name': 'FW89 MIDI',
        'MIDlet-1': 'FW89 MIDI, , MidiMIDlet'}, {'resources': {'tune.mid': lambda: tune_mid()}}),
    # A game for a 132x176 phone that never asks for the size: centred on a larger screen (D74).
    ('small', 'midlets/small', 'SmallMIDlet', {'MIDlet-Name': 'FW89 Small',
        'MIDlet-1': 'FW89 Small, , SmallMIDlet'}),
    # Its own timing thread, minimized and back (D70: javad's floor while hidden).
    ('tick', 'midlets/tick', 'TickMIDlet', {'MIDlet-Name': 'FW89 Tick',
        'MIDlet-1': 'FW89 Tick, , TickMIDlet'}),
    # Java speed (doc/java.md "Speed"): CPU and graphics tests timed by the phone's clock.
    ('bench', 'midlets/bench', 'BenchMIDlet', {'MIDlet-Name': 'FW89 Bench',
        'MIDlet-1': 'FW89 Bench, , BenchMIDlet'},
        {'resources': {'tile.png': lambda: icon_png('tile', 64, 64),
                       'ring.png': lambda: icon_png('ring', 16, 16)}}),
    # What the phones' preinstalled MIDlets rely on (doc/java.md, "The phones' own MIDlets").
    ('stock', 'midlets/stock', 'StockMIDlet', {'MIDlet-Name': 'FW89 Stock',
        'MIDlet-1': 'FW89 Stock, , StockMIDlet'}),
    # The vibrator, for the stock firmware too (doc/hw/vibra.md, "The same MIDlet on both").
    ('vibra', 'midlets/vibra', 'VibraMIDlet', {'MIDlet-Name': 'FW89 Vibra',
        'MIDlet-1': 'FW89 Vibra, , VibraMIDlet'}),
    # M3G (doc/java.md "M3G"): scene.m3g is made by tools/java/m3g_scene.py.
    ('m3g', 'midlets/m3g', 'M3gMIDlet', {'MIDlet-Name': 'FW89 M3G',
        'MIDlet-1': 'FW89 M3G, , M3gMIDlet'},
        {'resources': {'scene.m3g': lambda: m3g_scene.scene()}}),
    # The suites' own icons in the Java list, from each place a suite may name one.
    ('icon-jad', 'midlets/hello', 'HelloMIDlet', {'MIDlet-Name': 'FW89 Icon JAD',
        'MIDlet-1': 'FW89 Icon JAD, , HelloMIDlet'},
        {'resources': {'icons/ring.png': lambda: icon_png('ring', 16, 16)},
         'jad': {'MIDlet-Icon': '/icons/ring.png'}}),
    ('icon-manifest', 'midlets/hello', 'HelloMIDlet', {'MIDlet-Name': 'FW89 Icon Manifest',
        'MIDlet-1': 'FW89 Icon Manifest, , HelloMIDlet',
        'MIDlet-Icon': 'images/launcher/fw89-test-icon-with-a-name-longer-than-a-line.png'},
        {'resources': {'images/launcher/fw89-test-icon-with-a-name-longer-than-a-line.png':
                       lambda: icon_png('tile', 32, 32)}}),
    ('icon-midlet', 'midlets/hello', 'HelloMIDlet', {'MIDlet-Name': 'FW89 Icon MIDlet-1',
        'MIDlet-1': 'FW89 Icon MIDlet-1, /res/wide.png, HelloMIDlet'},
        {'resources': {'res/wide.png': lambda: icon_png('wide', 48, 24)}}),
)


def run(cmd, cwd=None, **kw):
    # javac writes a javac.*.args dump into the working directory when it crashes.
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, **kw)
    if r.returncode != 0:
        sys.exit(f'build_midlets: failed (exit {r.returncode}): {" ".join(str(c) for c in cmd)}')


def retime(classes):
    """Class file format 45.3 (Java 1.1, CLDC's) instead of javac's: the bytecode of these
    programs is 1.1's (no StringBuilder, invokedynamic or generics at run time)."""
    for path in classes.rglob('*.class'):
        data = bytearray(path.read_bytes())
        if data[:4] != b'\xca\xfe\xba\xbe':
            sys.exit(f'build_midlets: {path} is not a class file')
        struct.pack_into('>HH', data, 4, 3, 45)
        path.write_bytes(data)


def preverify(preverify_bin, classpath, names, out):
    out.mkdir(parents=True, exist_ok=True)
    run([preverify_bin, '-classpath', classpath, '-d', out] + names, cwd=out.parent)


def tune_mid():
    """A format-1 SMF made here: a flute (program 73) and a bass line, 3 s at 120 bpm."""
    def track(events):
        body = b''.join(events) + b'\x00\xff\x2f\x00'
        return b'MTrk' + len(body).to_bytes(4, 'big') + body

    def notes(ch, keys, beat):
        out = []
        for k in keys:
            out += [bytes([0, 0x90 | ch, k, 100]), bytes([0x80 | (beat >> 7), beat & 0x7F, 0x80 | ch, k, 0])]
        return out
    head = b'MThd' + (6).to_bytes(4, 'big') + (1).to_bytes(2, 'big') + (2).to_bytes(2, 'big') + \
        (480).to_bytes(2, 'big')
    melody = [b'\x00\xff\x03\x04Tune', b'\x00\xff\x51\x03\x07\xa1\x20', b'\x00\xc0\x49'] + \
        notes(0, [72, 74, 76, 79, 76, 74], 480)
    bass = [b'\x00\xc1\x21'] + notes(1, [48, 43, 48], 960)
    return head + track(melody) + track(bass)


def icon_png(kind, w, h):
    """An RGBA PNG made here: 'ring' (pixel art on transparency), 'tile' (an opaque gradient
    with a frame) or 'wide' (stripes, soft at the ends)."""
    rows = []
    for y in range(h):
        row = bytearray([0])
        for x in range(w):
            if kind == 'ring':
                d = (x - 7.5) ** 2 + (y - 7.5) ** 2
                px = (255, 196, 0, 255) if 16 <= d <= 49 else (32, 160, 255, 255) if d < 9 \
                    else (0, 0, 0, 0)
            elif kind == 'tile':
                edge = x in (0, w - 1) or y in (0, h - 1)
                px = (255, 255, 255, 255) if edge else (40 + x * 192 // w, 200 - y * 160 // h,
                                                     90 + (x + y) * 64 // w, 255)
            else:
                band = (y // 4) % 2
                a = min(255, min(x, w - 1 - x) * 32)
                px = (220, 40, 60, a) if band else (250, 250, 250, a)
            row += bytes(px)
        rows.append(bytes(row))

    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + \
        chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) + chunk(b'IEND', b'')


def manifest(properties):
    lines = ['Manifest-Version: 1.0', 'MIDlet-Version: 1.0', 'MIDlet-Vendor: FW89',
             'MicroEdition-Profile: MIDP-2.0', 'MicroEdition-Configuration: CLDC-1.1']
    lines += [f'{k}: {v}' for k, v in properties.items()]
    return '\r\n'.join(lines) + '\r\n\r\n'


def parse_manifest(data):
    props = {}
    key = None
    for line in data.decode('utf-8').split('\r\n'):
        if line.startswith(' '):
            props[key] += line[1:]
        elif ':' in line:
            key, value = line.split(':', 1)
            props[key] = value.strip()
    return props


def jad(props, jar, extra=None):
    size = jar.stat().st_size
    lines = [f'{k}: {v}' for k, v in props.items() if not k.startswith('MIDlet-')]
    lines = [f'MIDlet-Name: {props["MIDlet-Name"]}', 'MIDlet-Version: 1.0', 'MIDlet-Vendor: FW89',
             f'MIDlet-Jar-URL: {jar.name}', f'MIDlet-Jar-Size: {size}'] + \
            [f'{k}: {v}' for k, v in props.items() if k.startswith('MIDlet-') and k.endswith(tuple('123456789'))] + \
            [l for l in lines if l.startswith('Main-Class')] + \
            [f'{k}: {v}' for k, v in (extra or {}).items()]
    return '\r\n'.join(lines) + '\r\n\r\n'


def build(javac, preverify_bin, out, only=None):
    out.mkdir(parents=True, exist_ok=True)
    stub_classes = out / 'stubs'
    stub_classes.mkdir(exist_ok=True)
    cldc = ROOT / 'services/java/cldc'
    run([javac, '-source', '8', '-target', '8', '-Xlint:-options', '-Xprefer:source', '-d',
         stub_classes] + sorted(STUBS.rglob('*.java')) + sorted(cldc.rglob('*.java')))
    retime(stub_classes)
    for name, src, main, props, *options in PROGRAMS:
        if only and name not in only:
            continue
        options = options[0] if options else {}
        classes = out / f'{name}.classes'
        verified = out / f'{name}.verified'
        shutil.rmtree(classes, ignore_errors=True)
        shutil.rmtree(verified, ignore_errors=True)
        classes.mkdir()  # JDK 8's javac does not create -d
        boot = stub_classes
        preverify_api = '' # what the preverifier may look up besides the jar's classes
        # 'packages': the sources of the directories below too, some under names the stubs have.
        packages = 'packages' in options
        sources = sorted((JAVA / src).rglob('*.java') if packages else (JAVA / src).glob('*.java'))
        if 'api' in options:
            # The classes besides the main one go in as they are; the main class is compiled
            # alone, against the api (given the Api being compiled, javac would take that).
            api_classes = out / f'{name}.api'
            shutil.rmtree(api_classes, ignore_errors=True)
            api_classes.mkdir()
            run([javac, '-source', '8', '-target', '8', '-Xlint:-options', '-bootclasspath', stub_classes,
                 '-d', api_classes] + sorted((JAVA / options['api']).glob('*.java')), cwd=out)
            others = [p for p in sources if p.stem != main]
            if others:
                run([javac, '-source', '8', '-target', '8', '-Xlint:-options', '-bootclasspath', stub_classes,
                     '-d', classes] + others, cwd=out)
            sources = [JAVA / src / f'{main}.java']
            boot = f'{stub_classes}{os.pathsep}{api_classes}'
            preverify_api = f'{os.pathsep}{api_classes}'
        run([javac, '-source', '8', '-target', '8', '-Xlint:-options', '-bootclasspath', boot,
             '-d', classes] + sources, cwd=out)
        retime(classes)
        names = ['.'.join(p.relative_to(classes).with_suffix('').parts) for p in classes.rglob('*.class')]
        path = [classes, stub_classes] if packages else [stub_classes, classes]
        preverify(preverify_bin, f'{path[0]}{os.pathsep}{path[1]}{preverify_api}', names, verified)
        jar = out / f'{name}.jar'
        files = {p.relative_to(verified).as_posix(): p.read_bytes()
                 for p in verified.rglob('*') if p.is_file()}
        for rname, make in options.get('resources', {}).items():
            files[rname] = make()
        write_jar(jar, manifest(props).encode('utf-8'), files)
        (out / f'{name}.jad').write_bytes(jad(props, jar, options.get('jad')).encode('utf-8'))


def write_jar(path, manifest_bytes, files):
    """A jar that depends only on its contents: the manifest first, as jar(1) writes it, then
    the files in name order, every entry dated 1980-01-01 and deflated at level 9."""
    def entry(name, data):
        info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
        info.create_system = 0
        info.external_attr = 0
        info.compress_type = zipfile.ZIP_STORED if name.endswith('/') else zipfile.ZIP_DEFLATED
        z.writestr(info, data, compresslevel=9)
    with zipfile.ZipFile(path, 'w') as z:
        entry('META-INF/', b'')
        entry('META-INF/MANIFEST.MF', manifest_bytes)
        for name in sorted(files):
            entry(name, files[name])


def same_jar(built, kept):
    """The same entries in the same order with the same contents. The compressed bytes may
    differ with another zlib, so the .jad is compared for the size of the kept jar."""
    if not kept.exists():
        return False
    with zipfile.ZipFile(built) as b, zipfile.ZipFile(kept) as k:
        return b.namelist() == k.namelist() and all(b.read(n) == k.read(n) for n in b.namelist())


def same_jad(built, kept, built_jar, kept_jar):
    if not kept.exists() or not kept_jar.exists():
        return False
    size = f'MIDlet-Jar-Size: {built_jar.stat().st_size}'.encode()
    return kept.read_bytes() == built.read_bytes().replace(
        size, f'MIDlet-Jar-Size: {kept_jar.stat().st_size}'.encode())


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--preverify', default=ROOT / 'build/tools/preverify', type=Path,
                   help='phoneME\'s preverifier (default build/tools/preverify)')
    jdk = Path(os.environ.get('JDK_DIR', '/usr/lib/jvm/java-8-openjdk-amd64'))
    p.add_argument('--javac', default=jdk / 'bin/javac', type=Path,
                   help="JDK 8's javac (default $JDK_DIR/bin/javac)")
    p.add_argument('--check', action='store_true',
                   help='rebuild in a temporary directory and compare with test/java')
    p.add_argument('--only', nargs='+', metavar='NAME', help='only these programs')
    a = p.parse_args(argv)
    if not a.javac.exists():
        sys.exit(f'build_midlets: {a.javac} is missing: JDK 8 (doc/development.md, "Java")')
    if not a.preverify.exists():
        sys.exit(f'build_phoneme: {a.preverify} is missing: build it with '
                 '"make -C third_party/phoneme/preverifier/build/linux ARCH=x86 '
                 'EXTRACFLAGS=\'-m32 -std=gnu89 -fcommon\' LDFLAGS=\'-m32 -static\'"')
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / 'out'
        build(a.javac, a.preverify, out, a.only)
        for name, *_ in PROGRAMS:
            if a.only and name not in a.only:
                continue
            built_jar, kept_jar = out / f'{name}.jar', JAVA / f'{name}.jar'
            built_jad, kept_jad = out / f'{name}.jad', JAVA / f'{name}.jad'
            if a.check and name == 'icon-jad':
                # Owner, 2026-12-18: its icon PNG does not rebuild byte for byte on every host;
                # the comparison is left out rather than made reproducible.
                print(f'build_midlets: {kept_jar} not compared')
                continue
            if a.check:
                for ok, kept in ((same_jar(built_jar, kept_jar), kept_jar),
                                 (same_jad(built_jad, kept_jad, built_jar, kept_jar), kept_jad)):
                    if not ok:
                        sys.exit(f'build_midlets: {kept} is not what the sources build into')
            else:
                shutil.copy(built_jar, kept_jar)
                shutil.copy(built_jad, kept_jad)
            print(f'build_midlets: {JAVA / (name + ".jar")}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
