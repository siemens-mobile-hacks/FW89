#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89's build front end (doc/development.md, "Building FW89").

  tools/fw89.py build firmware|ram|bringup|all [--board B ...] [--parallel N] [--fresh]
  tools/fw89.py build --board el71|e71|sgold2-240x320|s75|s68|c81|sgold2-132x176|s66|sgold [--config fw89|nsh|bare]
                      [--fresh] [-v] [--ram]
  tools/fw89.py apps --board B --apps-out PATTERN [--apps-b-out FILE]
  tools/fw89.py flash --board B [--config C] [--base FULLFLASH] [--data-dir DIR | --blank-data] [--out FILE]
                      [--also BOARD=FULLFLASH ...] [--install-out FILE] [--apps-out PATTERN]
  tools/fw89.py run   --board B [--config C] [--name NAME] [--seconds S]
                      [--sdcard DIR|IMG] [--data-dir DIR | --blank-data]
                      [-- QEMU args]
  tools/fw89.py mkdata --board B (--out IMG [--dir DIR] | --empty)
  tools/fw89.py clean [--board B]

build (config fw89, the default), following doc/development.md:
  1. boardgen into OUT/gen;
  2. a NuttX build tree OUT/nuttx-<cfg>/: git archive copies of third_party/nuttx, nuttx-apps
     and sieffs (at fs/sieffs/sieffs, which FW89's patch 0005 compiles), with every
     os/nuttx/patches/*.patch applied to the copy in name order (doc/development.md, "NuttX patches"; the submodules stay
     unmodified), FW89's hal/, platform/, os/nuttx/, boardgen's gen/ and the bsp's lib/gen in
     fw89/; configured from os/nuttx/boards/pmb887x/configs/<cfg>;
  3. NuttX with Make: libboard.a and the head object, then "make export", unpacked into
     OUT/nuttx-<cfg>/export/;
  4. CMake (the top-level CMakeLists.txt) builds lib/, services/, ui/, apps/ against the export
     and links OUT/fw89-<board>.elf;
  5. fw89img mkimage writes OUT/fw89-<board>.img and its size is checked against the fw region:
     larger is an error, except on a board with image_into_apps (EL71/E71, D111), where it is a
     warning that says how far over it is and where the apps area then starts.
  6. SGOLD2 builds with embedded audio publish one FW89_<PHONE>_From_0008.bin
     under each matching phone's OUT. Keep these local files private.
     A default firmware build includes the full S66 (sgold).
flash and run give /data an empty volume, what FW89's own format writes
(build/data-empty/, made by mksieffs once and reused), or the files of --data-dir; with
--blank-data the data region stays erased and the phone formats it on first boot.
OUT is build/<board>.
One flash image serves the phones of an image of boards/images.toml (D84): the S75, the S68
and the C81 share sgold2-132x176, which finds the phone at start. Building it (--board sgold2-132x176, or
--board s75, s68 or c81) makes build/sgold2-132x176/fw89-sgold2-132x176.img; each of its phones
then gets in build/<board>/ the image as fw89-<board>.img and .elf (hard links) and in
gen/ its own flashmap.json, with the image's board.h and board.c, for flash, run and the tests.
The EL71 and E71 share sgold2-240x320 in the same way. Every fw89 image and RAM payload carries
the DSP startup stream of FW89_AUDIO_<PHONE> or FW89_FULLFLASH_<PHONE>, checked against the
board's hashes (tools/dsp_bundle.py, D12), and the phone's other stock data (temperature
table, audio script, MIDI bank, SRT tones: tools/embedded_audio.py; Bluetooth start commands:
tools/bt_script.py): FW89 never reads them from
the phone's flash (D124). The build checks supplied backups and otherwise uses
verified resources from third_party/stock-resources. nsh, bare
and the RAM payloads are built per phone, with board data of their own (build/<board>-nsh/gen,
build/<board>/gen-bare, build/<board>-ram/gen), never in a phone's view.
--config nsh builds NuttX's own image with NSH for bring-up: build/<board>-nsh/nuttx-nsh.elf and .img.
On S66, --config nsh requires --ram and produces build/s66-ram-nsh/nuttx-nsh.bin, a display,
keypad and serial diagnostic with no NOR driver (D90). S66's default graphical diagnostic produces
build/s66/fw89-s66.img for tools/sgold/package.py on disposable emulator copies only. With --ram
the cable image is build/s66-ram/fw89-s66.bin. The separate --board sgold builds the
S66 application image under build/sgold and a portable FW89-s66-Flasher.zip
in flasher/s66 beneath it. With FW89_FULLFLASH_S66, private install and undo files go
next to the archive (doc/s66-flasher.md). Use flash --board s66 to overlay
it on a stock S66 emulator copy. This preserves the existing filesystems and requires a
new output path (doc/sgold-port.md). With --ram it makes the S66 application cable image in
build/sgold-ram/fw89-s66.bin, which bundles the same resources. Neither reads audio data from the phone's flash.
It has phoneME's CLDC 1.1 VM with javad (services/java), FW89's host of it (D61):
tools/java/build_phoneme.py builds the VM into OUT/phoneme first (it needs JDK 8, a 32-bit host
gcc and the arm-none-eabi toolchain); FW89_PHONEME_PREBUILT=DIR takes a finished VM output of
another tree instead when its BUILD.json matches (doc/java.md). It has the Osmocom upper stack with the layer23 app that
does GSM service and GPRS (services/telephony, D30, D64): NuttX gets
configs/telephony.defconfig, and the sources come from tools/telephony/fetch_osmocom.py. With
both, the image is AGPL-3.0 as a whole. So do the RAM payloads (--ram); only the bring-up
configurations nsh and bare have neither.
--ram builds a RAM-boot payload for the bsp's boot.sh instead of a flash image (doc/ramboot.md,
D38): OUT is build/<board>-ram, NuttX config fw89-ram, the payload
OUT/fw89-<board>.bin. The build fails if the ELF can write the flash anywhere but the stock FFS
volumes (tools/ramboot/check_flash_writes.py). Its /data, /cache and /config are the phone's own
FFS partitions, read-write on the phone's flash (D38); the memory card is read
and written as in a flash image. --config bare builds os/bare's first light
(os/bare/build.sh), with --ram as build/<board>-ram/fw89-bare.bin.
"""

import argparse
import concurrent.futures
import contextlib
import fcntl
import filecmp
import hashlib
import json
import os
import re
import runpy
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
import boardgen as board_images  # noqa: E402
import build_stamp  # noqa: E402
import image_files  # noqa: E402
import targets  # noqa: E402
if __package__:
    from . import apps_image
else:
    sys.path.insert(0, str(ROOT / 'tools'))
    import apps_image  # noqa: E402

BOARDS = ('el71', 'e71', 's75', 's68', 'c81')
# boards/images.toml: the images several phones share, by name (D84).
SHARED_IMAGES = {name: image['boards'] for name, image in board_images.images()[1].items()
                 if len(image['boards']) > 1}
# The phone's FFS layout (sieffs): ELKA or SGOLD2.
DATA_LAYOUT = {'el71': 'elka', 'e71': 'elka', 's75': 'sgold2', 's68': 'elka', 'c81': 'elka'}
CONFIGS = ('fw89', 'nsh', 'bare')
CROSS = 'arm-none-eabi-'
FW89IMG = ROOT / 'tools/fw89img/fw89img'
# The host tool that images a sieffs volume: the driver's own (third_party/sieffs/tools).
MKSIEFFS_SRC = [ROOT / 'third_party/sieffs/tools/sieffsimg.c'] + \
    sorted((ROOT / 'third_party/sieffs/src').glob('*.c'))
MKSIEFFS_DEPS = MKSIEFFS_SRC + sorted((ROOT / 'third_party/sieffs').glob('*/*.h'))
MKSIEFFS = ROOT / 'build/tools/mksieffs'
DATA_EMPTY = ROOT / 'build/data-empty'
NUTTX_CONFIGS = ROOT / 'os/nuttx/boards/pmb887x/configs'
NUTTX_PATCHES = ROOT / 'os/nuttx/patches'
TELEPHONY_FRAGMENT = NUTTX_CONFIGS / 'telephony.defconfig'
OSMOCOM_SRC = ROOT / 'build/osmocom-src'
VERBOSE = False
TELEPHONY = True
JAVA = True
CONFIG = 'fw89'
RAM = False


class BuildError(Exception):
    pass


def log(msg):
    print(f'fw89: {msg}', flush=True)


def run(cmd, cwd=ROOT, logfile=None, env=None):
    cmd = [str(c) for c in cmd]
    if VERBOSE:
        print('+', ' '.join(cmd), flush=True)
    if logfile is None or VERBOSE:
        r = subprocess.run(cmd, cwd=cwd, env=env)
    else:
        with open(logfile, 'a') as f:
            f.write('+ ' + ' '.join(cmd) + '\n')
            f.flush()
            r = subprocess.run(cmd, cwd=cwd, env=env, stdout=f, stderr=subprocess.STDOUT)
        if r.returncode != 0:
            lines = Path(logfile).read_text(errors='replace').splitlines()
            print('\n'.join(lines[-40:]), file=sys.stderr)
            print(f'fw89: full log in {logfile}', file=sys.stderr)
    if r.returncode != 0:
        raise BuildError(f'{cmd[0]} failed (exit {r.returncode})')


def git(repo, *args):
    return subprocess.run(['git', '-C', str(repo), *args], check=True, capture_output=True,
                          text=True).stdout.strip()


def out_dir(board):
    name = board
    if RAM:
        name += '-ram'
    if CONFIG == 'nsh':
        name += '-nsh'  # NuttX's own image: none of FW89's userland, a tree of its own
    return ROOT / 'build' / name


def image_path(board, config):
    out = out_dir(board)
    return out / (f'fw89-{board}.img' if config == 'fw89' else f'nuttx-{config}.img')


def nuttx_config(config):
    if config == 'nsh':
        return 'nsh'
    return 'fw89-ram' if RAM else 'fw89'


def has_telephony(cfg):
    """SGOLD: flash images only. The 8 MiB cable image has no room for it, nor the calibrated
    battery and temperature readings layer 1 transmits by."""
    return TELEPHONY and (not cfg.startswith('sgold-') or cfg == 'sgold-full')


def config_extra(cfg):
    """Kconfig lines appended to boardgen's fragment for this build's options."""
    return TELEPHONY_FRAGMENT.read_bytes() if has_telephony(cfg) else b''


def sync_tree(src, dst, manifest):
    """Mirrors the files of src into dst. A file is copied only when its content differs, so make
    rebuilds only what changed; copies get the current time. Files that an earlier sync copied
    (listed in manifest) and that are gone from src are deleted; anything else in dst, such as
    objects NuttX's Make writes next to the sources, is left alone."""
    src, dst = Path(src), Path(dst)
    old = set(manifest.read_text().splitlines()) if manifest.exists() else set()
    new = set()
    for path in sorted(src.rglob('*')):
        if path.is_dir():
            continue
        rel = path.relative_to(src).as_posix()
        new.add(rel)
        target = dst / rel
        if target.is_file() and filecmp.cmp(path, target, shallow=False):
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        if target.exists():
            target.unlink()
        shutil.copyfile(path, target)
        shutil.copymode(path, target)
    for rel in old - new:
        (dst / rel).unlink(missing_ok=True)
    manifest.parent.mkdir(parents=True, exist_ok=True)
    manifest.write_text('\n'.join(sorted(new)) + '\n')


def archive(repo, dest, rev):
    """Share immutable git archives. NuttX writes into each target's private extraction."""
    cache = ROOT / 'build/nuttx-archives'
    cache.mkdir(parents=True, exist_ok=True)
    path = cache / f'{repo.name}-{rev}.tar'
    with path.with_suffix('.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not path.exists():
            tmp = path.with_suffix('.tmp')
            try:
                with tmp.open('wb') as output:
                    subprocess.run(['git', '-C', repo, 'archive', '--format=tar', rev],
                                   stdout=output, check=True)
                tmp.replace(path)
            finally:
                tmp.unlink(missing_ok=True)
    dest.mkdir(parents=True, exist_ok=True)
    subprocess.run(['tar', '-xf', path, '-C', dest], check=True)


def config_inputs(cfg):
    """Files whose change needs a freshly configured NuttX tree."""
    files = [NUTTX_CONFIGS / cfg / 'defconfig', *sorted(NUTTX_CONFIGS.glob('common/*.defconfig'))]
    files += sorted((ROOT / 'os/nuttx').rglob('Kconfig'))
    # NuttX does not track changes to per-object compiler flags in Make.defs.
    files += sorted((ROOT / 'os/nuttx').rglob('Make.defs'))
    files += nuttx_patches()
    files += sorted((ROOT / 'os/nuttx/apps-patches').glob('*.patch'))
    return files


def nuttx_patches():
    return sorted(NUTTX_PATCHES.glob('*.patch'))


def apply_patches(nuttx):
    """Applies FW89's NuttX patches to the build copy nuttx. git apply takes no fuzz; the ceiling
    keeps it from finding FW89's own repository above the build tree, which would make it apply
    relative to FW89's top directory."""
    env = {k: v for k, v in os.environ.items()
           if k not in ('GIT_DIR', 'GIT_WORK_TREE', 'GIT_INDEX_FILE')}
    env['GIT_CEILING_DIRECTORIES'] = str(nuttx.parent)
    for patch in nuttx_patches():
        r = subprocess.run(['git', 'apply', '--check', str(patch)], cwd=nuttx, env=env,
                           capture_output=True, text=True)
        if r.returncode == 0:
            r = subprocess.run(['git', 'apply', str(patch)], cwd=nuttx, env=env,
                               capture_output=True, text=True)
        if r.returncode != 0:
            rev = git(ROOT / 'third_party/nuttx', 'describe', '--tags', '--always')
            raise BuildError(f'{patch.relative_to(ROOT)} does not apply to third_party/nuttx '
                             f'({rev}); rebase it (doc/development.md, "NuttX patches"):\n'
                             f'{r.stderr.strip()}')
        log(f'NuttX patch {patch.name}')


def tree_stamp(cfg, fragment):
    h = hashlib.sha256()
    for f in config_inputs(cfg) + [fragment]:
        h.update(f.relative_to(ROOT).as_posix().encode() + b'\0' + f.read_bytes() + b'\0')
    h.update(config_extra(cfg))
    names = ['nuttx', 'nuttx-apps', 'sieffs']
    return {name: git(ROOT / 'third_party' / name, 'rev-parse', 'HEAD')
            for name in names} | {'config': h.hexdigest()}


def export_symlinks(include):
    """The symbolic links "make export" copies when it copies the NuttX tree's include/ with
    cp -LR -p (dereferenced), with those of the directories they lead to."""
    found = set()
    pending = [include]
    while pending:
        for path in sorted(pending.pop().rglob('*')):
            if not path.is_symlink():
                continue
            found.add(path)
            if path.is_dir() and path.resolve() not in [p.resolve() for p in pending]:
                pending.append(path)
    return sorted(found)


def check_export_symlinks(tree):
    """cp -p keeps the extended attributes of what it copies, so it lists those of every link it
    dereferences. On a file system that answers ELOOP to that for a link (seen on the container's
    virtiofs /workspace with links made before its update: every link made after is fine), "make
    export" fails with "preserving permissions for ...: Too many levels of symbolic links", as if
    the tree had a link loop. Nothing in the sources is wrong: the tree is made afresh."""
    bad = []
    for path in export_symlinks(tree / 'nuttx' / 'include'):
        try:
            os.listxattr(path, follow_symlinks=False)
        except OSError as e:
            bad.append(f'{path.relative_to(tree)}: {e.strerror}')
    if bad:
        raise BuildError(f'{len(bad)} symbolic link(s) under {tree}/nuttx/include the file '
                         f'system cannot list the attributes of, so "make export" would fail '
                         f'copying them: {bad[0]}. Build with --fresh to make the tree afresh')


def nuttx_sources(gen):
    return {
        'hal': ROOT / 'hal', 'platform': ROOT / 'platform',
        'siegsm/platform': ROOT / 'third_party/siegsm/platform',
        'siegsm/include': ROOT / 'third_party/siegsm/include',
        'siesexit/src': ROOT / 'third_party/siesexit/src',
        'siesexit/include': ROOT / 'third_party/siesexit/include',
        'sieeeprom/src': ROOT / 'third_party/sieeeprom/src',
        'sieeeprom/include': ROOT / 'third_party/sieeeprom/include',
        'siecamera/src': ROOT / 'third_party/siecamera/src',
        'siecamera/include': ROOT / 'third_party/siecamera/include',
        'os/nuttx': ROOT / 'os/nuttx', 'gen': gen,
        'bsp/lib/gen': ROOT / 'third_party/bsp/lib/gen',
    }


def fingerprint(paths):
    """Hash names and contents, including file additions and removals."""
    h = hashlib.sha256()
    for path in paths:
        h.update(os.fsencode(path) + b'\0')
        files = sorted(path.rglob('*')) if path.is_dir() else [path]
        for f in files:
            if not f.is_dir():
                h.update(os.fsencode(f.relative_to(path)) + b'\0')
                h.update(hashlib.sha256(f.read_bytes()).digest())
    return h.hexdigest()


def export_key(cfg, gen):
    compiler = shutil.which(CROSS + 'gcc')
    flags = ('CFLAGS', 'CPPFLAGS', 'CXXFLAGS', 'LDFLAGS', 'EXTRAFLAGS', 'CROSSDEV',
             'MAKEFLAGS', 'SOURCE_DATE_EPOCH', 'CPATH', 'C_INCLUDE_PATH', 'LIBRARY_PATH')
    return {'tree': tree_stamp(cfg, gen / 'defconfig.fragment'),
            'sources': fingerprint([Path(__file__), *nuttx_sources(gen).values()]),
            'compiler': fingerprint([Path(compiler)]) if compiler else None,
            'environment': {k: os.getenv(k) for k in flags}}


def export_files(tree):
    return fingerprint([tree / name for name in
                        ('tree.json', 'nuttx/.config', 'export', 'head.o', 'ld.script')])


def valid_export(tree, key):
    try:
        cached = json.loads((tree / 'export.json').read_text())
        return cached == {'inputs': key, 'outputs': export_files(tree)}
    except (OSError, ValueError):
        return False


def prepare_tree(tree, cfg, gen, fresh, logfile):
    """Makes or refreshes the NuttX build tree; returns True if it was configured afresh."""
    stamp_file = tree / 'tree.json'
    stamp = tree_stamp(cfg, gen / 'defconfig.fragment')
    if fresh or not (tree / 'nuttx/.config').exists() or not stamp_file.exists() or \
            json.loads(stamp_file.read_text()) != stamp:
        log(f'NuttX tree {tree.relative_to(ROOT)} (fresh)')
        if tree.exists():
            shutil.rmtree(tree)
        archive(ROOT / 'third_party/nuttx', tree / 'nuttx', stamp['nuttx'])
        archive(ROOT / 'third_party/nuttx-apps', tree / 'apps', stamp['nuttx-apps'])
        apply_patches(tree / 'nuttx')
        patches = ROOT / 'os/nuttx/apps-patches'
        run(['patch', '-p1', '--fuzz=0', '-i', patches / 'dropbear.patch'], cwd=tree / 'apps')
        shutil.copyfile(patches / 'fw89-keys.patch',
                        tree / 'apps/netutils/dropbear/patch/fw89-keys.patch')
        # FW89's patch 0005 makes fs/sieffs compile the driver from fs/sieffs/sieffs.
        archive(ROOT / 'third_party/sieffs', tree / 'nuttx/fs/sieffs/sieffs', stamp['sieffs'])
        # tools/version.sh reads "git describe"; the archive has no .git.
        version = git(ROOT / 'third_party/nuttx', 'describe', '--tags', '--match', 'nuttx-*')
        version = version.removeprefix('nuttx-')
        major, minor, patch = (version.split('-')[0].split('.') + ['0', '0'])[:3]
        rev = git(ROOT / 'third_party/nuttx', 'rev-parse', 'HEAD')
        (tree / 'nuttx/.version').write_text(
            f'#!/bin/bash\n\nCONFIG_VERSION_STRING="{version}"\nCONFIG_VERSION_MAJOR={major}\n'
            f'CONFIG_VERSION_MINOR={minor}\nCONFIG_VERSION_PATCH={patch}\n'
            f'CONFIG_VERSION_BUILD="{rev}"\n')
        configure = True
    else:
        check_export_symlinks(tree)
        configure = False

    if cfg.startswith('fw89'):
        rev = '54ef47adf8c99b422be6a8f694f2866e62f88b9e'
        package = tree / 'apps/netutils/dropbear' / (rev + '.zip')
        if not package.exists():
            run(['curl', '-fsSL', f'https://codeload.github.com/mkj/dropbear/zip/{rev}',
                 '-o', str(package)])
        if hashlib.sha256(package.read_bytes()).hexdigest() != \
                'baa6bf5a15d5002aae9fa2b084f5c9cd9801b8d8e3c59d09f87daba4a9f4279a':
            package.unlink()
            raise BuildError('Dropbear archive checksum mismatch')

    fw89 = tree / 'fw89'
    for dest, src in nuttx_sources(gen).items():
        manifest = {'os/nuttx': 'os', 'bsp/lib/gen': 'bsp'}.get(dest, dest)
        sync_tree(src, fw89 / dest, tree / 'sync' / manifest)
    frag = fw89 / 'os/nuttx/boards/pmb887x/configs/common/boardgen.defconfig'
    content = (gen / 'defconfig.fragment').read_bytes() + config_extra(cfg)
    if not frag.exists() or frag.read_bytes() != content:
        frag.write_bytes(content)

    if configure:
        run(['./tools/configure.sh', '-l', '-a', '../apps',
             f'../fw89/os/nuttx/boards/pmb887x/configs/{cfg}'], cwd=tree / 'nuttx',
            logfile=logfile, env=nuttx_env())
    # Revalidate cached configurations too. Common fragments can override requested options.
    options = (tree / 'nuttx/.config').read_text().splitlines()
    if cfg not in ('nsh', 'sgold-nsh', 'sgold-shell', 'sgold-shell-ram') and 'CONFIG_FS_SIEFFS=y' not in options:
        raise BuildError('CONFIG_FS_SIEFFS is not set (configs/common/data.defconfig)')
    if cfg.startswith('sgold-'):
        excluded = () if has_telephony(cfg) else ('FW89_GSM_L1',)
        if cfg not in ('sgold-full', 'sgold-full-ram'):
            excluded += ('NET', 'FS_TMPFS', 'FS_SIEFFS', 'FS_FAT')
        for option in excluded:
            if f'CONFIG_{option}=y' in options:
                raise BuildError(f'unexpected CONFIG_{option} in {cfg}')
    if configure:
        stamp_file.write_text(json.dumps(stamp, indent=1) + '\n')
    return configure


def ccache():
    """ccache's path, or None without it or with FW89_CCACHE=0. A fresh NuttX tree, a new
    export or a reconfigured CMake rebuilds every object of an image; most come out of the cache."""
    return None if os.environ.get('FW89_CCACHE') == '0' else shutil.which('ccache')


def compiler_launcher():
    """The userland's compiler launcher for CMake: ccache with paths relative to this tree, so that
    the worktrees share what they compiled (CMakeLists.txt keeps __FILE__ the same)."""
    tool = ccache()
    return f'env;CCACHE_BASEDIR={ROOT};{tool}' if tool else ''


def ccache_bin():
    """A directory whose cross compilers are ccache (its masquerade mode), for NuttX's and
    phoneME's makefiles, which call them by name; or None."""
    tool = ccache()
    if not tool:
        return None
    d = ROOT / 'build/ccache-bin'
    d.mkdir(parents=True, exist_ok=True)
    for name in ('gcc', 'g++'):
        link = d / (CROSS + name)
        if not link.is_symlink():
            try:
                link.symlink_to(tool)
            except FileExistsError:
                pass
    return d


def nuttx_env():
    env = dict(os.environ)
    # kconfiglib (olddefconfig and friends) comes from the venv.
    env['PATH'] = f'{ROOT / ".venv/bin"}{os.pathsep}{env["PATH"]}'
    if (d := ccache_bin()):
        env['PATH'] = f'{d}{os.pathsep}{env["PATH"]}'
    return env


def boardgen(board, out, image=None):
    """BOARD's files, or with an image's name the image's (one flashmap-<board>.json each), or
    with IMAGE the phone BOARD's view of it. FW89 can extend into the apps area on NewSGOLD boards."""
    which = ['--image', board] if board in SHARED_IMAGES else ['--board', board]
    if image:
        which += ['--image', image]
    if CONFIG == 'fw89':
        which.append('--image-into-apps')
    run([sys.executable, ROOT / 'tools/boardgen/boardgen.py', *which, '--out', out / 'gen'],
        logfile=out / 'boardgen.log')
    return out / 'gen'


def imei_cipher():
    """tools/imei_cipher.py: the stock's IMEI cipher from the fullflash, bundled (D124)."""
    if __package__:
        from . import imei_cipher as module
    else:
        import imei_cipher as module
    return module


def phones_of(name):
    """The phones a flash image built for NAME (a board or an image) serves."""
    return SHARED_IMAGES.get(name, [name])


def image_for(board):
    """The flash image that carries BOARD: an image's name, or the board's own."""
    return next((name for name, boards in SHARED_IMAGES.items() if board in boards), board)


def view_of(board):
    """The shared image whose view out_dir(BOARD) is in this configuration, or None."""
    image = image_for(board)
    return image if image != board and CONFIG == 'fw89' and not RAM else None


def build_nsh(board, fresh, jobs):
    out = out_dir(board)
    if board == 's66' and RAM and os.environ.get('FW89_S66_PULSE') == '1':
        out = out.with_name('s66-ram-pulse')
    out.mkdir(parents=True, exist_ok=True)
    logfile = out / 'nuttx-nsh.log'
    logfile.write_text('')
    cfg = 'sgold-nsh' if board == 's66' else 'nsh'
    if board == 's66':
        gen = out / 'gen'
        board_images.r65_files(gen, shell=False)
    else:
        gen = boardgen(board, out)
        vibra = runpy.run_path(str(Path(__file__).parent / 're' / 'vibra.py'))
        vibra['generate']([board], gen, log)
    tree = out / 'nuttx-nsh'
    run([sys.executable, ROOT / 'tools/prepare_libnor.py', gen], logfile=logfile)
    prepare_tree(tree, cfg, gen, fresh, logfile)
    log(f'NuttX make ({board} nsh)')
    run(['make', f'-j{jobs}'], cwd=tree / 'nuttx', logfile=logfile, env=nuttx_env())
    elf = out / 'nuttx-nsh.elf'
    shutil.copyfile(tree / 'nuttx/nuttx', elf)
    if RAM:
        payload = out / 'nuttx-nsh.bin'
        payload.unlink(missing_ok=True)
        run([sys.executable, ROOT / 'tools/ramboot/check_flash_writes.py', elf])
        run([sys.executable, ROOT / 'tools/ramboot/mkram.py', '--elf', elf, '--board', board,
             '--out', payload])
        return payload
    return finish_image(board, out, gen, elf, out / 'nuttx-nsh.img')


def unpack_export(tree, logfile):
    """Unpacks NuttX's export package into tree/export, keeping files whose content is unchanged
    (so CMake recompiles only what a header change touches)."""
    packages = sorted((tree / 'nuttx').glob('nuttx-export-*.tar.gz'))
    if len(packages) != 1:
        raise BuildError(f'expected one export package in {tree / "nuttx"}, found {len(packages)}')
    staging = tree / 'export-new'
    if staging.exists():
        shutil.rmtree(staging)
    with tarfile.open(packages[0]) as tar:
        tar.extractall(staging, filter='tar')
    top = next(staging.iterdir())
    sync_tree(top, tree / 'export', tree / 'sync/export')
    shutil.rmtree(staging)
    packages[0].unlink()
    export = tree / 'export'
    if not (export / 'libs/libboard.a').exists():
        raise BuildError('the export has no libboard.a (doc/development.md, caveat 2)')
    return export


def preprocess_ldscript(export, dest, slots=None):
    """The export carries the board's linker script unprocessed (it includes nuttx/config.h).
    SLOTS: where the fixed slots start in .text (tools/sdk/slots.py), None for an image without."""
    src = export / 'scripts/ld.script'
    tmp = dest.with_suffix('.new')
    run([f'{CROSS}gcc', '-E', '-P', '-x', 'c', '-nostdinc', f'-I{export / "include"}',
         *([f'-DFW89_SLOTS={slots:#x}'] if slots else []), src, '-o', tmp])
    if dest.exists() and filecmp.cmp(tmp, dest, shallow=False):
        tmp.unlink()
    else:
        tmp.replace(dest)
    return dest


def build_export(out, board, cfg, gen, fresh, jobs, logfile, incremental):
    tree = out / f'nuttx-{cfg}'
    stamp = tree / 'export.json'
    key = export_key(cfg, gen) if incremental else None
    if incremental and valid_export(tree, key):
        log(f'NuttX: reusing export ({board} {cfg})')
        return tree / 'export', tree / 'head.o', tree / 'ld.script'
    # Never accept a partially refreshed export, even if inputs later revert.
    stamp.unlink(missing_ok=True)
    prepare_tree(tree, cfg, gen, fresh, logfile)

    # The export leaves out the chip's head object and, unless the final link step ran,
    # libboard.a (doc/development.md, "make export rather than an external apps
    # directory", caveats 1 and 2), so both are built first.
    log(f'NuttX make export ({board} {cfg})')
    nuttx = tree / 'nuttx'
    run(['make', f'-j{jobs}', 'context'], cwd=nuttx, logfile=logfile, env=nuttx_env())
    run(['make', f'-j{jobs}', '-C', 'arch/arm/src', f'TOPDIR={nuttx}', 'head.o',
         'board/libboard.a'], cwd=nuttx, logfile=logfile, env=nuttx_env())
    run(['make', f'-j{jobs}', 'export'], cwd=nuttx, logfile=logfile, env=nuttx_env())
    export = unpack_export(tree, logfile)
    head = tree / 'head.o'
    if not head.exists() or not filecmp.cmp(nuttx / 'arch/arm/src/head.o', head, shallow=False):
        shutil.copyfile(nuttx / 'arch/arm/src/head.o', head)
    # Images with an apps area; the S66's boot code in .text is smaller.
    slots = None if RAM or board == 's66' else 0x4000 if board == 'sgold' else 0x10000
    ldscript = preprocess_ldscript(export, tree / 'ld.script', slots)

    if incremental:
        stamp.write_text(json.dumps({'inputs': key, 'outputs': export_files(tree)}) + '\n')
    return export, head, ldscript


def build_fw89(board, fresh, jobs):
    shell = board == 's66'
    full = board == 'sgold'
    if not shell and not (full and RAM) and TELEPHONY and not (OSMOCOM_SRC / 'libosmocore/src/core/msgb.c').exists():
        raise BuildError('no Osmocom sources: run tools/telephony/fetch_osmocom.py first')
    out = out_dir(board)
    out.mkdir(parents=True, exist_ok=True)
    if full and not RAM:
        if __package__:
            from .sgold import contract, kit, start
        else:
            from sgold import contract, kit, start
        try:
            kit.clear(out)
            (out / f'fw89-{board}.img').unlink(missing_ok=True)
        except (OSError, ValueError) as exc:
            raise BuildError(f'S66 Flasher cleanup: {exc}') from exc
        try:
            piece = start.make()  # now, not after the build: a changed Start stops it
        except (OSError, ValueError, subprocess.CalledProcessError) as exc:
            raise BuildError(str(exc)) from exc
    cfg = nuttx_config('fw89')
    if full:
        cfg = 'sgold-full-ram' if RAM else 'sgold-full'
    if shell:
        cfg = 'sgold-shell-ram' if RAM else 'sgold-shell'
    logfile = out / f'nuttx-{cfg}.log'
    logfile.write_text('')
    if os.environ.get('FW89_KIT_REV'):
        folder = 'build/docker' if os.environ.get('FW89_DOCKER_KIT') else 'build'
        log(f'tail -f {folder}/{logfile.relative_to(ROOT / "build")}')
    if shell or full:
        gen = out / 'gen'
        board_images.r65_files(gen, shell=True, full=full)
    else:
        gen = boardgen(board, out)
    if not shell:
        try:
            vibra = runpy.run_path(str(Path(__file__).parent / 're' / 'vibra.py'))
            vibra['generate'](['s66'] if full else phones_of(board), gen, log)
            patterns = runpy.run_path(str(Path(__file__).parent / 're' / 'vibra_patterns.py'))
            patterns['generate'](['s66'] if full else phones_of(board), gen, log, sgold=full, fallback=True)
            if full:
                if __package__:
                    from .sgold.audio import generate
                else:
                    from sgold.audio import generate
                source = os.environ.get('FW89_AUDIO_S66') or os.environ.get('FW89_FULLFLASH_S66')
                generate(Path(source) if source else None, gen, log)
                imei_cipher().generate(['s66'], gen)
                if __package__:
                    from .sgold.routes import generate as generate_routes
                else:
                    from sgold.routes import generate as generate_routes
                generate_routes(gen, log)
                if not RAM:
                    # The board temperature's table: without it FW89 doesn't charge (D119).
                    if __package__:
                        from .sgold.ntc import generate as generate_ntc
                    else:
                        from sgold.ntc import generate as generate_ntc
                    generate_ntc(Path(source) if source else None, gen)
                    camera = runpy.run_path(str(Path(__file__).parent / 're' / 'stock_sgold_camera.py'))
                    camera['generate'](['s66'], gen, log)
            else:
                if __package__:
                    from . import embedded_audio
                else:
                    import embedded_audio
                fallback = embedded_audio.generate(phones_of(board), gen)
                # The stock's IMEI cipher for the EEPROM fallback (doc/hw/imei.md).
                imei_cipher().generate(phones_of(board), gen)
        except (OSError, ValueError) as exc:
            raise BuildError(f'{board} embedded resources: {exc}') from exc
    if not shell and not full:
        # Every image and RAM payload boots the DSP from its own copy of the stream (D12).
        if __package__:
            from . import dsp_bundle
        else:
            import dsp_bundle
        try:
            dsp_bundle.generate(phones_of(board), gen, log, required=True, fallback=fallback)
        except (OSError, ValueError) as exc:
            raise BuildError(f'{board} DSP stream: {exc}') from exc
        if __package__:
            from . import bt_script
        else:
            import bt_script
        try:
            bt_script.generate(phones_of(board), gen, log, fallback=fallback)
        except (OSError, ValueError) as exc:
            raise BuildError(f'{board} Bluetooth start commands: {exc}') from exc
        try:
            camera = runpy.run_path(str(Path(__file__).parent / 're' / 'stock_camera.py'))
            camera['generate'](phones_of(board), gen, log, fallback=fallback)
        except (OSError, ValueError) as exc:
            raise BuildError(f'{board} camera tables: {exc}') from exc
    if full and RAM:
        run([sys.executable, ROOT / 'tools/prepare_libnor.py', gen], logfile=logfile)
    if not shell and not (full and RAM):
        # The program that writes firmware updates is data in the image (doc/updates.md).
        log(f'updater ({board})')
        run([ROOT / 'os/updater/build.sh', gen, out / 'updater', *(['sgold'] if full else [])], cwd=ROOT, logfile=logfile)
    incremental = not fresh
    export, head, ldscript = build_export(out, board, cfg, gen, fresh, jobs, logfile, incremental)

    java_args = []
    if JAVA and not shell:
        # phoneME's VM, built with its own build system into OUT/phoneme (doc/java.md), and
        # FW89's MIDP 2.0 classes (tools/java/build_midp.py, board independent) for /rom.
        log(f'phoneME CLDC VM ({board})')
        phoneme = out / 'phoneme'
        # The VM depends on the CPU only, the same for every phone of an image.
        vm_args = [sys.executable, ROOT / 'tools/java/build_phoneme.py', '--board',
                   's66' if full else phones_of(board)[0], '--nuttx-include', export / 'include']
        prebuilt = os.environ.get('FW89_PHONEME_PREBUILT')
        if prebuilt:
            # A finished output of another build of this VM (its BUILD.json must be what this
            # build would make), used in place: tools/java/build_phoneme.py.
            log(f'phoneME CLDC VM: prebuilt ({prebuilt})')
            run(vm_args + ['--check-prebuilt', prebuilt], cwd=ROOT, logfile=logfile, env=nuttx_env())
            phoneme = Path(prebuilt).resolve()
        elif incremental and phoneme.is_dir():
            # A stale local VM is a cache miss. An explicit prebuilt above must still match.
            with logfile.open('a') as output:
                check = subprocess.run(vm_args + ['--check-prebuilt', phoneme], cwd=ROOT,
                                       env=nuttx_env(), stdout=output, stderr=subprocess.STDOUT)
            if check.returncode == 0:
                log(f'phoneME CLDC VM: reusing {phoneme}')
                prebuilt = phoneme
        if prebuilt:
            # The preverifier is the same program for every VM build: build/midp20 needs it.
            host_preverify = ROOT / 'build/tools/preverify'
            if not host_preverify.exists():
                host_preverify.parent.mkdir(parents=True, exist_ok=True)
                partial = host_preverify.with_name(f'preverify.{os.getpid()}.tmp')
                shutil.copyfile(phoneme / 'bin/preverify', partial)
                partial.chmod(0o755)
                os.replace(partial, host_preverify)
        else:
            run(vm_args + ['--out', phoneme, f'-j{jobs}'], cwd=ROOT, logfile=logfile,
                env=nuttx_env())
        java_args = ['-DFW89_JAVA=ON', f'-DFW89_PHONEME={phoneme}']
        log('MIDP 2.0 classes')
        # build/midp20 is shared by every image, and check.sh builds several at once: one
        # at a time.
        (ROOT / 'build').mkdir(exist_ok=True)
        with open(ROOT / 'build/midp20.lock', 'w') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            midp = [sys.executable, ROOT / 'tools/java/build_midp.py', '--cldc',
                    phoneme / 'src/cldc/build/classes.zip']
            if incremental:
                midp.append('--incremental')
            run(midp, cwd=ROOT, logfile=logfile)

    log(f'CMake userland ({board})')
    cmake_dir = out / 'cmake'
    if fresh and cmake_dir.exists():
        shutil.rmtree(cmake_dir)
    configure = ['cmake', '-S', ROOT, '-B', cmake_dir, '-G', 'Ninja', '--log-level=WARNING',
                 f'-DCMAKE_TOOLCHAIN_FILE={ROOT / "cmake/arm-none-eabi.cmake"}',
                 '-DCMAKE_BUILD_TYPE=Firmware',
                 f'-DFW89_LAYOUT_DIR={Path(os.getenv("FW89_LAYOUT_DIR") or ROOT / "sdk/layout").resolve()}',
                 f'-DFW89_BOARD={board}', f'-DFW89_OUT={out}', f'-DNUTTX_EXPORT={export}',
                 f'-DNUTTX_HEAD_OBJ={head}', f'-DFW89_LDSCRIPT={ldscript}',
                 f'-DFW89_PYTHON={sys.executable}', f'-DFW89_TELEPHONY={"ON" if has_telephony(cfg) else "OFF"}',
                 f'-DFW89_OSMOCOM_SRC={OSMOCOM_SRC}', f'-DFW89_RAMBOOT={"ON" if RAM else "OFF"}'] + java_args
    launcher = compiler_launcher()
    configure += [f'-DCMAKE_C_COMPILER_LAUNCHER={launcher}', f'-DCMAKE_CXX_COMPILER_LAUNCHER={launcher}']
    # Ninja tracks CMake files and CONFIGURE_DEPENDS globs. The command line is ours.
    stamp = cmake_dir / 'fw89-config.json'
    cache = cmake_dir / 'CMakeCache.txt'
    key = json.dumps([str(arg) for arg in configure])
    if (not incremental or not (cmake_dir / 'build.ninja').is_file() or not cache.is_file()
            or not stamp.is_file() or stamp.read_text() != key):
        stamp.unlink(missing_ok=True)
        run(configure)
        stamp.write_text(key)
    else:
        log('CMake: using existing configuration')
    run(['cmake', '--build', cmake_dir, '--parallel', str(jobs)])

    if full and not RAM:
        elf = out / f'fw89-{board}.elf'
        payload = elf.with_suffix('.img')
        run([sys.executable, ROOT / 'tools/ramboot/check_flash_writes.py', '--s66-full', elf])
        run(['node', '--import', FW89IMG.parent / 'node_modules/tsx/dist/loader.mjs',
             FW89IMG.parent / 'src/sgold-diag.ts', elf, payload, 's66full'])
        try:
            payload.write_bytes(contract.image(piece, contract.seal(payload.read_bytes())))
        except (OSError, ValueError) as exc:
            raise BuildError(f'SGOLD image: {exc}') from exc
        stock = os.environ.get('FW89_FULLFLASH_S66')
        apps = sgold_apps(payload, default_packages(board))
        try:
            archive = kit.publish(out, payload.read_bytes(), stock, apps)
        except (OSError, ValueError) as exc:
            raise BuildError(f'S66 Flasher kit: {exc}') from exc
        log(f'portable kit: {archive}')
        if stock:
            log(f'private install and undo buffers: {archive.parent / "private"}')
        # The other layout-A phones whose owner's backup is given (FW89_FULLFLASH_<BOARD>).
        for phone in kit.flasher.BOARDS:
            backup = os.environ.get(f'FW89_FULLFLASH_{phone.upper()}')
            if phone == 's66' or not backup:
                continue
            try:
                log(f'{phone} private install and undo buffers: '
                    f'{kit.publish_private(out, payload.read_bytes(), phone, backup, apps)}')
            except (OSError, ValueError) as exc:
                raise BuildError(f'{phone} Flasher buffers: {exc}') from exc
        return payload
    if shell or full:
        elf = out / f'fw89-{board}.elf'
        if not RAM:
            payload = out / 'fw89-s66.img'
            payload.unlink(missing_ok=True)
            run([sys.executable, ROOT / 'tools/ramboot/check_flash_writes.py', '--sgold-flash', elf])
            run(['node', '--import', FW89IMG.parent / 'node_modules/tsx/dist/loader.mjs',
                 FW89IMG.parent / 'src/sgold-diag.ts', elf, payload])
            return payload
        payload = out / 'fw89-s66.bin'
        payload.unlink(missing_ok=True)
        run([sys.executable, ROOT / 'tools/ramboot/check_flash_writes.py',
             *(['--s66-ram'] if full else []), elf])
        run([sys.executable, ROOT / 'tools/ramboot/mkram.py', '--elf', elf, '--board', 's66',
             '--out', payload])
        return payload
    if RAM:
        return finish_ram(board, out, out / f'fw89-{board}.elf')
    return finish_image(board, out, gen, out / f'fw89-{board}.elf', out / f'fw89-{board}.img')


def build_bare(board):
    if board == 's66' and not RAM:
        run(['os/bare/build.sh', '132x176-bare'])
        return ROOT / 'build/132x176-bare/fw89-132x176.img'
    run(['os/bare/build.sh', *(['--ram'] if RAM else []), board])
    out = out_dir(board)
    return out / ('fw89-bare.bin' if RAM else 'fw89-bare.img')


def finish_ram(board, out, elf):
    """Checks that the ELF writes no flash but the stock FFS, then makes the boot.sh payload."""
    payload = out / f'fw89-{board}.bin'
    payload.unlink(missing_ok=True)
    run([sys.executable, ROOT / 'tools/ramboot/check_flash_writes.py', elf])
    run([sys.executable, ROOT / 'tools/check_sleep_code.py', elf])
    run([sys.executable, ROOT / 'tools/ramboot/mkram.py', '--elf', elf, '--board', board,
         '--out', payload])
    # .paged is linked just beyond the 16 MiB SDRAM. Its load bytes precede .bss.
    end = max(addr + sz for name, sz, addr in sections(elf) if 0xA8000000 <= addr < 0xA9000000)
    subprocess.run([f'{CROSS}size', str(elf)], check=True)
    log(f'{payload.relative_to(ROOT)}: {payload.stat().st_size} bytes; image and .bss end at '
        f'{end:#010x}, the heap gets the SDRAM above')
    return payload


def sections(elf):
    """(name, size, address) of every allocated section."""
    text = subprocess.run([f'{CROSS}size', '-A', '-d', str(elf)], check=True,
                          capture_output=True, text=True).stdout
    result = []
    for line in text.splitlines()[2:]:
        parts = line.split()
        if len(parts) == 3 and parts[1].isdigit() and int(parts[2]) != 0:
            result.append((parts[0], int(parts[1]), int(parts[2])))
    return result


def finish_image(board, out, gen, elf, img):
    """Checks the size against the fw region, prints the size summary and runs mkimage. An image
    several phones share gets its header from the first one's map: the regions it places are the
    same on each (tools/boardgen/emit.py, Image)."""
    flashmap = gen / ('flashmap.json' if board not in SHARED_IMAGES
                      else f'flashmap-{SHARED_IMAGES[board][0]}.json')
    fmap = json.loads(flashmap.read_text())['flash']
    fw = next(r for r in fmap['region'] if r['kind'] == 'fw')
    cmd = [FW89IMG, 'mkimage', '--flashmap', flashmap, '--elf', elf, '--out', img]
    img.unlink(missing_ok=True)
    run([sys.executable, ROOT / 'tools/check_sleep_code.py', elf])
    run(cmd)
    size = img.stat().st_size
    if size > fw['size'] and not fmap.get('image_into_apps'):
        img.unlink()
        raise BuildError(f'{img.name}: {size} bytes, larger than the fw region '
                         f'({fw["size"]} bytes at {fw["start"]:#010x})')
    if size > fw['size']:
        # The board's image_into_apps (D111): mkimage held it to the apps region after fw.
        spans = apps_image.apps_spans({'flash': fmap}, size)
        log(f'warning: {img.name}: {size} bytes, {size - fw["size"]} ({(size - fw["size"]) / 1024:.0f} KiB) '
            f'over the fw region ({fw["size"]} bytes at {fw["start"]:#010x}); the apps area starts at '
            f'{spans[0][0]:#010x}')

    used = {'SRAM': 0, 'SDRAM': 0}
    for name, sz, addr in sections(elf):
        if 0x80000 <= addr < 0x100000 or addr >= 0xFFFF0000:
            used['SRAM'] += sz
        elif 0xA8000000 <= addr < 0xB0000000:
            used['SDRAM'] += sz
    subprocess.run([f'{CROSS}size', str(elf)], check=True)
    log(f'{img.relative_to(ROOT)}: {size} bytes, {size * 100 / fw["size"]:.1f}% of the fw region; '
        f'static SDRAM {used["SDRAM"]} bytes, SRAM {used["SRAM"]} bytes')
    return img


def link(src, dest):
    """DEST as a hard link to SRC (a copy where the file system has none), replaced atomically."""
    tmp = dest.with_name(dest.name + '.new')
    tmp.unlink(missing_ok=True)
    try:
        os.link(src, tmp)
    except OSError:
        shutil.copyfile(src, tmp)
    tmp.replace(dest)


VIEW_GEN = ('flashmap.json', 'board.h', 'board.c', 'defconfig.fragment')


def publish(image, board):
    """BOARD's view of the shared IMAGE in its own OUT: fw89-<board>.img and .elf, and gen/ with
    its flashmap.json and the image's board.h and board.c. Nothing else writes that gen/: the
    per-phone builds have their own (D84)."""
    src, dest = out_dir(image), out_dir(board)
    gen = dest / 'gen'
    gen.mkdir(parents=True, exist_ok=True)
    for suffix in ('img', 'elf'):
        link(src / f'fw89-{image}.{suffix}', dest / f'fw89-{board}.{suffix}')
    link(src / 'gen' / f'flashmap-{board}.json', gen / 'flashmap.json')
    for name in VIEW_GEN[1:]:
        link(src / 'gen' / name, gen / name)
    for stale in gen.iterdir():
        if stale.name not in VIEW_GEN:
            stale.unlink()
    (dest / 'image').write_text(f'{image}\n')


def install_path(board):
    return out_dir(board) / f'FW89_{board.upper()}_From_0008.bin'


def publish_install(board):
    """The same contiguous SGOLD2 firmware as kit.py, with erased final block padding."""
    if __package__:
        from . import stock_resources as stock
    else:
        import stock_resources as stock
    out = out_dir(board)
    m = json.loads((out / 'gen/flashmap.json').read_bytes())
    img = (out / f'fw89-{board}.img').read_bytes()
    stock.check_map(board, m)
    data = stock.install_bytes(img, m)
    if not stock.embedded(img, board, m):
        log(f'{board}: no embedded audio for this phone, skipping standalone install')
        return
    path = install_path(board)
    with tempfile.TemporaryDirectory(dir=out) as stage:
        staged = Path(stage) / path.name
        staged.write_bytes(data)
        staged.chmod(0o600)
        staged.replace(path)
    log(f'install at raw offset 0x80000: {path}')


@contextlib.contextmanager
def made(name, fresh, dirs=()):
    """One build at a time of the image in out_dir(NAME), also when two phones ask for it at once.
    Yields True if it has to be built; False if it is what its sources would make now. DIRS: the
    other directories it leaves files in."""
    out = out_dir(name)
    dirs = [out, *dirs]
    lock_path = ROOT / 'build' / f'{out.name}.lock'
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    with open(lock_path, 'w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        target = [name, CONFIG, RAM]
        key = build_stamp.inputs(ROOT, target)
        if not fresh and build_stamp.current(out, key, dirs):
            log(f'{out.relative_to(ROOT)}: up to date')
            yield False
            return
        build_stamp.forget(out)
        yield True
        # A source edited meanwhile may be in the image or not.
        if build_stamp.inputs(ROOT, target) == key:
            build_stamp.save(out, key, dirs)
        else:
            log(f'{out.relative_to(ROOT)}: the sources changed during the build, the next one builds it again')


def build_image(name, fresh, jobs):
    """The flash image for NAME (a board or an image's name) and, for a shared image, each
    phone's view of it."""
    image = image_for(name) if name in BOARDS else name
    phones = phones_of(image)
    with made(image, fresh, [out_dir(b) for b in phones if b != image]) as needed:
        if not needed:
            return image_path(image, 'fw89')
        try:
            for board in phones:
                install_path(board).unlink(missing_ok=True)
            img = build_fw89(image, fresh, jobs)
            for board in phones:
                if image in SHARED_IMAGES:
                    publish(image, board)
                publish_install(board)
        except (OSError, ValueError, subprocess.CalledProcessError) as exc:
            raise BuildError(f'{image} install image: {exc}') from exc
        return img


def build_sets(a):
    """The images of the sets named (tools/targets.py), several at once, each by a run of its own
    with its output in build/build-<image>.log."""
    if a.config != 'fw89' or a.ram:
        raise BuildError('--ram and --config are for one image (--board), not for sets')
    phones = tuple(dict.fromkeys(a.board or targets.MAIN + ('s66',)))
    try:
        wanted = targets.chosen(a.sets, phones)
    except ValueError as exc:
        raise BuildError(str(exc)) from exc
    cpus = os.cpu_count() or 4
    workers = max(1, min(a.parallel or cpus // 2, len(wanted)))
    # Twice each one's share of the cores: a build often waits or runs one step (phoneME, the link).
    jobs = max(1, -(-2 * a.jobs // workers))

    def one(t):
        name = '-'.join(t.output)
        path = ROOT / 'build' / f'build-{name}.log'
        t0 = time.monotonic()
        with open(path, 'w') as out:
            rc = subprocess.run([sys.executable, __file__, 'build', *t.args, '-j', str(jobs),
                                 *(['--fresh'] if a.fresh else [])], stdout=out, stderr=subprocess.STDOUT).returncode
        current = ': up to date' in path.read_text(errors='replace')
        log(f'{name}: ' + (f'FAIL, see {path.relative_to(ROOT)}' if rc else 'up to date' if current
                           else f'built in {time.monotonic() - t0:.0f} s'))
        return name if rc else None

    (ROOT / 'build').mkdir(exist_ok=True)
    log(f'{len(wanted)} images, {workers} at once')
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        failed = [name for name in pool.map(one, wanted) if name]
    if failed:
        raise BuildError(f'{len(failed)} of {len(wanted)} images failed: {", ".join(failed)}')


def cmd_build(a):
    if a.sets:
        return build_sets(a)
    done = set()
    for board in a.board:
        t0 = time.monotonic()
        if board == 'sgold' and a.config != 'fw89':
            raise BuildError('sgold requires the fw89 configuration')
        if board == 's66' and a.config == 'nsh' and not RAM:
            raise BuildError('S66: use --config bare or --ram')
        if board in SHARED_IMAGES and (a.config != 'fw89' or RAM):
            raise BuildError(f'{board} is a flash image; nsh, bare and --ram build per phone '
                             f'({", ".join(SHARED_IMAGES[board])})')
        if a.config == 'nsh':
            # The pulse diagnostic goes to a directory of its own.
            with made(board, a.fresh or 'FW89_S66_PULSE' in os.environ) as needed:
                if needed:
                    build_nsh(board, a.fresh, a.jobs)
        elif a.config == 'bare':
            build_bare(board)
        elif RAM or board in ('s66', 'sgold'):
            with made(board, a.fresh) as needed:
                if needed:
                    build_fw89(board, a.fresh, a.jobs)
        else:
            image = image_for(board) if board in BOARDS else board
            if image in done:
                continue
            done.add(image)
            build_image(image, a.fresh, a.jobs)
        log(f'{board} done in {time.monotonic() - t0:.0f} s')


def base_for(board, given):
    base = given or os.environ.get(f'FW89_FULLFLASH_{board.upper()}')
    if not base:
        raise BuildError(f'set FW89_FULLFLASH_{board.upper()} or pass --base')
    return Path(base).resolve()


def data_geometry(board):
    """The data region's block size and count from boardgen's flashmap.json."""
    out = out_dir(board)
    if not (out / 'gen/flashmap.json').exists():
        out.mkdir(parents=True, exist_ok=True)
        boardgen(board, out, view_of(board))
    gen = out / 'gen'
    flash = json.loads((gen / 'flashmap.json').read_text())['flash']
    data = next(r for r in flash['region'] if r['kind'] == 'data')
    return flash['block'], data['size'] // flash['block']


def build_mksieffs():
    """Builds tools/mksieffs: the sieffs driver's image tool (third_party/sieffs/tools)."""
    import hosttool
    return hosttool.build(MKSIEFFS, MKSIEFFS_DEPS, [
        'cc', '-std=c17', '-O2', '-Wall', '-Wextra', '-Wno-unused-parameter', '-D_DEFAULT_SOURCE',
        '-I', ROOT / 'third_party/sieffs/include', '-I', ROOT / 'third_party/sieffs/src',
        *MKSIEFFS_SRC])


def make_data_image(board, src, dest):
    """A sieffs volume of the data region, with SRC's tree: what fw89_data.c mounts
    (configs/common/data.defconfig)."""
    block, count = data_geometry(board)
    return write_data_image(dest, block, count, DATA_LAYOUT[board], src)


def write_data_image(dest, block, count, layout, src):
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(b'\xff' * (block * count))
    tool = build_mksieffs()
    args = [tool, dest, '0', block, count, layout.upper(), 'FFS_0', '2048']
    run([*args, 'format'] + (['tree', src] if src else []))
    log(f'{dest}: {dest.stat().st_size} bytes, sieffs {count} blocks of {block >> 10} KiB'
        f'{f" from {src}" if src else ""}')
    return dest


def empty_data_image(board, flashmap=None):
    """An empty sieffs volume of BOARD's data region, the one FW89's format writes on an erased
    region, so that a first boot mounts it instead of formatting (D134): one file per layout
    and geometry, build/data-empty/<layout>-<blocks>x<KiB>k.img, made once (check.sh's
    emu_prepare) and reused while mksieffs stays. FLASHMAP is the image's flashmap.json; without
    it, boardgen writes one of its own under build/data-empty, beside any build of the image."""
    if flashmap is None:
        out = DATA_EMPTY / board
        out.mkdir(parents=True, exist_ok=True)
        flashmap = boardgen(board, out, view_of(board)) / 'flashmap.json'
    flash = json.loads(Path(flashmap).read_text())['flash']
    block = flash['block']
    count = next(r for r in flash['region'] if r['kind'] == 'data')['size'] // block
    layout = DATA_LAYOUT[board]
    dest = DATA_EMPTY / f'{layout}-{count}x{block >> 10}k.img'
    tool = build_mksieffs()
    if dest.exists() and dest.stat().st_size == block * count and \
            dest.stat().st_mtime >= tool.stat().st_mtime:
        return dest
    tmp = dest.with_name(f'{dest.stem}.{os.getpid()}.tmp')
    write_data_image(tmp, block, count, layout, None)
    tmp.replace(dest)
    return dest


def empty_data_args(board, flashmap):
    """fw89img build-flash's --data-image with BOARD's empty /data (empty_data_image()), for
    the emulator tests that call it themselves; FLASHMAP is the image's flashmap.json."""
    return ['--data-image', str(empty_data_image(board, flashmap))]


def default_packages(board):
    """The image's default packages (D131): its apps built as packages, those OUT/packages lists
    (.elf, .so, and .pkg89) of the image that carries BOARD, preinstalled by
    the flasher."""
    out = out_dir(image_for(board) if board in BOARDS else board)
    try:
        return image_files.default_packages(out / 'packages')
    except ValueError as e:
        raise BuildError(e) from e


def check_outputs(outputs, inputs):
    """image_files.check_outputs() as a BuildError."""
    try:
        image_files.check_outputs(outputs, inputs)
    except ValueError as e:
        raise BuildError(e) from e


def apps_files(flashmap, img, pattern):
    """The apps-area files write_apps_image() makes for the core image IMG."""
    spans = apps_image.apps_spans(flashmap, img.stat().st_size)
    return [apps_image.file_name(pattern, n, s, flashmap['flash']['base'])
            for n, (s, _) in enumerate(apps_image.apps_runs(spans), 1)]


def make_flash(board, config, base, data_dir=None, flash=None,
               also=(), install_out=None, apps_out=None, packages=(),
               package_shift=0, blank_data=False):
    out = out_dir(board)
    img = image_path(board, config)
    if not img.exists():
        raise BuildError(f'{img.relative_to(ROOT)} does not exist; run fw89.py build first')
    if flash is None:
        flash = out / ('flash.bin' if config == 'fw89' else f'flash-{config}.bin')
        data_img = out / 'data.img'
    else:
        flash = Path(flash).resolve()
        flash.parent.mkdir(parents=True, exist_ok=True)
        data_img = flash.with_name(f'{flash.stem}-data.img')
    outputs = [flash, install_out]
    if data_dir:
        outputs.append(data_img)
    if apps_out or packages:
        fmap = json.loads((out / 'gen/flashmap.json').read_text())
        pattern = str(Path(apps_out).resolve()) if apps_out else str(flash.with_name(f'{flash.stem}-apps{{n}}.bin'))
        outputs += apps_files(fmap, img, pattern)
    check_outputs(outputs,
                  [base, img, data_dir, *packages, *(ROOT / other.partition('=')[2] for other in also)])
    data = []
    if data_dir:
        data = ['--data-image', make_data_image(board, Path(data_dir), data_img)]
    elif not blank_data:
        data = ['--data-image', empty_data_image(board, out / 'gen/flashmap.json')]
    extra = [x for other in also for x in ('--also', other)]
    if install_out:
        extra += ['--install-out', Path(install_out).resolve()]
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base', base,
         '--image', img, '--out', flash] + data + extra)
    log(f'{flash.relative_to(ROOT) if flash.is_relative_to(ROOT) else flash}')
    if apps_out or packages:
        files = write_apps_image(fmap, img, pattern, flash.read_bytes(), packages, package_shift)
        if packages:
            # The emulator's flash gets the packages too: each apps file written at its start.
            whole = bytearray(flash.read_bytes())
            for start, data, _ in files:
                at = start - fmap['flash']['base']
                whole[at:at + len(data)] = data
            flash.write_bytes(whole)
    return flash


SGOLD_APPS_START = 0xA1000000


def sgold_apps(image, packages):
    """The apps area of layout A (S66, D114: 1000000-1800000) with PACKAGES preinstalled for the
    image's core, as bytes."""
    sys.path.insert(0, str(ROOT / 'tools/appstore'))
    import appstore
    start, size, block = SGOLD_APPS_START, 0x800000, 0x20000
    elf = image.with_suffix('.elf')
    version = re.search(r'FW89_SDK_VERSION_MAJOR (\d+).*?FW89_SDK_VERSION_MINOR (\d+)',
                        (ROOT / 'sdk/include/fw89/version.h').read_text(), re.S)
    core = appstore.core_description(elf, f'{version[1]}.{version[2]}')
    data = bytearray(b'\xff' * size)
    if packages:
        print(appstore.install(data, start, [(start, size, block, False)], core,
                               [Path(p).resolve() for p in packages], managed=True), end='')
    return bytes(data)


# What a running SGOLD phone has no memory to install (doc/apps-store.md).
SGOLD_APPS_B_PACKAGES = ('agave', 'ffmpeg')


def sgold_apps_b(image, packages, first):
    """The part of layouts B's apps area behind the firmware (E00000-1200000) with PACKAGES, up to
    the last sector in use. FIRST is above any number a phone gave its own records, so that these
    packages win over older copies in the other parts, which the file doesn't write."""
    sys.path.insert(0, str(ROOT / 'tools/appstore'))
    import appstore
    lo, hi = board_images.SGOLD_APPS['b88'][-1]
    block, start = 0x20000, 0xA0000000 + lo
    version = re.search(r'FW89_SDK_VERSION_MAJOR (\d+).*?FW89_SDK_VERSION_MINOR (\d+)',
                        (ROOT / 'sdk/include/fw89/version.h').read_text(), re.S)
    core = appstore.core_description(image.with_suffix('.elf'), f'{version[1]}.{version[2]}')
    data = bytearray(b'\xff' * (hi - lo))
    print(appstore.install(data, start, [(start, hi - lo, block, False)], core,
                           [Path(p).resolve() for p in packages], first=first, managed=True), end='')
    used = len(data.rstrip(b'\xff'))
    return bytes(data[:-(-used // block) * block])


def write_sgold_apps(image, flash_path, pattern, packages):
    """sgold_apps() written into the emulator flash FLASH_PATH and, with PATTERN, to an apps file
    for the Flasher ({from}: its flash offset in 64 KiB)."""
    data, start = sgold_apps(image, packages), SGOLD_APPS_START
    size = len(data)
    flash = bytearray(flash_path.read_bytes())
    flash[start - 0xA0000000:start - 0xA0000000 + size] = data
    flash_path.write_bytes(bytes(flash))
    if pattern:
        path = Path(apps_image.file_name(pattern, 1, start))
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        log(f'{path}: {size} bytes to write at {start:#010x} (flash offset {start - 0xA0000000:#x})')


def write_apps_image(flashmap, img, pattern, flash, packages=(), shift=0):
    """The apps-area files (tools/apps_image.py) beside the core image IMG, one per contiguous
    run of the apps area, named by PATTERN ({n}, {from}: apps_image.file_name; without {n} a
    second run is an error), with PACKAGES preinstalled for IMG's core. Returns
    [(start, bytes, path)]."""
    base = flashmap['flash']['base']
    spans = apps_image.apps_spans(flashmap, img.stat().st_size)
    core = None
    if packages:
        sys.path.insert(0, str(ROOT / 'tools/appstore'))
        import appstore
        elf = img.with_suffix('.elf')
        if not elf.is_file():
            raise BuildError(f'{elf}: the core ELF is needed to install packages')
        version = re.search(r'FW89_SDK_VERSION_MAJOR (\d+).*?FW89_SDK_VERSION_MINOR (\d+)',
                            (ROOT / 'sdk/include/fw89/version.h').read_text(), re.S)
        core = appstore.core_description(elf, f'{version[1]}.{version[2]}')
    runs = apps_image.apps_runs(spans)
    if len(runs) > 1 and '{n}' not in pattern:
        raise BuildError(f'{pattern}: the apps area is {len(runs)} files, name them with {{n}}')

    def out(n, start):
        path = Path(apps_image.file_name(pattern, n, start, base))
        path.parent.mkdir(parents=True, exist_ok=True)
        return path
    files = apps_image.apps_area_image(
        spans, out, [Path(p).resolve() for p in packages], flash=flash, flash_base=base,
        core=core, partition=apps_image.PARTITION.get(flashmap['board']),
        block=flashmap['flash']['block'], shift=shift, least=flashmap['flash']['apps_min'])
    for start, data, path in files:
        log(f'{path}: {len(data)} bytes to write at {start:#010x} (flash offset {start - base:#x}, '
            f'to {start + len(data) - 1:#010x})')
    return files


def default_apps_b(image, packages):
    chosen = [p for p in packages if Path(p).stem in SGOLD_APPS_B_PACKAGES]
    if len(chosen) != len(SGOLD_APPS_B_PACKAGES):
        raise BuildError(f'--apps-b-out needs the packages {", ".join(SGOLD_APPS_B_PACKAGES)}')
    return sgold_apps_b(image, chosen, int(time.time()) // 60)


def cmd_apps(a):
    """Package the installed image's apps without constructing an emulator flash."""
    board = a.board
    image = 'sgold' if board == 's66' else image_for(board)
    img = image_path(image, 'fw89')
    packages = default_packages(image)
    try:
        data = img.read_bytes()
        inputs = [img, img.with_suffix('.elf'), *packages]
        if board == 's66':
            from sgold.full import validate_image
            validate_image(data)
            target = Path(apps_image.file_name(a.apps_out, 1, SGOLD_APPS_START))
            check_outputs([target, a.apps_b_out], inputs)
            check_outputs([a.apps_b_out], [target])
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(sgold_apps(img, packages))
            if a.apps_b_out:
                a.apps_b_out.parent.mkdir(parents=True, exist_ok=True)
                a.apps_b_out.write_bytes(default_apps_b(img, packages))
            return
        if a.apps_b_out:
            raise BuildError('--apps-b-out is for SGOLD only')
        import stock_resources as stock
        maps = {}
        for phone in phones_of(image):
            path = out_dir(phone) / 'gen/flashmap.json'
            inputs.append(path)
            m = json.loads(path.read_bytes())
            stock.check_map(phone, m)
            stock.check_image(data, m)
            if not stock.embedded(data, phone, m):
                raise BuildError(f'{image}: missing embedded resources for {phone}')
            maps[phone] = m
        fmap = maps[board]
        check_outputs(apps_files(fmap, img, a.apps_out), inputs)
        write_apps_image(fmap, img, a.apps_out, None, packages)
    except (OSError, ValueError) as exc:
        raise BuildError(f'{image}: {exc}') from exc


def cmd_flash(a):
    if a.apps_b_out and a.board != ['s66']:
        raise BuildError('--apps-b-out requires --board s66')
    if (a.out or a.also or a.install_out or a.apps_out) and len(a.board) != 1:
        raise BuildError('--out, --also, --install-out and --apps-out take one --board')
    if 's66' in a.board and (a.config != 'fw89' or a.data_dir or a.blank_data):
        raise BuildError('S66 fullflash requires fw89 and preserves stock data')
    for board in a.board:
        if board == 's66':
            out = out_dir('sgold')
            image = out / 'fw89-sgold.img'
            if not image.is_file():
                raise BuildError('S66: run fw89.py build --board sgold first')
            target = (a.out or out / 'flash.bin').resolve()
            base = base_for(board, a.base)
            packages = [*(a.package or ()),
                        *([] if a.no_default_packages else default_packages('sgold'))]
            apps = apps_image.file_name(a.apps_out, 1, SGOLD_APPS_START) if a.apps_out else None
            check_outputs([target, apps, a.apps_b_out], [base, image, *packages])
            check_outputs([apps], [target])
            check_outputs([a.apps_b_out], [target, apps])
            target.parent.mkdir(parents=True, exist_ok=True)
            run([sys.executable, ROOT / 'tools/sgold/full.py', '--board', board,
                 '--base', base, '--image', image, '--out', target])
            log(f'{target}')
            if a.apps_out or packages:
                write_sgold_apps(image, target, a.apps_out, packages)
            if a.apps_b_out:
                a.apps_b_out.parent.mkdir(parents=True, exist_ok=True)
                a.apps_b_out.write_bytes(default_apps_b(image, packages))
            continue
        packages = [*(a.package or ()),
                    *([] if a.no_default_packages or a.config != 'fw89'
                      else default_packages(board))]
        make_flash(board, a.config, base_for(board, a.base),
                   a.data_dir, a.out,
                   a.also or (), a.install_out, a.apps_out, packages, a.package_shift,
                   a.blank_data)


def cmd_mkdata(a):
    if a.empty:
        log(f'{empty_data_image(a.board)}')
        return
    if not a.out:
        raise BuildError('mkdata: --out FILE, or --empty')
    check_outputs([a.out], [a.dir])
    make_data_image(a.board, Path(a.dir) if a.dir else None, Path(a.out).resolve())


def cmd_run(a):
    board = a.board
    base = base_for(board, a.base)
    if not a.no_build:
        if a.config == 'nsh':
            build_nsh(board, False, a.jobs)
        else:
            build_image(board, False, a.jobs)
    flash = make_flash(board, a.config, base, a.data_dir,
                       blank_data=a.blank_data,
                       packages=[] if a.config != 'fw89' else default_packages(board))
    name = a.name or f'{ROOT.name}-run-{board}'
    emu = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    extra = a.qemu[1:] if a.qemu[:1] == ['--'] else a.qemu
    run(emu + ['start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial'] +
        (['--sdcard', a.sdcard] if a.sdcard else []) +
        (['--', *extra] if extra else []))
    serial = ROOT / 'build/run' / name / 'serial.log'
    log(f'instance {name}; serial console follows (Ctrl-C ends'
        f'{"" if a.seconds is None else f", or after {a.seconds:g} s"})')
    pos, t0 = 0, time.monotonic()
    try:
        while a.seconds is None or time.monotonic() - t0 < a.seconds:
            if serial.exists():
                with open(serial, 'rb') as f:
                    f.seek(pos)
                    data = f.read()
                pos += len(data)
                sys.stdout.write(data.decode(errors='replace').replace('\r\n', '\n'))
                sys.stdout.flush()
            time.sleep(0.2)
    except KeyboardInterrupt:
        pass
    finally:
        if a.keep:
            log(f'left running; stop with: tools/emu/emu.py stop {name}')
        else:
            subprocess.run(emu + ['stop', name], cwd=ROOT)


def cmd_clean(a):
    for board in a.board:
        out = out_dir(board)
        if out.exists():
            log(f'removing {out.relative_to(ROOT)}')
            shutil.rmtree(out)


def use_venv_python():
    """The tools this script runs with its own Python need tools/requirements.txt, which is in
    the tree's venv (.venv, made by scripts/setup-toolchain.sh). Started with a Python that lacks
    fontTools while the venv has it, the script starts itself again with the venv's."""
    # Not resolved: the venv's python is a link to the system's.
    venv = ROOT / '.venv/bin/python'
    current = Path(os.path.abspath(sys.executable))
    if not venv.exists() or current == venv:
        return
    has = [subprocess.run([str(p), '-c', 'import fontTools.ttLib'], capture_output=True).returncode == 0
           for p in (current, venv)]
    if not has[0] and has[1]:
        print(f'fw89: {current} has no fontTools; running again with {venv}', flush=True)
        os.execv(str(venv), [str(venv), *sys.argv])


def main():
    global VERBOSE, TELEPHONY, JAVA, CONFIG, RAM
    use_venv_python()
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                formatter_class=argparse.RawDescriptionHelpFormatter,
                                epilog='\n'.join(__doc__.splitlines()[2:]))
    sub = p.add_subparsers(dest='cmd', required=True)

    def common(sp, multi_board=True, config=True, images=False, extra_boards=()):
        if multi_board:
            choices = BOARDS + (tuple(SHARED_IMAGES) + ('s66', 'sgold') if images else extra_boards)
            sp.add_argument('--board', choices=choices, action='append',
                            help=', '.join(choices) + ' (repeatable; default: ' + ', '.join(BOARDS) + ')')
        else:
            sp.add_argument('--board', choices=BOARDS, required=True)
        # The pinned siegsm emulator tests pass this on build, flash and run.
        sp.add_argument('--debug', action='store_true', help=argparse.SUPPRESS)
        if config:
            sp.add_argument('--config', choices=CONFIGS, default='fw89',
                            help='fw89 (default) or nsh (NuttX with NSH, for bring-up)')
        sp.add_argument('-j', '--jobs', type=int, default=os.getenv('FW89_BUILD_JOBS', os.cpu_count() or 4))
        sp.add_argument('-v', '--verbose', action='store_true', help='show every command\'s output')

    sp = sub.add_parser('build', help='build the image')
    sp.add_argument('sets', nargs='*', metavar='SET',
                    help=f'every image of a set, several at once: {", ".join(targets.SETS)} or all '
                    '(of all phones, or of those of --board)')
    common(sp, images=True)
    sp.add_argument('--parallel', type=int, help='images at once with SET (default: half the cores)')
    sp.add_argument('--fresh', action='store_true',
                    help='build everything again: a new NuttX tree, VM and CMake directory')
    sp.add_argument('--ram', action='store_true',
                    help='RAM-boot payload for the bsp\'s boot.sh (doc/ramboot.md)')
    sp.set_defaults(func=cmd_build)

    sp = sub.add_parser('apps', help='package the default apps without a fullflash')
    sp.add_argument('--board', required=True, choices=BOARDS + ('s66',))
    sp.add_argument('--apps-out', required=True, metavar='PATTERN')
    sp.add_argument('--apps-b-out', type=Path, metavar='FILE')
    sp.set_defaults(func=cmd_apps)

    sp = sub.add_parser('flash', help='make an emulator flash from FW89_FULLFLASH_<BOARD>')
    common(sp, extra_boards=('s66',))
    sp.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    sp.add_argument('--data-dir', metavar='DIR', help='pre-load /data with the files in DIR')
    sp.add_argument('--blank-data', action='store_true',
                    help='leave the data region erased: the phone formats /data on first boot '
                    '(default: an empty volume, build/data-empty)')
    sp.add_argument('--no-samples', action='store_true', help=argparse.SUPPRESS)
    sp.add_argument('--also', action='append', metavar='BOARD=FULLFLASH',
                    help="another phone of the image and its backup, checked so that the install file serves both")
    sp.add_argument('--install-out', metavar='FILE',
                    help='also write the install file (fw and the erased apps area, one run), one for every phone given')
    sp.add_argument('--apps-out', metavar='PATTERN',
                    help='also write the apps-area files (D111), one per contiguous apps run and nothing '
                    'else: {n} is the file\'s number from 1, {from} its flash offset in 64 KiB (hex)')
    sp.add_argument('--package', action='append', metavar='FILE',
                    help='install this .elf, .so or .pkg89 into the apps area (D111), as the kit can')
    sp.add_argument('--no-default-packages', action='store_true',
                    help="leave out the image's default packages (OUT/packages, D131)")
    sp.add_argument('--apps-b-out', type=Path, metavar='FILE',
                    help="s66: also write the apps file of the SGOLD phones with a layout B, Agave and "
                         'FFmpeg behind the firmware (doc/sgold-install.md)')
    sp.add_argument('--package-shift', type=lambda v: int(v, 0), default=0, help=argparse.SUPPRESS)
    sp.add_argument('--out', type=Path, metavar='FILE',
                    help='the flash (default OUT/flash.bin); its data image and staging '
                    'directory are named after it')
    sp.set_defaults(func=cmd_flash)

    sp = sub.add_parser('run', help='build, flash and boot in the emulator, printing the console')
    common(sp, multi_board=False)
    sp.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    sp.add_argument('--name', help='emulator instance (default: <tree>-run-<board>)')
    sp.add_argument('--seconds', type=float, help='stop after S seconds (default: at Ctrl-C)')
    sp.add_argument('--keep', action='store_true', help='leave the instance running')
    sp.add_argument('--no-build', action='store_true', help='use the existing image')
    sp.add_argument('--sdcard', metavar='DIR|IMG',
                    help='memory card: a directory, or a FAT image (copied, the original is kept)')
    sp.add_argument('--data-dir', metavar='DIR', help='pre-load /data with the files in DIR')
    sp.add_argument('--blank-data', action='store_true',
                    help='leave the data region erased: the phone formats /data on first boot '
                    '(default: an empty volume, build/data-empty)')
    sp.add_argument('--no-samples', action='store_true', help=argparse.SUPPRESS)
    sp.add_argument('qemu', nargs=argparse.REMAINDER, help='-- and arguments for QEMU')
    sp.set_defaults(func=cmd_run)

    sp = sub.add_parser('mkdata', help='make a sieffs image of the data region (mksieffs)')
    common(sp, multi_board=False, config=False)
    sp.add_argument('--out', help='image file (required unless --empty)')
    sp.add_argument('--empty', action='store_true',
                    help='make or refresh the empty /data that flash uses (build/data-empty)')
    sp.add_argument('--dir', help='directory whose files the image holds (default: none)')
    sp.set_defaults(func=cmd_mkdata)

    sp = sub.add_parser('clean', help='remove build/<board>')
    sp.add_argument('--board', choices=BOARDS + tuple(SHARED_IMAGES), action='append')
    sp.set_defaults(func=cmd_clean)

    a = p.parse_args()
    VERBOSE = getattr(a, 'verbose', False)
    RAM = getattr(a, 'ram', False)
    # Every build of FW89's userland, flash image or RAM payload, has every feature (D66); NuttX's
    # own image (nsh) and the bare first light have none of it.
    CONFIG = getattr(a, 'config', 'fw89')
    JAVA = TELEPHONY = CONFIG == 'fw89'
    if getattr(a, 'config', 'fw89') == 'bare' and a.cmd != 'build':
        sys.exit('fw89: error: --config bare is only built (os/bare/build.sh)')
    if RAM and getattr(a, 'config', 'fw89') == 'nsh':
        if a.cmd != 'build' or a.board != ['s66']:
            sys.exit('fw89: error: --config nsh --ram is only available for --board s66')
    if a.cmd != 'run' and not a.board and not getattr(a, 'sets', None):
        a.board = list(BOARDS)
        if a.cmd == 'build' and CONFIG == 'fw89' and not RAM:
            a.board.append('sgold')
    # scripts/check.sh builds what its emulator tests share before they run in parallel.
    if os.environ.get('FW89_CHECK_PARALLEL') and (
            a.cmd in ('build', 'clean') or (a.cmd == 'run' and not a.no_build) or
            (a.cmd == 'flash' and not a.out)):
        sys.exit(f'fw89: error: no "{a.cmd}" while check.sh\'s emulator tests run '
                 '(FW89_CHECK_PARALLEL): its outputs are shared. Give the test --no-build (and '
                 'flash --out FILE) and build in emu_prepare (scripts/check.sh)')
    try:
        a.func(a)
    except BuildError as e:
        sys.exit(f'fw89: error: {e}')


if __name__ == '__main__':
    main()
