#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""M3G's Java and C together on the host's JDK (doc/java.md "M3G").

  test_m3g_java.py [OUT]    # with JDK 8 (JDK_DIR); skips without one

Compiles FW89's class library as test_midp.py does, builds services/java/src/m3g.c with
m3g_jni.c into a JNI library and runs test/java/m3g.jar through the application manager
(M3gHost). Prints the MIDlet's "M3G:" lines; passes when every check is ok and its frame hashes
are the emulator's (test/emu/java_m3g.py HASHES): the renderer is the same C, the Java is the
same classes. Screens go to OUT (default build/host/m3g) as PPM.
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / 'test/emu'))
import test_midp  # noqa: E402
import java_m3g  # noqa: E402


def main():
    jdk = test_midp.jdk8()
    if jdk is None:
        print('test_m3g_java: no JDK 8 (JDK_DIR): skipped')
        return 77
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'build/host/m3g'
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        classes = test_midp.compile(jdk, tmp)
        lib = tmp / 'libm3g.so'
        subprocess.run(['cc', '-std=c17', '-O2', '-fwrapv', '-ffp-contract=off', '-shared',
                        '-fPIC', '-I', str(jdk / 'include'), '-I', str(jdk / 'include/linux'),
                        '-I', str(ROOT / 'services/java/src'), str(HERE / 'm3g_jni.c'),
                        str(ROOT / 'services/java/src/m3g.c'), '-lz', '-o', str(lib)], check=True)
        jar = ROOT / 'test/java/m3g.jar'
        r = subprocess.run([str(jdk / 'bin/java'), '-cp', f'{classes}{os.pathsep}{jar}',
                            'fw89.midp.M3gHost', str(lib), str(jar), str(out)],
                           capture_output=True, text=True, timeout=240)
    sys.stdout.write(r.stdout)
    sys.stderr.write(r.stderr)
    got = dict(re.findall(r'M3G: hash (\S+) ([0-9a-f]+)', r.stdout))
    checks = dict(re.findall(r'M3G: check (\S+) (\S+)', r.stdout))
    bad = [c for c in java_m3g.CHECKS if checks.get(c) != 'ok']
    bad += [f'hash {k} {got.get(k)} (want {v})' for k, v in java_m3g.HASHES.items()
            if got.get(k) != v]
    if 'M3G: done' not in r.stdout or 'M3G: failed' in r.stdout or r.returncode:
        bad.append(f'the run did not end well (exit {r.returncode})')
    print('test_m3g_java: ' + ('ok' if not bad else 'FAIL ' + ', '.join(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
