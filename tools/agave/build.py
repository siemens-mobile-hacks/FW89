#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Builds Agave, the web browser (third_party/fw89-agave, doc/browser.md), for an image's packages.

  build.py --sdk OUT/sdk --out OUT/packages/obj/agave/agave.elf
  build.py --fetch

Agave's own Makefile does the work in a copy, build/agave/tree. One build serves every image, since
a module takes the phone's functions by name: it is made again only when something it is made from
changes (inputs()), and an image that lacks a function it calls is refused.

Its engine's source archive is downloaded once to build/agave-source, which worktrees share; Agave's
tools/prepare.sh names it and its SHA-256. --fetch does only that. AGAVE_ARCHIVE names a copy of it
instead, for a build without a network. AGAVE_SOURCE, a changed tree of the engine's sources, is for
those who want to change the LGPL parts; with it everything is always built again.
"""
import argparse
import fcntl
import hashlib
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'third_party/fw89-agave'
WORK = ROOT / 'build/agave'
CACHE = ROOT / 'build/agave-source'
NOTICES = ROOT / 'tools/licenses/agave'
TOOLS = ROOT / 'tools/sdk'
CROSS = 'arm-none-eabi-'
# What the images' configurations differ in without changing anything a module sees. An option that
# isn't here and differs only costs a new build.
IMAGE_OPTIONS = re.compile(
    r'#define CONFIG_(BASE_DEFCONFIG|FW89_(BOARD|PANEL_\w+|RAMBOOT|PAGING_\w+)|DEBUG_\w+|NDEBUG|'
    r'ASSERTIONS_\w+|STACKCHECK_MARGIN|SCHED_CPULOAD_\w+|CPULOAD_\w+)\b')
# The separate notices for this package, and where the engine's archive has them.
ENGINE_NOTICES = {'Agave.LICENSE': 'src/LICENSE', 'Picasso.LICENSE': 'picasso/LICENSE',
                  'QuickJS.LICENSE': 'quickjs-2024-01-13/LICENSE', 'curl.COPYING': 'curl/COPYING'}
sys.path.insert(0, str(TOOLS))
import elf32  # noqa: E402


class Error(Exception):
    pass


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def archive():
    """The engine's source archive, downloaded if need be."""
    if os.environ.get('AGAVE_ARCHIVE'):
        path = Path(os.environ['AGAVE_ARCHIVE']).resolve()
        if not path.is_file():
            raise Error(f'AGAVE_ARCHIVE={path}: no such file')
        return path
    script = (SOURCE / 'tools/prepare.sh').read_text()
    rev = re.search(r'^rev=([0-9a-f]{40})$', script, re.M)
    url = re.search(r'https://[^"\s]*\$rev', script)
    digest = re.search(r"echo '([0-9a-f]{64})  agave\.tar\.gz'", script)
    if not (rev and url and digest):
        raise Error(f'{SOURCE}/tools/prepare.sh no longer names its archive as expected')
    url, digest = url[0].replace('$rev', rev[1]), digest[1]
    path = CACHE / f'agave-{rev[1]}.tar.gz'
    if path.is_file() and sha256(path) == digest:
        return path
    CACHE.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(f'{path.name}.{os.getpid()}.tmp')
    try:
        print(f'agave: downloading {url}', flush=True)
        if subprocess.run(['curl', '-fsSL', '--retry', '2', url, '-o', tmp]).returncode:
            raise Error(f"can't download the browser engine's sources, {url}. Without a network, put "
                        f'that file at {path} or set AGAVE_ARCHIVE to it.')
        if sha256(tmp) != digest:
            raise Error(f"{url} isn't the archive Agave was made with: its SHA-256 differs from {digest}")
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)
    return path


def sources():
    """Agave's files for a build, not what someone's own build or tests left beside them."""
    return [SOURCE / 'Makefile', *sorted(p for d in ('src', 'tools') for p in (SOURCE / d).rglob('*')
                                         if p.is_file() and '__pycache__' not in p.parts)]


def headers(include):
    """{name: bytes} of an SDK's headers, as they are for every image."""
    out = {}
    for path in sorted(Path(include).rglob('*')):
        if path.is_file():
            out[str(path.relative_to(include))] = path.read_bytes()
    lines = out['nuttx/config.h'].decode().splitlines()
    kept = [line for line in lines if not IMAGE_OPTIONS.match(line)]
    kept = ['#define CONFIG_MM_REGIONS 1' if line.startswith('#define CONFIG_MM_REGIONS ') else line
            for line in kept]
    out['nuttx/config.h'] = '\n'.join([*kept, '#define CONFIG_NDEBUG 1', '']).encode()
    return out


def exports(sdk):
    lines = (sdk / 'exports.txt').read_text().splitlines()
    return lines[0], set(lines[1:])


def inputs(sdk, include):
    """A digest of all that the module is made from."""
    h = hashlib.sha256()

    def add(name, data):
        h.update(f'{name}\0{len(data)}\0'.encode() + data)
    for path in [*sources(), *sorted((ROOT / 'third_party/zlib').glob('*.[ch]')),
                 *(TOOLS / n for n in ('fw89pkg.py', 'elf32.py', 'layout.py')),
                 ROOT / 'sdk/elf/module.ld', Path(__file__)]:
        add(str(path.relative_to(ROOT)), path.read_bytes())
    for name, data in include.items():
        add(name, data)
    add('sdk.json', re.sub(r'"image": "[^"]*"', '', (sdk / 'sdk.json').read_text()).encode())
    add('core', exports(sdk)[0].encode())
    add('compiler', subprocess.run([f'{CROSS}g++', '--version'], check=True,
                                   capture_output=True).stdout)
    return h.hexdigest()


def environment(tar):
    env = dict(os.environ, AGAVE_ARCHIVE=str(tar))
    path = [str(Path(sys.executable).parent), env['PATH']]
    if os.environ.get('FW89_CCACHE') != '0' and (ROOT / 'build/ccache-bin').is_dir():
        path.insert(0, str(ROOT / 'build/ccache-bin'))
    env['PATH'] = os.pathsep.join(path)
    # An outer make's job server and options aren't for this one.
    for name in ('MAKEFLAGS', 'MFLAGS', 'MAKELEVEL'):
        env.pop(name, None)
    return env


def make(sdk, include, log):
    """Agave's own build in a copy of its files, against a copy of the SDK."""
    tree, own = WORK / 'tree', WORK / 'sdk'
    for d in (tree, own):
        shutil.rmtree(d, ignore_errors=True)
    for path in sources():
        dest = tree / path.relative_to(SOURCE)
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, dest)
    for name, data in include.items():
        dest = own / 'include' / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
    for name in ('sdk.json', 'exports.txt', 'exports-firmware.txt'):
        shutil.copyfile(sdk / name, own / name)
    cmd = ['make', '-C', tree, f'-j{os.cpu_count() or 4}', f'FW89={ROOT}', f'SDK={own}']
    with open(log, 'w') as f:
        r = subprocess.run(cmd, env=environment(archive()), stdout=f, stderr=subprocess.STDOUT)
    if r.returncode:
        tail = '\n'.join(log.read_text(errors='replace').splitlines()[-40:])
        raise Error(f'the build failed, full log in {log}:\n{tail}')
    for name, path in ENGINE_NOTICES.items():
        if (tree / 'build' / path).read_text().split() != (NOTICES / name).read_text().split():
            raise Error(f"{NOTICES / name} isn't the engine's {path} any more: copy it")
    return tree / 'build/small.elf'


def check_exports(elf, sdk):
    raw = elf32.Elf(elf.read_bytes()).section('.fw89.imports').data.split(b'\0')[:-1]
    names = {n.decode() for n, provider in zip(raw[0::2], raw[1::2]) if provider == b'core'}
    if missing := names - exports(sdk)[1]:
        raise Error(f'this image has no {", ".join(sorted(missing))}, which Agave calls')


def build(sdk, out):
    WORK.mkdir(parents=True, exist_ok=True)
    built, stamp = WORK / 'agave.elf', WORK / 'inputs'
    with open(WORK / 'lock', 'w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        include = headers(sdk / 'include')
        key = inputs(sdk, include)
        changed = bool(os.environ.get('AGAVE_SOURCE'))
        if changed or not built.is_file() or not stamp.is_file() or stamp.read_text() != key:
            print('agave: building the web browser (about a minute the first time)', flush=True)
            stamp.unlink(missing_ok=True)
            shutil.copyfile(make(sdk, include, WORK / 'build.log'), built)
            if not changed:
                stamp.write_text(key)
        check_exports(built, sdk)
        out.parent.mkdir(parents=True, exist_ok=True)
        tmp = out.with_name(f'{out.name}.tmp')
        shutil.copyfile(built, tmp)
        tmp.replace(out)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--sdk', type=Path)
    p.add_argument('--out', type=Path)
    p.add_argument('--fetch', action='store_true')
    a = p.parse_args()
    if not a.fetch and not (a.sdk and a.out):
        p.error('--sdk and --out, or --fetch')
    try:
        if a.fetch:
            print(f'agave: {archive()}')
        else:
            build(a.sdk.resolve(), a.out.resolve())
    except (Error, OSError) as exc:
        sys.exit(f'agave: error: {exc}')


if __name__ == '__main__':
    main()
