#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rebuild the owner's hardware kit in one go (doc/development.md, "The hardware kit").

  tools/kit.py [--kit DIR] [--board B ...] [--quick] [--loader-only] [--allow-dirty]

The serial loader is installed in ram89/. --loader-only updates it and the launchers without
rebuilding images or running acceptance tests. RAM89=0 selects the original loader at boot.
Card updates require --sdcard. The outputs are:
  - RAM boot: <b>/fw89-<b>-debug.bin, a debug payload (S68: also fw89-s68-cs2.bin; S66: the
    release application payload <b>/fw89-s66-app.bin, beside its own diagnostic files); none for
    the E71 and C81, which are only flashed;
  - card boot: sdcard/<b>/fw89.img, the same payload; the image it replaces is kept as
    fw89-previous.img. Only the EL71 and S75 have the stock patch that boots it (vkp/);
  - flash, debug by default (release for S66 or with --release), unzipped, in flasher/<image>/:
    the install files for every phone of a shared image, the core (FW89-<rev>_<PHONES>_From_<addr>.bin,
    the image, written at the fw region) and the apps area, one file per contiguous run
    (FW89-<rev>_<PHONES>_Apps<n>_From_<addr>.bin, D111, written where it says, covering nothing
    else; tools/apps_image.py; one run since flash map 5), the two in one file to share
    (FW89-<rev>_<PHONES>_Full_From_0008.bin: the core at 0x80000, erased bytes up to the apps
    area, the apps area to its end; full_install()), the two files that update a phone without a
    cable (FW89-<rev>_<PHONES>.upd89, the core, and FW89-<rev>_<PHONES>_Apps.pkg89, every default
    package; phone_update()), and for the SGOLD phones one set for all of them (sgold/universal.py: the
    firmware, layout A's apps, and the Start piece, whose name has no revision as it never changes),
    its default packages and FW89-<rev>_SGOLD.upd89, the core for every SGOLD phone.
Also the emulator's whole flash, emu/fw89-<b>-emu.bin (not the S66).
Then, unless --quick, it runs the emulator acceptance tests in parallel (RAM boot on the EL71,
S75 and S68, card boot on the EL71 and S75, the S66 full image; a failure is retried once alone)
and installs only the boards whose tests all passed. It recomputes every SHA256SUMS in the kit
and writes BUILD.txt.

The stock fullflashes are the owner's and are never in FW89: they come from the environment, or
from DIR/kit.env (KEY=VALUE lines, read when present):
  FW89_FULLFLASH_<B>      the base for the RAM-boot and card-boot tests (the owner's firmware)
  FW89_EMU_FULLFLASH_<B>  the base of the emulator image (default: FW89_FULLFLASH_<B>)
"""
import argparse
import concurrent.futures
import datetime
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import apps_image  # noqa: E402
import image_files  # noqa: E402
import upd89  # noqa: E402
from sgold import audio as sgold_audio  # noqa: E402
from sgold import routes as sgold_routes  # noqa: E402
from sgold import universal as sgold_universal  # noqa: E402
from sgold import update as sgold_update  # noqa: E402
BOARDS = ('el71', 'e71', 's75', 's68', 'c81', 's66')
CARD_BOARDS = ('el71', 's75')
# E71 and C81 are flash-only. S66 has a RAM payload but uses its own launcher.
RAM89_BOARDS = ('el71', 's75', 's68')
RAM_BOARDS = (*RAM89_BOARDS, 's66')
# The flash installs: each image, its phones (the first one's base is --base, the rest --also).
FLASH_IMAGES = {'sgold2-240x320': ('e71', 'el71'), 'sgold2-132x176': ('s75', 's68', 'c81'),
                'sgold-132x176': ('s66',)}
CARD_VKP = {'el71': 'EL71v45-fw89-sdboot.vkp', 's75': 'S75v47-fw89-sdboot.vkp'}
TEST_TIMEOUT = 1200
# The combined RAM walk fills the volume three times. Its phone-time deadlines
# govern each operation. Leave headroom for slow host flash emulation.
RAM_TEST_TIMEOUT = 7200
CPUS = os.cpu_count() or 4
BUILD_JOBS = 16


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
    rev = subprocess.run(['git', 'describe', '--always', '--exclude=*', '--dirty', '--abbrev=7'], cwd=ROOT,
                         check=True, capture_output=True, text=True).stdout.strip()
    return rev


def build_debug(image, logs, env):
    say(f'{image}: build debug flash')
    log = logs / f'build-{image}-debug.log'
    if run([sys.executable, 'tools/fw89.py', 'build', '--board', image, '--debug'], log, env):
        raise KitError(f'{image}: debug build failed, see {log}')


def build_ram(board, logs, env, sdcard):
    say(f'{board}: build ram')
    log = logs / f'build-{board}-ram.log'
    target = 'sgold-132x176' if board == 's66' else board
    cmd = [sys.executable, 'tools/fw89.py', 'build', '--board', target, '--ram']
    if board != 's66':
        cmd.append('--debug')
    if run(cmd, log, env):
        raise KitError(f'{board}: build ram failed, see {log}')
    if board == 's66':
        ram = ROOT / 'build/sgold-132x176-ram/fw89-s66.bin'
        files = {'s66/fw89-s66-app.bin': ram}
    else:
        ram = ROOT / f'build/{board}-ram-debug/fw89-{board}.bin'
        files = {f'{board}/fw89-{board}-debug.bin': ram}
    if sdcard:
        files[f'sdcard/{board}/fw89.img'] = ram
    if board == 's68':
        files['s68/fw89-s68-cs2.bin'] = ram
    return files


def build_emu(board, out, logs, env, debug):
    debug.result()
    say(f'{board}: build emu')
    log = logs / f'build-{board}-emu.log'
    dest = out / f'fw89-{board}-emu.bin'
    cmd = [sys.executable, 'tools/fw89.py', 'flash', '--board', board, '--debug',
           '--base', str(base(env, board, emu=True)), '--out', dest]
    if run(cmd, log, env):
        raise KitError(f'{board}: build emu failed, see {log}')
    return {f'emu/{dest.name}': dest}


def build_flash(image, phones, out, logs, env, debug):
    """The install files of one image; returns {kit path: built file}."""
    fw = [sys.executable, 'tools/fw89.py']
    log = logs / f'build-{image}-flash.log'
    if debug is not None:
        debug.result()
        suffix = '-debug'
    else:
        say(f'{image}: build release flash ({" ".join(phones)})')
        if run(fw + ['build', '--board', image], log, env):
            raise KitError(f'{image}: release build failed, see {log}')
        suffix = ''
    check_layout(image, suffix, logs, env)
    stage = out / 'flash' / image
    shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir(parents=True)
    if image == 'sgold-132x176':
        # The apps file with the default packages, as on the other phones; the flash is not kept.
        flash = out / f'{image}-apps-flash.bin'
        apps, apps_b = out / f'{image}-apps.bin', out / f'{image}-apps-b.bin'
        apps_log = log.with_name(f'apps-{image}.log')
        flash.unlink(missing_ok=True)  # an interrupted run's: full.py only makes a new file
        failed = run([sys.executable, 'tools/fw89.py', 'flash', '--board', 's66', '--base',
                      str(base(env, 's66')), '--out', str(flash), '--apps-out', str(apps),
                      '--apps-b-out', str(apps_b)], apps_log, env)
        flash.unlink(missing_ok=True)
        if failed:
            raise KitError(f'{image}: the apps-area file failed, see {apps_log}')
        img = (ROOT / f'build/{image}/fw89-{image}.img').read_bytes()
        for warning in (sgold_audio.warning(sgold_audio.streams(img)),
                        sgold_routes.warning(sgold_routes.sources(img))):
            if warning:
                say(f'{image}: {warning}')
        # The same files for every SGOLD phone; the way back is the phone's own full backup.
        for name, (_, data) in sgold_universal.files(
                img, f'FW89-{env["FW89_KIT_REV"]}_SGOLD', apps.read_bytes(),
                apps_b.read_bytes()).items():
            (stage / name).write_bytes(data)
        # Java apart, so that it can be left out; a running S66 has no memory to install FFmpeg or Agave.
        for name, only, without in (('Apps', (), ('j2me', 'ffmpeg', 'agave')), ('Java', ('j2me',), ())):
            packages_file(stage / f'FW89-{env["FW89_KIT_REV"]}_SGOLD_{name}.pkg89',
                          ROOT / f'build/{image}/packages', env, log.with_name(f'update-{image}.log'),
                          only, without)
        # Not preinstalled: the 8 MiB apps area has no room beside the others.
        shutil.copyfile(ROOT / f'build/{image}/packages/cjkfont.so',
                        stage / f'FW89-{env["FW89_KIT_REV"]}_SGOLD_CJK_font.so')
        shutil.copyfile(ROOT / f'build/{image}/packages/ffmpeg-extra.pkg89',
                        stage / f'FW89-{env["FW89_KIT_REV"]}_SGOLD_Extra_video_codecs.pkg89')
        shutil.copyfile(ROOT / f'build/{image}/packages/ssh.pkg89',
                        stage / f'FW89-{env["FW89_KIT_REV"]}_SGOLD_SSH_server.pkg89')
        update = f'FW89-{env["FW89_KIT_REV"]}_SGOLD.upd89'
        try:
            sgold_update.pack(stage / update, img, env['FW89_KIT_REV'])
        except (upd89.UpdateError, ValueError) as exc:
            raise KitError(f'{update}: {exc}') from exc
        return {f'flasher/{image}/{p.relative_to(stage)}': p for p in sorted(stage.rglob('*')) if p.is_file()}
    # The image embeds each phone's stock resources (tools/embedded_audio.py, from kit.env's
    # FW89_FULLFLASH_<B>), so it is the core install: written at the fw region, below the apps area.
    gen = (ROOT / f'build/{image}{suffix}/gen/fw89_embedded.h').read_text()
    missing = [p for p in phones if f'resources_{p}[]' not in gen]
    if missing:
        raise KitError(f'{image}: the image lacks the stock resources of {" ".join(missing)}')
    fwmap = json.loads((ROOT / f'build/{phones[0]}{suffix}/gen/flashmap.json').read_text())
    start = next(r for r in fwmap['flash']['region'] if r['kind'] == 'fw')['start'] - fwmap['flash']['base']
    img = ROOT / f'build/{image}{suffix}/fw89-{image}.img'
    phone_names = '_'.join(p.upper() for p in phones)
    name = f'FW89-{env["FW89_KIT_REV"]}_{phone_names}_From_{start >> 16:04X}.bin'
    shutil.copyfile(img, stage / name)
    # The apps area (D111): one file per contiguous run, as fw89.py flash makes them; one run
    # since flash map 5.
    spans = apps_image.apps_spans(fwmap, img.stat().st_size)
    apps_pattern = f'FW89-{env["FW89_KIT_REV"]}_{phone_names}_Apps{{n}}_From_{{from}}.bin'
    apps_names = [apps_image.file_name(apps_pattern, n, s, fwmap['flash']['base'])
                  for n, (s, _) in enumerate(apps_image.apps_runs(spans), 1)]
    flash = out / f'{image}-apps-flash.bin'
    cmd = [sys.executable, 'tools/fw89.py', 'flash', '--board', phones[0], '--base', str(base(env, phones[0])),
           '--out', str(flash), '--apps-out', str(stage / apps_pattern)]
    cmd += ['--debug'] if suffix else []
    for p in phones[1:]:
        cmd += ['--also', f'{p}={base(env, p)}']
    apps_log = log.with_name(f'apps-{image}.log')
    failed = run(cmd, apps_log, env)
    flash.unlink(missing_ok=True)
    if failed:
        raise KitError(f'{image}: the apps-area file failed, see {apps_log}')
    full = f'FW89-{env["FW89_KIT_REV"]}_{phone_names}_Full_From_{start >> 16:04X}.bin'
    runs = apps_image.apps_runs(spans)
    full_install(stage / full, img, start + fwmap['flash']['base'],
                 [(s, stage / n) for (s, _), n in zip(runs, apps_names)])
    update = phone_update(stage, f'FW89-{env["FW89_KIT_REV"]}_{phone_names}', img, start,
                          ROOT / f'build/{image}{suffix}/packages', env, log.with_name(f'update-{image}.log'))
    return {f'flasher/{image}/{n}': stage / n for n in (name, *apps_names, full, *update)}


def check_layout(image, suffix, logs, env):
    """A phone's next update writes little only if the places in this image were saved (D204)."""
    if env.get('FW89_UNSAVED_LAYOUT'):
        return
    log = logs / f'layout-{image}.log'
    if run([sys.executable, 'tools/sdk/layout.py', 'check', f'build/{image}{suffix}'], log, env):
        raise KitError(f'{image}: its layout is not saved: run scripts/save-layout.sh on main and commit '
                       f'what it changes, or pass --unsaved-layout for a branch (see {log})')


def phone_update(stage, stem, img, start, packages, env, log):
    """The files that update a phone by itself, opened in Files: the core as an .upd89
    (doc/updates.md), and every default package in one .pkg89. Returns their names."""
    update, apps = f'{stem}.upd89', f'{stem}_Apps.pkg89'
    try:
        upd89.pack(stage / update, 'FW89', env['FW89_KIT_REV'], '', [], [(start, img)])
    except upd89.UpdateError as exc:
        raise KitError(f'{update}: {exc}') from exc
    packages_file(stage / apps, packages, env, log)
    return update, apps


def packages_file(out, packages, env, log, only=(), without=()):
    """Every default package of the folder PACKAGES in the one .pkg89 OUT: those named ONLY, if any,
    and none named WITHOUT."""
    try:
        files = image_files.default_packages(packages)
    except ValueError as exc:
        raise KitError(f'{out.name}: {exc}') from exc
    files = [f for f in files if Path(f).stem not in without and (not only or Path(f).stem in only)]
    if run([sys.executable, 'tools/sdk/fw89pkg.py', 'collect', '-o', str(out), '--name', 'fw89-apps',
            '--version', '1.0', '--title', 'FW89 apps', *map(str, files)], log, env):
        raise KitError(f'{out.name} failed, see {log}')


def full_install(out, img, at, apps):
    """One file to write at AT (the fw region's start): the core image IMG, erased bytes up to the
    apps area, and the apps area's one file APPS ([(start, path)]) to its end. The phone's whole
    install in one file (flash map 5: the core and the apps area touch)."""
    if len(apps) != 1:
        raise KitError(f'{out.name}: the apps area is {len(apps)} runs; a single file needs one')
    start, path = apps[0]
    core = img.read_bytes()
    if start < at + len(core):
        raise KitError(f'{out.name}: the apps area at {start:#010x} overlaps the core image')
    with open(out, 'wb') as f:
        f.write(core)
        f.write(b'\xff' * (start - at - len(core)))
        f.write(path.read_bytes())


def tests(board, kit, out, env, sdcard=True):
    """(name, command) of every acceptance test of one board."""
    py = sys.executable
    if board == 's66':
        if not env.get('FW89_FULLFLASH_S66'):
            return []
        return [('s66-full', [py, 'test/emu/sgold_full.py', '--board', board,
                              '--no-build', '--name', 'kit-s66-full'])]
    t = [(f'{board}-ram', [py, 'test/emu/ramboot_test.py', '--board', board, '--payload', 'fw89',
                           '--no-build', '--name', f'kit-{board}-ram'])] if board in RAM89_BOARDS else []
    if sdcard and board in CARD_BOARDS:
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
        ram = name.endswith('-ram')
        instance = f'kit-{name}-fw89' if ram else f'kit-{name}'
        try:
            timeout = RAM_TEST_TIMEOUT if ram else TEST_TIMEOUT
            r = run(cmd, logs / f'test-{name}-{attempt}.log', env, timeout)
            return name, r == 0
        finally:
            stop(instance, env)
            if name == 's66-full':
                stop(instance + '-bad', env)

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
                  ['cmake', '--build', stage, '--parallel', str(os.cpu_count())]])
    for i, cmd in enumerate(steps):
        log = logs / f'ram89-{i}.log'
        if run(cmd, log, env):
            raise KitError(f'ram89 build failed, see {log}')
    shutil.copy(ROOT / 'tools/ramboot/ram89.mjs', stage)
    return stage / 'ram89.mjs'


def install_loader(kit, loader, boards):
    """Only switch the current full FW89 payloads, keeping the kit's port and speed options."""
    boards = [b for b in boards if b in RAM89_BOARDS and (kit / f'{b}.sh').is_file()]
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
        if anchor + selector not in text and 'ramboot="$here/ram89/ram89.mjs"' not in text:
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
        with tempfile.TemporaryDirectory(dir=d.parent) as tmp:
            staged = Path(tmp) / d.name
            shutil.copyfile(src, staged)
            staged.replace(d)


def sums(kit, sdcard=False):
    """Recompute each SHA256SUMS (paths relative to the kit), adding a card's fw89-previous.img."""
    for f in sorted(kit.rglob('SHA256SUMS')):
        if not sdcard and 'sdcard' in f.relative_to(kit).parts:
            continue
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
        paths = [line.split('  ', 1)[1] for line in f.read_text().splitlines() if '  ' in line]
        prev = f.parent / 'fw89-previous.img'
        if f.parent.parent.name == 'sdcard' and prev.exists():
            p = str(prev.relative_to(kit))
            if p not in paths:
                paths.append(p)
        lines = [f'{hashlib.sha256((kit / p).read_bytes()).hexdigest()}  {p}'
                 for p in paths if (kit / p).is_file()]
        f.write_text('\n'.join(lines) + '\n')


def install_flash(kit, image, files):
    """Replace flasher/<image>'s install files (the drivers and INSTALL.md there stay)."""
    folder = kit / 'flasher' / image
    folder.mkdir(parents=True, exist_ok=True)
    if image == 'sgold-132x176':
        shutil.rmtree(folder / 's66', ignore_errors=True)
    install(kit, files)
    for pattern in ('FW89_*_From_*.bin', 'FW89-*_From_*.bin', 'FW89-*.upd89', 'FW89-*.pkg89'):
        for old in folder.glob(pattern):
            if str(old.relative_to(kit)) not in files:
                old.unlink()
    paths = sorted(p for p in folder.rglob('*') if p.is_file() and p.name != 'SHA256SUMS')
    (folder / 'SHA256SUMS').write_text(''.join(
        f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.relative_to(folder)}\n' for p in paths))
    for p in files:
        say(f'published {kit / p}')


def flash_report(a, rev, images, flashed):
    """BUILD.txt's lines on the install files of FLASHED ({image: paths})."""
    report = []
    for image, paths in flashed.items():
        kind = 'release' if a.release or 's66' in images[image] else 'debug'
        report.append(f'{image}: {kind} flash install, FW89 {rev}' +
                      (', layout not saved' if a.unsaved_layout else ''))
        report += [f'  {p}' for p in paths]
    return report


def write_report(kit, rev, report, done):
    """Writes BUILD.txt: REPORT on the boards and images DONE, then what it said on the others, each
    heading with its indented files. Returns the lines on this run."""
    now = datetime.datetime.now().strftime('%Y-%m-%d %H:%M')
    report = [f'FW89 {rev}, built {now} by tools/kit.py.', '', *report]
    path = kit / 'BUILD.txt'
    keep, kept = [], False
    for line in path.read_text().split('\n\n', 1)[1].splitlines() if path.exists() else ():
        if not line.startswith('  '):
            kept = bool(line) and line.split(':')[0] not in done
        if kept:
            keep.append(line)
    path.write_text('\n'.join(report + keep) + '\n')
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--kit', type=Path, default=ROOT.parent / 'FW89-hw')
    ap.add_argument('--board', action='append', choices=BOARDS)
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--flasher-only', action='store_true',
                      help='build only the flash install files, without RAM, card or emulator builds')
    mode.add_argument('--ram-only', action='store_true', help='quick RAM payload and loader update only')
    mode.add_argument('--emu-only', action='store_true', help='quick emulator image update only (except S66)')
    ap.add_argument('--sdcard', action='store_true', help='also update SD card copies')
    ap.add_argument('--release', action='store_true',
                    help='use release flasher images (S66 always uses release)')
    mode.add_argument('--loader-only', action='store_true',
                    help='update only the serial RAM loader and board launchers')
    ap.add_argument('--quick', action='store_true', help='no emulator tests: install what builds')
    ap.add_argument('--allow-dirty', action='store_true',
                    help='build a tree with uncommitted changes (BUILD.txt says so)')
    ap.add_argument('--unsaved-layout', action='store_true',
                    help="build flash files whose layout sdk/layout doesn't have, for a branch: the "
                    'update after them writes more of the flash (BUILD.txt says so)')
    ap.add_argument('--jobs', '-j', type=int, default=BUILD_JOBS,
                    help='concurrent target builds (default %(default)s)')
    a = ap.parse_args()
    if a.jobs < 1:
        ap.error('--jobs must be positive')
    if a.emu_only and 's66' in (a.board or []):
        ap.error('S66 has no kit emulator image')
    if a.sdcard and (a.emu_only or a.flasher_only or a.loader_only):
        ap.error('--sdcard needs a RAM build')
    focused = a.ram_only or a.emu_only
    quick = a.quick or focused
    sdcard = a.sdcard
    boards = list(dict.fromkeys(a.board or [b for b in BOARDS if not a.emu_only or b != 's66']))
    kit = a.kit.resolve()
    if not a.flasher_only and not (kit / 'vkp/build.py').is_file():
        raise KitError(f'{kit} is not the kit (no vkp/build.py)')
    rev = commit()
    if rev.endswith('-dirty') and not a.allow_dirty:
        raise KitError('the tree has uncommitted changes: commit them, or pass --allow-dirty')
    env = load_env(kit)
    env['FW89_KIT_REV'] = rev
    if a.unsaved_layout:
        env['FW89_UNSAVED_LAYOUT'] = '1'
    out = ROOT / 'build/kit'
    logs = out / 'logs'
    shutil.rmtree(logs, ignore_errors=True)
    logs.mkdir(parents=True)
    say(f'FW89 {rev}, boards {" ".join(boards)}, kit {kit}')

    images = {i: p for i, p in FLASH_IMAGES.items() if set(p) & set(boards)}
    if not a.loader_only:
        required = boards if a.ram_only else [b for phones in images.values() for b in phones]
        for b in required:
            base(env, b)

    loader = None
    if not (a.emu_only or a.flasher_only) and any(b in RAM89_BOARDS for b in boards):
        loader = build_loader(kit, out, logs, env)
    if a.loader_only:
        if not loader:
            say('no selected board uses ram89, images unchanged')
            return 0
        install_loader(kit, loader, boards)
        say('installed ram89 only, images unchanged')
        return 0
    if loader:
        env['FW89_RAM_LOADER'] = str(loader)
    emu_boards = [b for b in boards if b != 's66' and not (a.ram_only or a.flasher_only)]
    for b in emu_boards:
        base(env, b, emu=True)
        (out / b).mkdir(exist_ok=True)
    files = {b: {} for b in boards}
    early = quick or a.flasher_only
    built = {}
    targets = 0 if a.ram_only else len(images)
    if not (a.emu_only or a.flasher_only):
        targets += len([b for b in boards if b in RAM_BOARDS])
    workers = max(1, min(a.jobs, targets))
    env['FW89_BUILD_JOBS'] = str(max(1, CPUS // workers))
    if quick and loader:
        install_loader(kit, loader, boards)
    # Stage a shared flash directly when its debug build finishes, even with a full RAM queue.
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        debug = {}
        flashes = {}
        shared = {}
        payloads = {}
        for image, phones in images.items():
            emulated = [b for b in phones if b in emu_boards]
            debug_flash = not focused and not a.release and 's66' not in phones
            if emulated or debug_flash:
                debug[image] = pool.submit(build_debug, image, logs, env)
            if debug_flash:
                shared[debug[image]] = image
            elif not focused:
                flashes[pool.submit(build_flash, image, phones, out, logs, env, None)] = image
        if not (a.emu_only or a.flasher_only):
            for b in boards:
                if b in RAM_BOARDS:
                    payloads[pool.submit(build_ram, b, logs, env, sdcard)] = b
        for image, phones in images.items():
            for b in phones:
                if b in emu_boards:
                    payloads[pool.submit(build_emu, b, out / b, logs, env, debug[image])] = b
        errors = []
        for job in concurrent.futures.as_completed([*shared, *flashes, *payloads]):
            try:
                if job in payloads:
                    b = payloads[job]
                    paths = job.result()
                    files[b].update(paths)
                    if quick:
                        install(kit, paths)
                        for p in paths:
                            say(f'published {kit / p}')
                    continue
                if job in shared:
                    image = shared[job]
                    paths = build_flash(image, images[image], out, logs, env, job)
                else:
                    image = flashes[job]
                    paths = job.result()
                built[image] = paths
                if early:
                    install_flash(kit, image, paths)
            except KitError as exc:
                say(str(exc))
                errors.append(str(exc))
        if errors:
            if early:
                sums(kit, sdcard)
                if built:
                    write_report(kit, rev, flash_report(a, rev, images, built), built)
            raise KitError('\n'.join(dict.fromkeys(errors)))

    if a.flasher_only:
        sums(kit)
        write_report(kit, rev, flash_report(a, rev, images, built), built)
        return 0
    if quick:
        passed = {b: None for b in boards}
    else:
        all_tests = [t for b in boards for t in tests(b, kit, out, env, sdcard)]
        result = run_tests(all_tests, logs, env) if all_tests else {}
        passed = {}
        for board in boards:
            checks = [ok for n, ok in result.items() if n.startswith(board + '-')]
            passed[board] = all(checks) if checks else None

    installed = [b for b in boards if passed[b] is not False]
    flashed = built if len(installed) == len(boards) else {}
    if not quick:
        if installed and loader:
            install_loader(kit, loader, installed)
        for b in installed:
            install(kit, files[b])
        for image, paths in flashed.items():
            install_flash(kit, image, paths)
    sums(kit, sdcard)
    status = {None: 'built, no emulator tests', True: 'emulator tests PASS', False: 'emulator tests FAIL: not installed'}
    report = []
    for b in boards:
        report.append(f'{b}: FW89 {rev if b in installed else "unchanged"}, {status[passed[b]]}')
        if b in installed:
            report += [f'  {p}' for p in files[b]]
    report += flash_report(a, rev, images, flashed)
    report = write_report(kit, rev, report, (*boards, *flashed))
    readme = kit / 'emu/README.txt'
    if readme.exists() and set(emu_boards) & set(installed):
        text = readme.read_text().split('\n', 1)
        text[0] = f'FW89 in the emulator (pmb887x-emu), built {datetime.date.today()} from FW89 {rev}, debug builds.'
        readme.write_text('\n'.join(text))
    say('\n'.join(report))
    return 0 if all(passed[b] is not False for b in boards) else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except KitError as e:
        print(f'kit: {e}', file=sys.stderr)
        sys.exit(2)
