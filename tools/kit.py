#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rebuild the owner's hardware kit in one go (doc/development.md, "The hardware kit").

  tools/kit.py [--kit DIR] [--board B ...] [--quick] [--loader-only] [--allow-dirty]

The serial loader is installed in ram89/. --loader-only updates it and the launchers without
rebuilding images or running acceptance tests. RAM89=0 selects the original loader at boot.
For each board it builds, from the current tree (debug builds):
  - the RAM-boot payload: <b>/fw89-<b>-debug.bin (S68: also fw89-s68-cs2.bin);
  - the memory-card image: sdcard/<b>/fw89.img (EL71, S75), the same payload; the image it
    replaces is kept as fw89-previous.img;
  - the emulator's whole flash: emu/fw89-<b>-emu.bin (no .esn: FW89 doesn't use the ESN or IMEI).
  - a portable flasher/<board>/FW89-<board>-Flasher.zip. S66 publishes the release
    Flasher kit only and keeps its dedicated RAM loader and diagnostic files.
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
BOARDS = ('el71', 's75', 's68', 's66')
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
    name = f'FW89-{board}-Flasher.zip'
    folder = 'sgold-132x176' if board == 's66' else f'{board}-debug'
    archive = ROOT / 'build' / folder / 'flasher' / board / name
    portable = {f'flasher/{board}/{name}': archive}
    if board == 's66':
        log = logs / 'build-s66-flash.log'
        say('s66: build installed release and Flasher kit')
        if run(fw + ['build', '--board', folder], log, env):
            raise KitError(f's66: installed build failed, see {log}')
        return portable
    steps = [('ram', fw + ['build', '--board', board, '--ram', '--debug']),
             ('flash', fw + ['build', '--board', board, '--debug']),
             ('emu', fw +['flash', '--board', board, '--debug', '--base', str(base(env, board, emu=True)),
                           '--out', str(out / f'fw89-{board}-emu.bin')])]
    for name, cmd in steps:
        say(f'{board}: build {name}')
        if run(cmd, logs / f'build-{board}-{name}.log', env) != 0:
            raise KitError(f'{board}: build {name} failed, see {logs}/build-{board}-{name}.log')
    ram = ROOT / f'build/{board}-ram-debug/fw89-{board}.bin'
    files = {f'{board}/fw89-{board}-debug.bin': ram,
             f'emu/fw89-{board}-emu.bin': out / f'fw89-{board}-emu.bin'}
    if board == 's68':
        files['s68/fw89-s68-cs2.bin'] = ram
    if board in CARD_BOARDS:
        files[f'sdcard/{board}/fw89.img'] = ram
    return {**files, **portable}


def tests(board, kit, out, env):
    """(name, command) of every acceptance test of one board."""
    py = sys.executable
    if board == 's66':
        if not env.get('FW89_FULLFLASH_S66'):
            return []
        return [('s66-full', [py, 'test/emu/sgold_full.py', '--board', board,
                              '--no-build', '--name', 'kit-s66-full'])]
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


def build_loader(kit, out, logs, env):
    """Stage the same host and receiver the board scripts will run."""
    bsp = ROOT / 'third_party/bsp'
    if not (kit / 'bsp/host/src/boot.ts').is_file():
        raise KitError(f'{kit}: missing hardware kit BSP')
    stage = out / 'ram89'
    stage.mkdir(exist_ok=True)
    link = out / 'bsp'
    if link.is_symlink():
        link.unlink()
    link.symlink_to(kit / 'bsp', target_is_directory=True)
    steps = []
    if not (bsp / 'third_party/printf/CMakeLists.txt').exists():
        steps.append(['git', '-C', bsp, 'submodule', 'update', '--init', 'third_party/printf'])
    if not (kit / 'bsp/host/node_modules/@sie-js/serial').exists():
        steps.append(['pnpm', '--dir', kit / 'bsp', 'install', '--frozen-lockfile'])
    steps.extend([['cmake', '-S', 'hal/ramboot', '-B', stage],
                  ['cmake', '--build', stage, '--parallel']])
    for i, cmd in enumerate(steps):
        log = logs / f'ram89-{i}.log'
        if run(cmd, log, env):
            raise KitError(f'ram89 build failed, see {log}')
    shutil.copy(ROOT / 'tools/ramboot/ram89.mjs', stage)
    return stage / 'ram89.mjs'


def install_loader(kit, loader, boards):
    """Only switch the current full FW89 payloads, keeping the kit's port and speed options."""
    boards = [b for b in boards if b != 's66']
    if not boards:
        return
    scripts = {}
    for board in boards:
        path = kit / f'{board}.sh'
        lines = path.read_text().splitlines(keepends=True)
        for command in (['fw89', 'fw89-cs2'] if board == 's68' else ['fw89']):
            prefix = f'{command}) check && exec '
            matches = [i for i, line in enumerate(lines) if line.lstrip().startswith(prefix)]
            if len(matches) != 1:
                raise KitError(f'{path}: cannot identify {command} command')
            index = matches[0]
            line = lines[index].replace('exec "$boot" ', 'exec "$ramboot" ')
            if 'exec "$ramboot" ' not in line:
                raise KitError(f'{path}: unexpected {command} command')
            lines[index] = line
        text = ''.join(lines)
        anchor = 'boot="$here/bsp/boot.sh"\n'
        selector = ('ramboot="$boot"\n'
                    'if [[ ${RAM89:-1} == 1 && ( $1 == fw89 || $1 == fw89-cs2 ) ]]; then\n'
                    '    (cd "$here" && sha256sum -c --quiet ram89/SHA256SUMS) || exit 1\n'
                    '    ramboot="$here/ram89/ram89.mjs"\n'
                    'fi\n')
        if anchor + selector not in text:
            if text.count(anchor) != 1 or 'ramboot=' in text:
                raise KitError(f'{path}: unexpected boot script layout')
            text = text.replace(anchor, anchor + selector)
        scripts[path] = text
    dest = kit / 'ram89'
    dest.mkdir(exist_ok=True)
    shutil.copy(loader, dest)
    shutil.copyfile(loader.with_suffix('.bin'), dest / 'ram89.bin')
    shutil.copyfile(ROOT / 'LICENSE', dest / 'LICENSE')
    paths = ('ram89/ram89.bin', 'ram89/ram89.mjs')
    (dest / 'SHA256SUMS').write_text(''.join(
        f'{hashlib.sha256((kit / path).read_bytes()).hexdigest()}  {path}\n' for path in paths))
    for path, text in scripts.items():
        if path.read_text() != text:
            path.write_text(text)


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
        if 'node_modules' in f.parts or 'flasher' in f.relative_to(kit).parts or any(
                part.startswith('flasher-') for part in f.relative_to(kit).parts):
            continue
        if (f.parent == kit / 'emu' or f.parent == kit / 'emu/s66'):
            # The emulator ZIP uses filenames relative to its own directory.
            paths = sorted(f.parent.glob('fw89-*-emu.bin'))
            if paths:
                f.write_text(''.join(f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n'
                                     for p in paths))
            continue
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


def publish_flashers(kit, outputs):
    """Publish verified archives without copying the private buffer directory."""
    if __package__:
        from . import flasher_kit
    else:
        import flasher_kit
    folder = kit / 'flasher'
    folder.mkdir(exist_ok=True)
    bundle = folder / 'FW89-132x176-Flasher.zip'
    if {'s66', 's75', 's68'} <= outputs.keys():
        flasher_kit.bundle_132(outputs, bundle)
    elif outputs.keys() & {'s66', 's75', 's68'}:
        bundle.unlink(missing_ok=True)
    for b, archive in outputs.items():
        dest = folder / b / archive.name
        dest.parent.mkdir(exist_ok=True)
        stage = dest.with_suffix('.zip.new')
        shutil.copyfile(archive, stage)
        if stage.read_bytes() != archive.read_bytes():
            raise KitError(f'Flasher kit copy failed for {b}')
        stage.replace(dest)
        say(f'published {dest}')
    files = sorted(folder.glob('*/FW89-*-Flasher.zip'))
    if bundle.exists():
        files.append(bundle)
    (folder / 'SHA256SUMS').write_text(''.join(
        f'{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.relative_to(folder)}\n'
        for path in files))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--kit', type=Path, default=ROOT.parent / 'FW89-hw')
    ap.add_argument('--board', action='append', choices=BOARDS)
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--flasher-only', action='store_true',
                      help='refresh only release Flasher kits, without RAM, card or emulator builds')
    mode.add_argument('--loader-only', action='store_true',
                    help='update only the serial RAM loader and board launchers')
    ap.add_argument('--quick', action='store_true', help='no emulator tests: install what builds')
    ap.add_argument('--allow-dirty', action='store_true',
                    help='build a tree with uncommitted changes (BUILD.txt says so)')
    a = ap.parse_args()
    boards = a.board or list(BOARDS)
    kit = a.kit.resolve()
    if not a.flasher_only and not (kit / 'vkp/build.py').is_file():
        raise KitError(f'{kit} is not the kit (no vkp/build.py)')
    rev = commit()
    if rev.endswith('-dirty') and not a.allow_dirty:
        raise KitError('the tree has uncommitted changes: commit them, or pass --allow-dirty')
    env = load_env(kit)
    out = ROOT / 'build/kit'
    logs = out / 'logs'
    shutil.rmtree(logs, ignore_errors=True)
    logs.mkdir(parents=True)
    say(f'FW89 {rev}, boards {" ".join(boards)}, kit {kit}')

    if a.flasher_only:
        folders = {b: ('sgold-132x176' if b == 's66' else b) for b in boards}
        cmd = [sys.executable, 'tools/fw89.py', 'build']
        for target in folders.values():
            cmd.extend(['--board', target])
        log = logs / 'build-flasher.log'
        if run(cmd, log, env):
            raise KitError(f'Flasher build failed, see {log}')
        kit.mkdir(parents=True, exist_ok=True)
        publish_flashers(kit, {b: ROOT / 'build' / folder / 'flasher' / b /
                              f'FW89-{b}-Flasher.zip' for b, folder in folders.items()})
        return 0

    loader = build_loader(kit, out, logs, env) if any(b != 's66' for b in boards) else None
    if a.loader_only:
        install_loader(kit, loader, boards)
        say('installed ram89 only, images unchanged')
        return 0
    if loader:
        env['FW89_RAM_LOADER'] = str(loader)
    for b in boards:
        if b == 's66':
            continue
        base(env, b)
        base(env, b, emu=True)
    files = {}
    for b in boards:
        (out / b).mkdir(exist_ok=True)
        files[b] = build(b, out / b, logs, env)
    if a.quick:
        passed = {b: None for b in boards}
    else:
        all_tests = [t for b in boards for t in tests(b, kit, out, env)]
        result = run_tests(all_tests, logs, env) if all_tests else {}
        passed = {}
        for board in boards:
            checks = [ok for n, ok in result.items() if n.startswith(board + '-')]
            passed[board] = all(checks) if checks else None

    installed = [b for b in boards if passed[b] is not False]
    if installed:
        install_loader(kit, loader, installed)
    for b in installed:
        install(kit, {k: v for k, v in files[b].items() if not k.startswith('flasher/')})
    if installed:
        publish_flashers(kit, {b: files[b][f'flasher/{b}/FW89-{b}-Flasher.zip'] for b in installed})
    sums(kit)
    now = datetime.datetime.now().strftime('%Y-%m-%d %H:%M')
    status = {None: 'built, no emulator tests', True: 'emulator tests PASS', False: 'emulator tests FAIL: not installed'}
    report = [f'FW89 {rev}, built {now} by tools/kit.py (debug builds, S66 Flasher release).', '']
    for b in boards:
        report.append(f'{b}: FW89 {rev if b in installed else "unchanged"}, {status[passed[b]]}')
        if b in installed:
            report += [f'  {p}' for p in files[b]]
    old = (kit / 'BUILD.txt').read_text().split('\n\n', 1)[1] if (kit / 'BUILD.txt').exists() else ''
    keep = [line for line in old.splitlines() if line.split(':')[0] not in boards and not line.startswith('  ')]
    (kit / 'BUILD.txt').write_text('\n'.join(report + [line for line in keep if line]) + '\n')
    readme = kit / 'emu/README.txt'
    if readme.exists() and any(b != 's66' for b in installed):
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
