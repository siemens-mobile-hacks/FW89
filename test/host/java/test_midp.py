#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89's MIDP 2.0 classes on the host's JDK (test/host/java/MidpTest.java, doc/java.md).

  test_midp.py            # with JDK 8 (JDK_DIR, or java-8-openjdk-amd64); skips without one

The test compiles services/java/midp/src with test/host/java (the natives written for the JDK
in place of the phone's) at -source 1.4 against the JDK's classes into a temporary directory,
packs the classes and fonts with build_midp.write_jar, writes a small PNG for the decoder and
runs MidpTest with test/java/hello.jar on the class path: the fonts, the graphics, the PNG
decoder, the transforms, the game layers, the record stores, the manifest and jar readers and
the key map, then a whole MIDlet through the application manager (fw89.midp.Midp) with its
keys and its exit posted from the test. The MIDlet's first screen is compared with
golden/hello.sha256 (a PPM of 240x320, written to build/host/hello.ppm for looking at;
golden/hello.png is the same picture).
"""
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / 'services/java/midp/src'
HOST = ROOT / 'test/host/java'
JAR = ROOT / 'test/java/hello.jar'
GOLDEN = Path(__file__).parent / 'golden'
sys.path.insert(0, str(ROOT / 'tools/java'))
import build_midp  # noqa: E402

W, H = 240, 320


def jdk8():
    jdk = Path(os.environ.get('JDK_DIR', '/usr/lib/jvm/java-8-openjdk-amd64'))
    return jdk if (jdk / 'jre/lib/rt.jar').exists() else None


def png():
    """8x8 RGBA: the top half red, the bottom blue, (7, 0) transparent, (3, 4) green."""
    rows = bytearray()
    for y in range(8):
        rows.append(0)
        for x in range(8):
            if (x, y) == (3, 4):
                rows += bytes([0, 255, 0, 255])
            elif (x, y) == (7, 0):
                rows += bytes([0, 0, 0, 0])
            elif y < 4:
                rows += bytes([255, 0, 0, 255])
            else:
                rows += bytes([0, 0, 255, 255])
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))
    ihdr = struct.pack('>IIBBBBB', 8, 8, 8, 6, 0, 0, 0)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) + chunk(b'IDAT', zlib.compress(bytes(rows))) + \
        chunk(b'IEND', b'')


def compile(jdk, out):
    classes = out / 'classes'
    classes.mkdir()
    sources = build_midp.sources(True)
    subprocess.run([str(jdk / 'bin/javac'), '-source', '1.4', '-target', '1.4', '-Xlint:-options',
                    '-encoding', 'UTF-8', '-bootclasspath', str(jdk / 'jre/lib/rt.jar'), '-d',
                    str(classes)] + [str(s) for s in sources], check=True)
    for px in build_midp.FONT_FILES:
        res = classes / build_midp.FONT_NAME.format(px).lstrip('/')
        res.parent.mkdir(parents=True, exist_ok=True)
        res.write_bytes(build_midp.font_resource(px))
    jar = out / build_midp.JAR
    build_midp.write_jar(classes, jar)
    with zipfile.ZipFile(jar) as z:
        for entry in z.infolist():
            if entry.compress_type != zipfile.ZIP_DEFLATED:
                raise AssertionError(f'{entry.filename} is not compressed')
    return jar


def main():
    jdk = jdk8()
    if jdk is None:
        print('test_midp: no JDK 8 (JDK_DIR): skipped')
        return 77
    if not JAR.exists():
        print(f'test_midp: {JAR} is missing: tools/java/build_midlets.py builds it')
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        classes = compile(jdk, tmp)
        image = tmp / 'test.png'
        image.write_bytes(png())
        ppm = ROOT / 'build/host/hello.ppm'
        ppm.parent.mkdir(parents=True, exist_ok=True)
        # The RMS fault tests sync every write (RandomAccessFile rws), including under parallel builds.
        r = subprocess.run([str(jdk / 'bin/java'), '-cp', f'{classes}{os.pathsep}{JAR}',
                        'fw89.midp.MidpTest', str(tmp), str(JAR), str(image),
                         str(Path(__file__).parent / 'data/halves.jpg')],
                       capture_output=True, text=True, timeout=240)
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        oks = [l for l in r.stdout.splitlines() if l.startswith('ok ')]
        fails = [l for l in r.stdout.splitlines() if l.startswith('FAIL ')]
        print(f'test_midp: {len(oks)} ok, {len(fails)} failed')
        produced = tmp / 'hello.ppm'
        if produced.exists():
            shutil.copyfile(produced, ppm)
            digest = hashlib.sha256(produced.read_bytes()).hexdigest()
            golden = (GOLDEN / 'hello.sha256').read_text().split()[0] if (GOLDEN / 'hello.sha256').exists() else None
            if golden is None:
                print(f'test_midp: no golden: sha256 {digest} (hello.ppm in build/host)')
                fails.append('no golden')
            elif digest != golden:
                print(f'test_midp: hello screen differs from the golden ({digest} != {golden}); '
                      f'see {ppm}')
                fails.append('golden')
            else:
                print('test_midp: hello screen matches the golden')
        elif r.returncode == 0:
            fails.append('no screen')
        return 1 if fails or r.returncode != 0 else 0


if __name__ == '__main__':
    sys.exit(main())
