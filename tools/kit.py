#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rebuild the owner's hardware kit in one go (doc/development.md, "The hardware kit").

  tools/kit.py [--kit DIR] [--board B ...] [--quick] [--allow-dirty]

For each board it builds, from the current tree (debug builds):
  - the RAM-boot payload: <b>/fw89-<b>-debug.bin (S68: also fw89-s68-cs2.bin), and on the EL71
    the music payload with the samples, el71/fw89-el71-music.bin;
  - the memory-card image: sdcard/<b>/fw89.img (EL71, S75), the same payload; the image it
    replaces is kept as fw89-previous.img;
  - the emulator's whole flash: emu/fw89-<b>-emu.bin (with the base's .esn next to it).
Then, unless --quick, it runs the emulator acceptance tests in parallel (RAM boot on every board,
card boot on the EL71 and S75; a failure is retried once alone) and installs only the boards whose
tests all passed. It recomputes every SHA256SUMS in the kit and writes BUILD.txt.

The stock fullflashes are the owner's and are never in FW89: they come from the environment, or
from DIR/kit.env (KEY=VALUE lines, read when present):
  FW89_FULLFLASH_<B>      the base for the RAM-boot and card-boot tests (the owner's firmware)
  FW89_EMU_FULLFLASH_<B>  the base of the emulator image (default: FW89_FULLFLASH_<B>)
"""
import argparse
import concurrent.futures
import datetime
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOARDS = ('el71', 's75', 's68')
CARD_BOARDS = ('el71', 's75')
CARD_VKP = {'el71': 'EL71v45-fw89-sdboot.vkp', 's75': 'S75v47-fw89-sdboot.vkp'}
TEST_TIMEOUT = 1200


class KitError(Exception):
    pass


def say(msg):
    print(f'kit: {msg}', flush=True)


def run(cmd, log, env, timeout=None):
    with open(log, 'w') as f:
        try:
            return subprocess.run(cmd, cwd=ROOT, env=env, stdout=f, stderr=subprocess.STDOUT,
                                  timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            f.write(f'\nkit: timed out after {timeout} s\n')
            return 124


def load_env(kit):
    env = dict(os.environ)
    path = kit / 'kit.env'
    if path.exists():
        for line in path.read_text().splitlines():
            line = line.strip()
            if line and not line.startswith('#') and '=' in line:
                k, v = line.split('=', 1)
                env.setdefault(k.strip(), v.strip().strip('"'))
    venv = ROOT / '.venv/bin'
    if venv.is_dir():
        env['PATH'] = f'{venv}:{env["PATH"]}'
    return env


def base(env, board, emu=False):
    keys = ([f'FW89_EMU_FULLFLASH_{board.upper()}'] if emu else []) + [f'FW89_FULLFLASH_{board.upper()}']
    for k in keys:
        if env.get(k):
            p = Path(env[k])
            if not p.is_file():
                raise KitError(f'{k}={p}: no such file')
            return p
    raise KitError(f'set FW89_FULLFLASH_{board.upper()} (environment or kit.env)')


def commit():
    rev = subprocess.run(['git', 'describe', '--always', '--dirty', '--abbrev=7'], cwd=ROOT,
                         check=True, capture_output=True, text=True).stdout.strip()
    return rev


def build(board, out, logs, env):
    """Every image of one board into OUT/<board>/; returns {kit path: built file}."""
    py = sys.executable
    fw = [py, 'tools/fw89.py']
    steps = [('ram', fw + ['build', '--board', board, '--ram', '--debug']),
             ('emu', fw + ['flash', '--board', board, '--debug', '--base', str(base(env, board, emu=True)),
                           '--out', str(out / f'fw89-{board}-emu.bin')])]
    if board == 'el71':
        steps.insert(1, ('music', fw + ['build', '--board', board, '--ram', '--samples', '--debug']))
    for name, cmd in steps:
        say(f'{board}: build {name}')
        if run(cmd, logs / f'build-{board}-{name}.log', env) != 0:
            raise KitError(f'{board}: build {name} failed, see {logs}/build-{board}-{name}.log')
    ram = ROOT / f'build/{board}-ram-debug/fw89-{board}.bin'
    files = {f'{board}/fw89-{board}-debug.bin': ram,
             f'emu/fw89-{board}-emu.bin': out / f'fw89-{board}-emu.bin'}
    esn = base(env, board, emu=True).with_name(base(env, board, emu=True).name + '.esn')
    if esn.is_file():
        files[f'emu/fw89-{board}-emu.bin.esn'] = esn
    if board == 's68':
        files['s68/fw89-s68-cs2.bin'] = ram
    if board == 'el71':
        files['el71/fw89-el71-music.bin'] = ROOT / 'build/el71-ram-samples-debug/fw89-el71.bin'
    if board in CARD_BOARDS:
        files[f'sdcard/{board}/fw89.img'] = ram
    return files


def tests(board, kit, out, env):
    """(name, command) of every acceptance test of one board."""
    py = sys.executable
    t = [(f'{board}-ram', [py, 'test/emu/ramboot_test.py', '--board', board, '--payload', 'fw89',
                           '--no-build', '--name', f'kit-{board}-ram'])]
    if board in CARD_BOARDS:
        flash = out / f'{board}-card-base.bin'
        if not flash.exists():
            vkp = kit / 'sdcard' / board / CARD_VKP[board]
            r = subprocess.run([py, str(kit / 'vkp/build.py'), 'apply', str(vkp), str(base(env, board)),
                                str(flash)], capture_output=True, text=True)
            if r.returncode != 0:
                raise KitError(f'{board}: applying {vkp.name} failed: {r.stdout}{r.stderr}')
        t.append((f'{board}-card', [py, 'test/emu/sdboot_test.py', '--board', board, '--flash', str(flash),
                                    '--payload', str(ROOT / f'build/{board}-ram-debug/fw89-{board}.bin'),
                                    '--name', f'kit-{board}-card']))
    return t


def stop(name, env):
    subprocess.run([sys.executable, 'tools/emu/emu.py', 'stop', name], cwd=ROOT, env=env,
                   capture_output=True)


def run_tests(all_tests, logs, env):
    """Every test in parallel, then each failure once more alone; returns {name: passed}."""
    def one(item, attempt):
        name, cmd = item
        r = run(cmd, logs / f'test-{name}-{attempt}.log', env, TEST_TIMEOUT)
        stop(f'kit-{name}', env)
        return name, r == 0

    say(f'testing {", ".join(n for n, _ in all_tests)} in parallel')
    with concurrent.futures.ThreadPoolExecutor(len(all_tests)) as pool:
        result = dict(pool.map(lambda t: one(t, 1), all_tests))
    for item in all_tests:
        if not result[item[0]]:
            say(f'{item[0]}: FAIL, retrying alone')
            result[item[0]] = one(item, 2)[1]
    for name, ok in result.items():
        say(f'{name}: {"PASS" if ok else "FAIL"} (logs {logs}/test-{name}-*.log)')
    return result


def install(kit, files):
    for dest, src in files.items():
        d = kit / dest
        d.parent.mkdir(parents=True, exist_ok=True)
        if dest.startswith('sdcard/') and d.name == 'fw89.img' and d.exists() \
                and d.read_bytes() != src.read_bytes():
            shutil.copyfile(d, d.with_name('fw89-previous.img'))
        shutil.copyfile(src, d)


def sums(kit):
    """Recompute each SHA256SUMS (paths relative to the kit), adding a card's fw89-previous.img."""
    for f in sorted(kit.rglob('SHA256SUMS')):
        if 'node_modules' in f.parts:
            continue
        paths = [line.split('  ', 1)[1] for line in f.read_text().splitlines() if '  ' in line]
        prev = f.parent / 'fw89-previous.img'
        if f.parent.parent.name == 'sdcard' and prev.exists():
            p = str(prev.relative_to(kit))
            if p not in paths:
                paths.append(p)
        lines = [f'{hashlib.sha256((kit / p).read_bytes()).hexdigest()}  {p}'
                 for p in paths if (kit / p).is_file()]
        f.write_text('\n'.join(lines) + '\n')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--kit', type=Path, default=ROOT.parent / 'FW89-hw')
    ap.add_argument('--board', action='append', choices=BOARDS)
    ap.add_argument('--quick', action='store_true', help='no emulator tests: install what builds')
    ap.add_argument('--allow-dirty', action='store_true',
                    help='build a tree with uncommitted changes (BUILD.txt says so)')
    a = ap.parse_args()
    boards = a.board or list(BOARDS)
    kit = a.kit.resolve()
    if not (kit / 'vkp/build.py').is_file():
        raise KitError(f'{kit} is not the kit (no vkp/build.py)')
    rev = commit()
    if rev.endswith('-dirty') and not a.allow_dirty:
        raise KitError('the tree has uncommitted changes: commit them, or pass --allow-dirty')
    env = load_env(kit)
    for b in boards:
        base(env, b)
        base(env, b, emu=True)
    out = ROOT / 'build/kit'
    logs = out / 'logs'
    shutil.rmtree(logs, ignore_errors=True)
    logs.mkdir(parents=True)
    say(f'FW89 {rev}, boards {" ".join(boards)}, kit {kit}')

    files = {}
    for b in boards:
        (out / b).mkdir(exist_ok=True)
        files[b] = build(b, out / b, logs, env)
    if a.quick:
        passed = {b: None for b in boards}
    else:
        all_tests = [t for b in boards for t in tests(b, kit, out, env)]
        result = run_tests(all_tests, logs, env)
        passed = {b: all(ok for n, ok in result.items() if n.startswith(b + '-')) for b in boards}

    installed = [b for b in boards if passed[b] is not False]
    for b in installed:
        install(kit, files[b])
    sums(kit)
    now = datetime.datetime.now().strftime('%Y-%m-%d %H:%M')
    status = {None: 'built, NOT tested (--quick)', True: 'emulator tests PASS', False: 'emulator tests FAIL: not installed'}
    report = [f'FW89 {rev}, built {now} by tools/kit.py (debug builds).', '']
    for b in boards:
        report.append(f'{b}: FW89 {rev if b in installed else "unchanged"}, {status[passed[b]]}')
        if b in installed:
            report += [f'  {p}' for p in files[b]]
    old = (kit / 'BUILD.txt').read_text().split('\n\n', 1)[1] if (kit / 'BUILD.txt').exists() else ''
    keep = [line for line in old.splitlines() if line.split(':')[0] not in boards and not line.startswith('  ')]
    (kit / 'BUILD.txt').write_text('\n'.join(report + [line for line in keep if line]) + '\n')
    readme = kit / 'emu/README.txt'
    if readme.exists() and installed:
        text = readme.read_text().split('\n', 1)
        text[0] = f'FW89 in the emulator (pmb887x-emu), built {now[:10]} from FW89 {rev}, debug builds.'
        readme.write_text('\n'.join(text))
    say('\n'.join(report))
    return 0 if all(passed[b] is not False for b in boards) else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except KitError as e:
        print(f'kit: {e}', file=sys.stderr)
        sys.exit(2)
