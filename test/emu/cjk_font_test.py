#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The CJK font as the cjkfont package (D131), in the emulator.

Boots build/<board>-debug/ with its default packages (cjkfont among them) and a kanji, Hangul
and arrow label on the top layer (fw89 ui-cjk show), then checks:
  font:      the store keeps the package open: "ui-cjk: font", a kanji as wide as the font has it;
  write:     with the chip's slow times (fw89 flash-times), the terminal uninstalls and installs
             documents.pkg89 again: during the job the label shows boxes ("ui-cjk: boxes", a
             kanji as wide as LVGL's placeholder), the UI keeps answering, and afterwards the
             font is back;
  missing:   the terminal uninstalls cjkfont: boxes, the arrows still the image's own, and the
             UI stays usable (the menu opens and closes, the label is drawn: cjk-missing.png);
  restore:   installing cjkfont.elf again brings the font back.
No assertion or unclaimed fault on the console. Screenshots go to build/check/cjk-font-<board>/.

  test/emu/cjk_font_test.py --board el71|s75 [--name NAME] [--no-build]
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

ROOT = Path(__file__).resolve().parents[2]
PY = sys.executable

sys.path.insert(0, str(Path(__file__).resolve().parent))
from key_log import QEMU_KEYS  # noqa: E402

ANSI = re.compile(r'\x1b\[[0-9;]*m')
GEN = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176'}
BAD = re.compile(r'assert|unclaimed|PANIC|up_assert|wdt: .*(missed|late|ran out)')
STATE = re.compile(r'ui-cjk: (\w+) 65e5=(\d+) d55c=(\d+) 2192=(\d+)')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=sorted(GEN))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    board, name = a.board, a.name or f'cjk-font-{a.board}'
    out = ROOT / 'build/check' / f'cjk-font-{board}'
    out.mkdir(parents=True, exist_ok=True)
    log_path = ROOT / 'build/run' / name / 'serial.log'
    failures = []

    def run(cmd):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT).returncode == 0

    def emu(*args):
        return run([PY, 'tools/emu/emu.py', *args])

    def mark():
        return log_path.stat().st_size if log_path.exists() else 0

    def since(start):
        return [line for line in ANSI.sub('', log_path.read_bytes()[start:].decode(
            'utf-8', 'replace')).splitlines() if line.strip()]

    def wait(regex, start, timeout=10):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for line in since(start):
                m = re.search(regex, line)
                if m:
                    return m
            time.sleep(0.2)
        return None

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} cjk: {what}', flush=True)
        if not ok:
            failures.append(what)

    def state(arg=''):
        start = mark()
        emu('serial', name, '--send', f'fw89 ui-cjk {arg}'.rstrip() + r'\n', '--timeout', '3')
        m = wait(STATE, start, 5)
        return (m[1], int(m[2]), int(m[3]), int(m[4])) if m else None

    def term(line, expect, timeout=20):
        start = mark()
        emu('serial', name, '--send', f'fw89 terminal type {line}' + r'\n', '--timeout', '3')
        return wait(expect, start, timeout)

    if not a.no_build and not run([PY, 'tools/fw89.py', 'build', '--board', board, '--debug']):
        sys.exit(f'FAIL {board}: cjk-font: the build failed')
    packages = ROOT / f'build/{GEN[board]}-debug/packages'
    data = Path(tempfile.mkdtemp(prefix='cjk-data-', dir=ROOT / 'tmp'))
    (data / 'pkg').mkdir()
    for f in ('cjkfont.elf', 'documents.pkg89'):
        shutil.copy(packages / f, data / 'pkg' / f)
    roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
    keys = {role: QEMU_KEYS[roles[role]] for role in ('center', 'soft_right')}
    flash = out / 'flash.bin'
    try:
        if not run([PY, 'tools/fw89.py', 'flash', '--board', board, '--debug', '--data-dir', data,
                    '--no-samples', '--out', flash]):
            sys.exit(f'FAIL {board}: cjk-font: the flash failed')
        emu('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial', '--rw',
            '--sim', 'none')
        try:
            check(emu('serial', name, '--expect', 'input: END released', '--timeout', '150'),
                  'boots')
            time.sleep(3)
            emu('serial', name, '--send', r'fw89 test-cfg hold=1 noanim=1\n', '--timeout', '3')
            check(bool(wait(r'ui: CJK font open', 0, 30)), 'the store opens the package')
            font = state('show')
            check(font is not None and font[0] == 'font' and font[3] > 0,
                  f'font: the package\'s glyphs ({font})')
            emu('shot', name, out / 'cjk-font.png')

            # A store write closes the package: boxes meanwhile, the font back after it.
            emu('serial', name, '--send', r'fw89 terminal mirror\n', '--timeout', '15')
            check(bool(term('uninstall documents', r'terminal\| documents uninstalled', 60)),
                  'write: documents uninstalled')
            emu('serial', name, '--send', r'fw89 flash-times 2048 1024\n', '--timeout', '3')
            start = mark()
            term('install /data/pkg/documents.pkg89', r'terminal: OK', 5)
            during = None
            end = time.monotonic() + 60
            while time.monotonic() < end and not wait(r'documents installed', start, 0.1):
                s = state()
                check(s is not None, 'write: the UI answers during the install')
                if s and s[0] == 'boxes':
                    during = during or s
                    emu('shot', name, out / 'cjk-during-install.png')
                if s is None:
                    break
                time.sleep(0.5)
            check(during is not None and font is not None and during[1] != font[1] and
                  during[3] == font[3], f'write: boxes during the install ({during})')
            check(bool(wait(r'documents installed', start, 120)), 'write: the install ends')
            check(bool(wait(r'ui: CJK font open', start, 10)), 'write: the package opens again')
            after = state()
            check(after == font, f'write: the font is back ({after})')
            emu('serial', name, '--send', r'fw89 flash-times 0 0\n', '--timeout', '3')

            # Not installed: boxes, and the UI usable.
            check(bool(term('uninstall cjkfont', r'terminal\| cjkfont uninstalled', 60)),
                  'missing: cjkfont uninstalled')
            missing = state()
            check(missing is not None and missing[0] == 'boxes' and font is not None and
                  missing[1] != font[1] and missing[3] == font[3],
                  f'missing: boxes, the arrow the image\'s ({missing})')
            for role in ('soft_right', 'center', 'soft_right', 'soft_right'):
                emu('key', name, keys[role])
                time.sleep(0.8)
            start = mark()
            emu('serial', name, '--send', r'fw89 ui-state\n', '--timeout', '3')
            check(bool(wait(r'ui-state: \S+', start, 5)), 'missing: the UI answers keys')
            emu('shot', name, out / 'cjk-missing.png')

            emu('serial', name, '--send', r'fw89 terminal mirror\n', '--timeout', '15')
            check(bool(term('install /data/pkg/cjkfont.elf', r'terminal\| cjkfont installed',
                            120)), 'restore: cjkfont installed')
            restored = state('hide')
            check(restored == font, f'restore: the font is back ({restored})')
            bad = [line for line in since(0) if BAD.search(line)]
            check(not bad, 'no assertion or unclaimed fault' + (f' ({bad[0]})' if bad else ''))
        finally:
            emu('stop', name)
            if log_path.exists():
                shutil.copyfile(log_path, out / 'serial.log')
    finally:
        shutil.rmtree(data, ignore_errors=True)
    for f in failures:
        print(f'FAIL {board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {board}: cjk-font')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
