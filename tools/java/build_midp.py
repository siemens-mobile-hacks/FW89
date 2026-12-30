#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Builds FW89's MIDP 2.0 classes into midp20.jar (doc/java.md).

  build_midp.py [--out DIR] [--jdk DIR] [--preverify BIN] [--cldc ZIP] [--check]

services/java/midp/src is FW89's own MIDP 2.0 on CLDC 1.1, written in Java (the lcdui, the
game package, rms, the midlet package, the io and media interfaces, and fw89.midp: the
application manager, the bitmap fonts, the PNG decoder, the jar reader). Its natives live in
services/java/src/midp.c. The classes are found by the VM through JAVA_MIDP_JAR, the first
entry of a MIDlet's classpath; the launcher is fw89.midp.Midp.

How: JDK 8's javac compiles them at -source 1.4 (no StringBuilder, no autoboxing at run time)
against the ROMized CLDC classes of the phoneME build (classes.zip, the VM's own API); the
class files get format 45.3, the one CLDC's verifier and the preverifier take; phoneME's
preverifier (build/tools/preverify, from tools/java/build_phoneme.py) adds the stack maps.
The bitmap fonts come from FW89's Ark Pixel BDFs (assets/fonts/pixel, OFL) through
tools/fonts/bdf.py, as the FNV2 resources BitmapFont reads: Latin, Latin-1 and Cyrillic.


--host-classes DIR compiles the same sources for the host's JDK (with the natives of
test/host/java in place of the phone's) for the host tests; --check rebuilds into a
temporary directory and fails when the jar would differ.
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / 'services/java/midp/src'
FONTS = ROOT / 'assets/fonts/pixel'
FONT_FILES = {10: 'ark-pixel-10.bdf', 12: 'ark-pixel-12.bdf', 16: 'ark-pixel-16.bdf'}
# The code points of the fonts: printable ASCII, Latin-1 and Cyrillic, in one table from the
# first to the last (glyphs the BDF lacks stay empty).
FIRST, LAST = 0x20, 0x45f
JAR = 'midp20.jar'
FIXED_DATE = (2000, 1, 1, 0, 0, 0)
FONT_NAME = '/fw89/midp/font{}.bin'

sys.path.insert(0, str(ROOT / 'tools/fonts'))
import bdf  # noqa: E402


ROM_ONLY = ('javax/microedition/io', 'javax/microedition/pki', 'com/sun/cldc/io')


def run(cmd, cwd=None, **kw):
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, **kw)
    if r.returncode != 0:
        # The command names every source file: the first words tell which step it was.
        brief = ' '.join(str(c) for c in cmd[:8])
        sys.exit(f'build_midp: failed (exit {r.returncode}): {brief} ...')


def font_resource(px):
    """The FNV2 resource of a pixel size: header, a table of 8 bytes per code point
    (advance, width, height, x offset, y offset of the bitmap's bottom above the baseline,
    a spare byte, the pool offset) and the pool of 1-bit rows, MSB left."""
    font = bdf.read_bdf(FONTS / FONT_FILES[px])
    # The metrics of the ink, not the BDF's line box (which is a CJK font's): the ascent is
    # the tallest glyph of the ranges (Cyrillic's letters with diacritics), the descent the
    # Latin descenders, the height their sum.
    glyphs = [font.glyphs[c] for c in range(FIRST, LAST + 1) if c in font.glyphs]
    ascent = max(g.y + g.h for g in glyphs)
    descent = max([-g.y for g in glyphs] + [0])
    font.ascent = ascent
    table = bytearray()
    pool = bytearray()
    for cp in range(FIRST, LAST + 1):
        g = font.glyphs.get(cp)
        if g is None or not g.rows or g.w == 0 or g.h == 0:
            table += bytes([g.adv if g else 0, 0, 0, 0, 0, 0]) + b'\0\0'
            continue
        row_bytes = (g.w + 7) >> 3
        if len(pool) + g.h * row_bytes > 0xffff:
            sys.exit(f'build_midp: the {px}px font\'s pool is too large')
        for row in g.rows:
            line = bytearray(row_bytes)
            for col, bit in enumerate(row):
                if bit:
                    line[col >> 3] |= 0x80 >> (col & 7)
            pool += line
        table += bytes([g.adv, g.w, g.h, g.x & 255, g.y & 255, 0, len(pool) >> 8, len(pool) & 255])
        # The offset written is where the glyph starts: subtract its own size.
        size = g.h * row_bytes
        struct.pack_into('>H', table, len(table) - 2, len(pool) - size)
    height = ascent + descent
    header = struct.pack('>4sIIIII', b'FNV2', height, font.ascent, FIRST, LAST - FIRST + 1, len(pool))
    return header + table + pool


def parse_class(data):
    """A class file's constant pool and its methods: (classes named in the pool with their
    referenced members, {method name+descriptor}, super class name)."""
    pos = 8
    count = struct.unpack_from('>H', data, pos)[0]
    pos += 2
    pool = [None] * count
    i = 1
    while i < count:
        tag = data[pos]
        if tag == 1:
            n = struct.unpack_from('>H', data, pos + 1)[0]
            pool[i] = (tag, data[pos + 3:pos + 3 + n].decode('utf-8', 'replace'))
            pos += 3 + n
        elif tag in (3, 4):
            pool[i] = (tag,)
            pos += 5
        elif tag in (5, 6):
            pos += 9
            i += 1
        elif tag in (7, 8, 16, 19, 20):
            pool[i] = (tag, struct.unpack_from('>H', data, pos + 1)[0])
            pos += 3
        elif tag in (9, 10, 11, 12, 17, 18):
            pool[i] = (tag,) + struct.unpack_from('>HH', data, pos + 1)
            pos += 5
        elif tag == 15:
            pool[i] = (tag,)
            pos += 4
        else:
            raise ValueError(f'constant tag {tag}')
        i += 1
    flags, this, sup = struct.unpack_from('>HHH', data, pos)
    pos += 6
    this = pool[pool[this][1]][1]
    sup = pool[pool[sup][1]][1] if sup else None
    refs = {}
    for entry in pool:
        if entry and entry[0] in (9, 10, 11):  # Fieldref, Methodref, InterfaceMethodref
            owner = pool[pool[entry[1]][1]][1]
            nt = pool[entry[2]]
            refs.setdefault(owner, set()).add((pool[nt[1]][1], pool[nt[2]][1]))
    n = struct.unpack_from('>H', data, pos)[0]  # interfaces
    pos += 2 + 2 * n
    members = set()
    for kind in ('fields', 'methods'):
        n = struct.unpack_from('>H', data, pos)[0]
        pos += 2
        for _ in range(n):
            access, name, desc, attrs = struct.unpack_from('>HHHH', data, pos)
            members.add((pool[name][1], pool[desc][1]))
            pos += 8
            for _ in range(attrs):
                alen = struct.unpack_from('>I', data, pos + 2)[0]
                pos += 6 + alen
    return this, sup, refs, members


def check_api(classes, cldc):
    """Every CLDC member the classes reference must be in the ROMized classes: a method the
    JDK has and CLDC lacks would fail on the phone at its first call only."""
    api = {}
    supers = {}
    with zipfile.ZipFile(cldc) as z:
        for name in z.namelist():
            if name.endswith('.class'):
                this, sup, _, members = parse_class(z.read(name))
                api[this] = members
                supers[this] = sup
    missing = []
    for path in classes.rglob('*.class'):
        this, _, refs, _ = parse_class(path.read_bytes())
        if path.parent.relative_to(classes).as_posix() in ROM_ONLY and this not in api:
            missing.append(f'{this} is excluded from {JAR} but absent from the VM ROM')
        for owner, members in refs.items():
            if owner not in api:
                continue  # a MIDP class of ours
            chain = []
            c = owner
            while c in api:
                chain.append(c)
                c = supers.get(c)
            for m in members:
                if not any(m in api[c] for c in chain):
                    missing.append(f'{path.name}: {owner}.{m[0]}{m[1]}')
    if missing:
        sys.exit('build_midp: not in CLDC:\n  ' + '\n  '.join(sorted(set(missing))))


def retime(classes):
    """Class file format 45.3 (Java 1.1, CLDC's) instead of javac's."""
    for path in classes.rglob('*.class'):
        data = bytearray(path.read_bytes())
        if data[:4] != b'\xca\xfe\xba\xbe':
            sys.exit(f'build_midp: {path} is not a class file')
        struct.pack_into('>HH', data, 4, 3, 45)
        path.write_bytes(data)


def sources(host):
    found = sorted(SRC.rglob('*.java'))
    if host:
        native = SRC / 'fw89/midp/Native.java'
        found.remove(native)
        found += sorted((ROOT / 'test/host/java').rglob('*.java'))
    return found


def write_jar(classes, jar, exclude=()):
    """Compress each entry independently for phoneME. Fix dates and order for --check."""
    with zipfile.ZipFile(jar, 'w') as z:
        for p in sorted(classes.rglob('*')):
            if p.is_file() and p.parent.relative_to(classes).as_posix() not in exclude:
                z.writestr(zipfile.ZipInfo(p.relative_to(classes).as_posix(), FIXED_DATE),
                           p.read_bytes(), compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)


def build(a, out):
    out.mkdir(parents=True, exist_ok=True)
    classes = out / 'classes'
    verified = out / 'verified'
    shutil.rmtree(classes, ignore_errors=True)
    shutil.rmtree(verified, ignore_errors=True)
    classes.mkdir(parents=True)
    javac = a.jdk / 'bin/javac'
    # Against the JDK's own classes (javac needs a Throwable.initCause the CLDC set lacks);
    # check_api() then verifies every CLDC member the classes reference against classes.zip.
    run([javac, '-source', '1.4', '-target', '1.4', '-Xlint:-options', '-encoding', 'UTF-8',
         '-bootclasspath', a.jdk / 'jre/lib/rt.jar', '-d', classes] + sources(False), cwd=out)
    for px in FONT_FILES:
        res = classes / FONT_NAME.format(px).lstrip('/')
        res.parent.mkdir(parents=True, exist_ok=True)
        res.write_bytes(font_resource(px))
    check_api(classes, a.cldc)
    retime(classes)
    names = ['.'.join(p.relative_to(classes).with_suffix('').parts) for p in classes.rglob('*.class')]
    verified.mkdir(parents=True)
    run([a.preverify, '-classpath', f'{a.cldc}{os.pathsep}{classes}', '-d', verified] + names,
        cwd=out)
    for px in FONT_FILES:
        res = verified / FONT_NAME.format(px).lstrip('/')
        res.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(classes / FONT_NAME.format(px).lstrip('/'), res)
    jar = out / JAR
    new = out / (JAR + '.new')
    # The ROM_ONLY packages are in the VM. Only the host tests need them in the JAR.
    write_jar(verified, new, ROM_ONLY)
    # Other images' builds read the jar while this one runs (fw89.py locks only this script):
    # they must see the old jar or the new one whole, and an unchanged jar keeps its date so
    # that no image is rebuilt for it.
    if jar.exists() and jar.read_bytes() == new.read_bytes():
        new.unlink()
    else:
        os.replace(new, jar)
    size = jar.stat().st_size
    print(f'build_midp: {len(names)} classes, {size // 1024} KiB -> {jar}')
    return jar


def build_host(a, out):
    """The classes for the host's JDK: format 48, not preverified (the JDK verifies itself),
    with the host's natives (test/host/java, written for the JDK)."""
    host = out / 'host-classes'
    shutil.rmtree(host, ignore_errors=True)
    host.mkdir(parents=True)
    run([a.jdk / 'bin/javac', '-source', '1.4', '-target', '1.4', '-Xlint:-options', '-encoding',
         'UTF-8', '-bootclasspath', a.jdk / 'jre/lib/rt.jar', '-d', host] + sources(True), cwd=out)
    for px in FONT_FILES:
        res = host / FONT_NAME.format(px).lstrip('/')
        res.parent.mkdir(parents=True, exist_ok=True)
        res.write_bytes(font_resource(px))
    return host


def midp_key(a):
    h = hashlib.sha256()
    files = [Path(__file__), Path(bdf.__file__), a.preverify, a.jdk / 'bin/javac',
             a.jdk / 'lib/tools.jar', a.jdk / 'jre/lib/rt.jar']
    files.extend(FONTS / name for name in FONT_FILES.values())
    for path in files + sources(False):
        h.update(os.fsencode(path) + b'\0')
        with path.open('rb') as f:
            h.update(hashlib.file_digest(f, 'sha256').digest())
    # Each VM build gives classes.zip different timestamps, even for identical classes.
    with zipfile.ZipFile(a.cldc) as z:
        for name in sorted(z.namelist()):
            h.update(name.encode() + b'\0' + hashlib.sha256(z.read(name)).digest())
    return h.hexdigest()


def incremental_build(a):
    """Called under fw89.py's shared MIDP lock."""
    stamp = a.out / 'midp.sha256'
    jar = a.out / JAR
    key = midp_key(a)
    if stamp.is_file() and jar.is_file():
        if stamp.read_text().strip() == key + ' ' + hashlib.sha256(jar.read_bytes()).hexdigest():
            print(f'build_midp: reusing {jar}')
            return
    stamp.unlink(missing_ok=True)
    build(a, a.out)
    stamp.write_text(key + ' ' + hashlib.sha256(jar.read_bytes()).hexdigest() + '\n')


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--out', type=Path, default=ROOT / 'build/midp20',
                   help='where to put midp20.jar (default build/midp20)')
    p.add_argument('--jdk', default=os.environ.get('JDK_DIR', '/usr/lib/jvm/java-8-openjdk-amd64'),
                   type=Path, help='JDK 8 (default $JDK_DIR or java-8-openjdk-amd64)')
    p.add_argument('--preverify', type=Path, default=ROOT / 'build/tools/preverify',
                   help="phoneME's preverifier (default build/tools/preverify)")
    p.add_argument('--cldc', type=Path, help="the phoneME build's classes.zip (default: found "
                   'under build/*/phoneme/src/cldc/build/classes.zip)')
    p.add_argument('--host-classes', action='store_true',
                   help='also compile the sources for the host JDK (with test/host/java)')
    p.add_argument('--incremental', action='store_true', help='reuse a verified jar with matching inputs')
    p.add_argument('--check', action='store_true',
                   help='rebuild in a temporary directory and compare with OUT/midp20.jar')
    a = p.parse_args(argv)
    if not (a.jdk / 'jre/lib/rt.jar').exists():
        sys.exit(f'build_midp: {a.jdk} is not a JDK 8 (no jre/lib/rt.jar)')
    if not a.preverify.exists():
        sys.exit(f'build_midp: {a.preverify} is missing: build it with build_phoneme.py')
    if a.cldc is None:
        found = sorted(ROOT.glob('build/*/phoneme/src/cldc/build/classes.zip'))
        if not found:
            sys.exit('build_midp: no classes.zip under build/*/phoneme: build the VM first')
        a.cldc = found[0]
    # javac and the preverifier run with OUT as their working directory.
    a.out = a.out.resolve()
    a.cldc = a.cldc.resolve()
    a.preverify = a.preverify.resolve()
    if a.check:
        with tempfile.TemporaryDirectory() as tmp:
            jar = build(a, Path(tmp))
            same = (a.out / JAR).exists() and jar.read_bytes() == (a.out / JAR).read_bytes()
            if not same:
                sys.exit(f'build_midp: {a.out / JAR} is not what the sources build')
            print('build_midp: up to date')
            return 0
    if a.incremental:
        incremental_build(a)
    else:
        build(a, a.out)
    if a.host_classes:
        print(f'build_midp: host classes -> {build_host(a, a.out)}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
