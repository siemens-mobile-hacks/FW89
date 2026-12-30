#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rebuild the owner's hardware kit in one go (doc/development.md, "The hardware kit").

  tools/kit.py [--kit DIR] [--image IMAGE ...] [--quick] [--loader-only]

Use --flasher-only to build install and update files without backups (the default for a new kit).
An optional --fullflash PATH selects one phone and supplies its stock data.

The serial loader is installed in ram89/. --loader-only updates it and the launchers without
rebuilding images or running acceptance tests. RAM89=0 selects the original loader at boot.
Card updates require --sdcard. The outputs are:
  - RAM boot: <b>/fw89-<b>.bin, a RAM payload (S68: also fw89-s68-cs2.bin; S66: the
    application payload <b>/fw89-s66-app.bin, beside its own diagnostic files); none for
    the E71 and C81, which are only flashed;
  - card boot: sdcard/<b>/fw89.img, the same payload; the image it replaces is kept as
    fw89-previous.img. Only the EL71 and S75 have the stock patch that boots it (vkp/);
  - flash, unzipped, in flasher/<image>/:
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
import re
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
# The first phone supplies the shared apps layout.
FLASH_IMAGES = {'sgold2-240x320': ('e71', 'el71'), 'sgold2-132x176': ('s75', 's68', 'c81'),
                'sgold': ('s66',)}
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


def run(cmd, log, env, timeout=None, *, progress=None):
    if progress:
        folder = 'build/docker' if env.get('FW89_DOCKER_KIT') else 'build'
        with log.open('wb') as f, subprocess.Popen(cmd, cwd=ROOT, env=env, stdout=subprocess.PIPE,
                                                   stderr=subprocess.STDOUT) as proc:
            say(f'{progress}: tail -f {folder}/kit/logs/{log.name}')
            last = -1
            for line in proc.stdout:
                f.write(line)
                f.flush()
                if line.startswith(b'fw89: ') and not line.startswith(b'fw89: NuttX patch '):
                    say(f'{progress}: {line[6:].decode(errors="replace").strip()}')
                elif match := re.match(rb'\[(\d+)/(\d+)\]', line):
                    done, total = map(int, match.groups())
                    if done and total and (step := done * 10 // total) > last:
                        say(f'{progress}: {done}/{total} build steps')
                        last = step
            return proc.wait()

    with open(log, 'w') as f:
        try:
            return subprocess.run(cmd, cwd=ROOT, env=env, stdout=f, stderr=subprocess.STDOUT,
                                  timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            f.write(f'\nkit: timed out after {timeout} s\n')
            return 124


def detect_board(path, parser):
    try:
        with Path(path).expanduser().open('rb') as dump:
            size = os.fstat(dump.fileno()).st_size
            dump.seek(0x210 if size == 32 << 20 else 0x8fc70)
            tag = dump.read(8)
    except OSError as exc:
        parser.error(str(exc))
    for board in BOARDS:
        if size == (32 if board == 's66' else 64) << 20 and tag == board.upper().encode().ljust(8, b'\0'):
            return board
    parser.error(f'{path}: expected a supported 32 or 64 MiB stock fullflash')


def load_env(kit):
    env = dict(os.environ)
    path = kit / 'kit.env'
    if path.exists() and not env.get('FW89_DOCKER_KIT'):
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


def build_firmware(image, logs, env):
    say(f'{image}: building firmware')
    log = logs / f'build-{image}.log'
    if run([sys.executable, 'tools/fw89.py', 'build', '--board', image], log, env, progress=image):
        raise KitError(f'{image}: build failed, see {log}')


def build_ram(board, logs, env, sdcard):
    say(f'{board}: build ram')
    log = logs / f'build-{board}-ram.log'
    target = 'sgold' if board == 's66' else board
    cmd = [sys.executable, 'tools/fw89.py', 'build', '--board', target, '--ram']
    if run(cmd, log, env, progress=f'{board} RAM'):
        raise KitError(f'{board}: build ram failed, see {log}')
    if board == 's66':
        ram = ROOT / 'build/sgold-ram/fw89-s66.bin'
        files = {'s66/fw89-s66-app.bin': ram}
    else:
        ram = ROOT / f'build/{board}-ram/fw89-{board}.bin'
        files = {f'{board}/fw89-{board}.bin': ram}
    if sdcard:
        files[f'sdcard/{board}/fw89.img'] = ram
    if board == 's68':
        files['s68/fw89-s68-cs2.bin'] = ram
    return files


def build_emu(board, out, logs, env, firmware):
    firmware.result()
    say(f'{board}: build emu')
    log = logs / f'build-{board}-emu.log'
    dest = out / f'fw89-{board}-emu.bin'
    cmd = [sys.executable, 'tools/fw89.py', 'flash', '--board', board,
           '--base', str(base(env, board, emu=True)), '--out', dest]
    if run(cmd, log, env):
        raise KitError(f'{board}: build emu failed, see {log}')
    return {f'emu/{dest.name}': dest}


def system_release(image, firmware, log, env):
    if env['FW89_KIT_REV'].endswith('-dirty'):
        say(f'{image}: local changes, skipping Store manifest')
        return []
    cmd = [sys.executable, 'tools/appstore/release.py', f'build/{image}', firmware]
    if run(cmd, log, env):
        raise KitError(f'{image}: release generation failed, see {log}')
    return [firmware.with_suffix('.release.json').name, firmware.with_suffix('.exports.json').name,
            *(p.relative_to(firmware.parent) for p in sorted((firmware.parent / 'packages').glob('*.pkg89')))]


def build_flash(image, phones, out, logs, env):
    """The install files of one image; returns {kit path: built file}."""
    fw = [sys.executable, 'tools/fw89.py']
    log = logs / f'build-{image}-flash.log'
    check_layout(image, logs, env)
    stage = out / 'flash' / image
    shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir(parents=True)
    if image == 'sgold':
        apps, apps_b = out / f'{image}-apps.bin', out / f'{image}-apps-b.bin'
        apps_log = log.with_name(f'apps-{image}.log')
        failed = run([*fw, 'apps', '--board', 's66', '--apps-out', str(apps),
                      '--apps-b-out', str(apps_b)], apps_log, env)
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
        system_release(image, stage / update, log.with_name(f'plan-{image}.log'), env)
        return {f'flasher/{image}/{p.relative_to(stage)}': p for p in sorted(stage.rglob('*')) if p.is_file()}
    # fw89.py apps validates the compiled image against every sibling's map.
    fwmap = json.loads((ROOT / f'build/{phones[0]}/gen/flashmap.json').read_text())
    start = next(r for r in fwmap['flash']['region'] if r['kind'] == 'fw')['start'] - fwmap['flash']['base']
    img = ROOT / f'build/{image}/fw89-{image}.img'
    phone_names = '_'.join(p.upper() for p in phones)
    name = f'FW89-{env["FW89_KIT_REV"]}_{phone_names}_From_{start >> 16:04X}.bin'
    shutil.copyfile(img, stage / name)
    # The apps area (D111): one file per contiguous run, as fw89.py flash makes them; one run
    # since flash map 5.
    spans = apps_image.apps_spans(fwmap, img.stat().st_size)
    apps_pattern = f'FW89-{env["FW89_KIT_REV"]}_{phone_names}_Apps{{n}}_From_{{from}}.bin'
    apps_names = [apps_image.file_name(apps_pattern, n, s, fwmap['flash']['base'])
                  for n, (s, _) in enumerate(apps_image.apps_runs(spans), 1)]
    apps_log = log.with_name(f'apps-{image}.log')
    failed = run([*fw, 'apps', '--board', phones[0], '--apps-out', str(stage / apps_pattern)],
                 apps_log, env)
    if failed:
        raise KitError(f'{image}: the apps-area file failed, see {apps_log}')
    full = f'FW89-{env["FW89_KIT_REV"]}_{phone_names}_Full_From_{start >> 16:04X}.bin'
    runs = apps_image.apps_runs(spans)
    full_install(stage / full, img, start + fwmap['flash']['base'],
                 [(s, stage / n) for (s, _), n in zip(runs, apps_names)])
    update = phone_update(stage, f'FW89-{env["FW89_KIT_REV"]}_{phone_names}', img, start,
                          ROOT / f'build/{image}/packages', env, log.with_name(f'update-{image}.log'))
    system = system_release(image, stage / update[0], log.with_name(f'plan-{image}.log'), env)
    return {f'flasher/{image}/{n}': stage / n for n in (name, *apps_names, full, *update, *system)}


def check_layout(image, logs, env):
    """A phone's next update writes little only if the places in this image were saved (D204)."""
    if env.get('FW89_UNSAVED_LAYOUT'):
        return
    log = logs / f'layout-{image}.log'
    if run([sys.executable, 'tools/sdk/layout.py', 'check', f'build/{image}'], log, env):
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
                                    '--payload', str(ROOT / f'build/{board}-ram/fw89-{board}.bin'),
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
        with tempfile.TemporaryDirectory(dir=d.parent) as tmp:
            staged = Path(tmp) / d.name
            shutil.copyfile(src, staged)
            if dest.startswith('sdcard/') and d.name == 'fw89.img' and d.exists() \
                    and d.read_bytes() != staged.read_bytes():
                previous = Path(tmp) / 'fw89-previous.img'
                shutil.copyfile(d, previous)
                previous.replace(d.with_name(previous.name))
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
    if image == 'sgold':
        shutil.rmtree(folder / 's66', ignore_errors=True)
    install(kit, files)
    for pattern in ('FW89_*_From_*.bin', 'FW89-*_From_*.bin', 'FW89-*.upd89', 'FW89-*.pkg89',
                    'FW89-*.release.json', 'FW89-*.exports.json', 'packages/' + '[0-9a-f]' * 64 + '.pkg89'):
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
        report.append(f'{image}: flash install, FW89 {rev}' +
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
    ap.add_argument('--image', action='append', choices=FLASH_IMAGES, type=str.lower, dest='targets',
                    help='select a firmware image (repeat for more, default all). sgold covers every SGOLD display size')
    ap.add_argument('--board', action='append', choices=(*BOARDS, *FLASH_IMAGES), type=str.lower,
                    dest='targets', metavar='PHONE', help='limit hardware kit outputs to a specific phone')
    ap.add_argument('--fullflash', type=Path, metavar='PATH',
                    help='optional backup for one phone (detect model unless --board is given)')
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--flasher-only', action='store_true',
                      help='build generic install files and updates without a backup (default for a new kit)')
    mode.add_argument('--ram-only', action='store_true', help='quick RAM payload and loader update only')
    mode.add_argument('--emu-only', action='store_true', help='quick emulator image update only (except S66)')
    ap.add_argument('--sdcard', action='store_true', help='also update SD card copies')
    mode.add_argument('--loader-only', action='store_true',
                    help='update only the serial RAM loader and board launchers')
    ap.add_argument('--quick', action='store_true', help='no emulator tests: install what builds')
    ap.add_argument('--unsaved-layout', action='store_true',
                    help="build flash files whose layout sdk/layout doesn't have, for a branch: the "
                    'update after them writes more of the flash (BUILD.txt says so)')
    ap.add_argument('--jobs', '-j', type=int, default=BUILD_JOBS,
                    help='concurrent target builds (default %(default)s)')
    a = ap.parse_args()
    boards = [b for target in a.targets or [] for b in FLASH_IMAGES.get(target, (target,))]
    if a.fullflash:
        if len(a.targets or []) > 1:
            ap.error('--fullflash takes one phone')
        a.fullflash = a.fullflash.expanduser().resolve()
        if not a.fullflash.is_file():
            ap.error(f'{a.fullflash}: no such file')
        if not boards or a.targets[0] in FLASH_IMAGES:
            phone = detect_board(a.fullflash, ap)
            if boards and phone not in boards:
                ap.error(f'{phone} does not use {a.targets[0]}')
            boards = [phone]
    if a.jobs < 1:
        ap.error('--jobs must be positive')
    if a.emu_only and 's66' in boards:
        ap.error('SGOLD has no kit emulator image')
    if a.sdcard and (a.emu_only or a.flasher_only or a.loader_only):
        ap.error('--sdcard needs a RAM build')
    focused = a.ram_only or a.emu_only
    quick = a.quick or focused
    sdcard = a.sdcard
    boards = list(dict.fromkeys(boards or [b for b in BOARDS if not a.emu_only or b != 's66']))
    kit = a.kit.resolve()
    hardware = (kit / 'vkp/build.py').is_file()
    if (a.fullflash or not hardware) and not (quick or a.loader_only or a.sdcard):
        a.flasher_only = True
    if not a.flasher_only and not hardware:
        raise KitError(f'{kit} is not the kit (no vkp/build.py)')
    images = {i: p for i, p in FLASH_IMAGES.items() if set(p) & set(boards)}
    output = Path(os.environ.get('DOCKER_KIT_OUTPUT', kit))
    say(f'Output directory: {output}')
    if not (a.loader_only or focused):
        for image in images:
            say(f'{image} install files: {output / "flasher" / image}')
    rev = commit()
    env = load_env(kit)
    if a.fullflash or a.flasher_only or a.ram_only:
        # Hardware kit paths are local to its owner. Only explicit resource overrides apply.
        for key in list(env):
            if key.startswith(image_files.DUMPS) or key == 'FW89_SGOLD_DUMPS':
                if a.fullflash or key not in os.environ:
                    del env[key]
    if a.fullflash:
        env[f'FW89_FULLFLASH_{boards[0].upper()}'] = str(a.fullflash)
    env['FW89_KIT_REV'] = rev
    if a.unsaved_layout:
        env['FW89_UNSAVED_LAYOUT'] = '1'
    out = ROOT / 'build/kit'
    logs = out / 'logs'
    shutil.rmtree(logs, ignore_errors=True)
    logs.mkdir(parents=True)
    say(f'FW89 {rev}, images {", ".join(images)}')
    if not (a.loader_only or a.flasher_only or quick):
        for b in boards:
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
    if env.get('FW89_DOCKER_KIT') and not (ROOT / 'build/osmocom-src/libosmocore/src/core/msgb.c').is_file():
        say('fetching Osmocom sources')
        if run([sys.executable, 'tools/telephony/fetch_osmocom.py'], logs / 'osmocom.log', env):
            raise KitError(f'could not fetch Osmocom sources, see {logs / "osmocom.log"}')
    # Stage a shared flash directly when its build finishes, even with a full RAM queue.
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        firmware = {}
        shared = {}
        payloads = {}
        for image, phones in images.items():
            emulated = [b for b in phones if b in emu_boards]
            if emulated or not focused:
                firmware[image] = pool.submit(build_firmware, image, logs, env)
            if not focused:
                shared[firmware[image]] = image
        if not (a.emu_only or a.flasher_only):
            for b in boards:
                if b in RAM_BOARDS:
                    payloads[pool.submit(build_ram, b, logs, env, sdcard)] = b
        for image, phones in images.items():
            for b in phones:
                if b in emu_boards:
                    payloads[pool.submit(build_emu, b, out / b, logs, env, firmware[image])] = b
        errors = []
        for job in concurrent.futures.as_completed([*shared, *payloads]):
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
                image = shared[job]
                job.result()
                say(f'{image}: packaging install and update files')
                paths = build_flash(image, images[image], out, logs, env)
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
        text[0] = f'FW89 in the emulator (pmb887x-emu), built {datetime.date.today()} from FW89 {rev}.'
        readme.write_text('\n'.join(text))
    say('\n'.join(report))
    return 0 if all(passed[b] is not False for b in boards) else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except KitError as e:
        print(f'kit: {e}', file=sys.stderr)
        sys.exit(2)
