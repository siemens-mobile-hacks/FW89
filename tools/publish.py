#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build FW89 and its app catalog and publish to the sibling store (testing by default)."""
import argparse
import datetime
import fcntl
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import uuid
from contextlib import ExitStack
from pathlib import Path

import kit

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / 'build'


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT, text=True).strip()


def revision():
    if git('status', '--porcelain', '--untracked-files=no'):
        raise ValueError('FW89 has tracked changes during publication.')
    return git('rev-parse', 'HEAD')


def run_from_head(store, channel, version, dry):
    # CMake records absolute paths. Keep the worktree location stable and move
    # its build directory out of Git's reach between runs.
    with (BUILD / 'publish.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        publish_in_worktree(store, channel, version, dry)


def publish_in_worktree(store, channel, version, dry):
    commit = git('rev-parse', 'HEAD')
    name = 'fw89-publish-' + uuid.uuid4().hex[:12]
    tree = BUILD / 'publish-worktree'
    cache = BUILD / 'publish-cache'
    output = tree / 'build'
    print(f'Local changes excluded. Using {commit} in {tree}', flush=True)
    mode = ['--detach'] if dry else ['-b', name]
    git('worktree', 'add', *mode, tree, commit)
    try:
        if cache.is_dir():
            cache.rename(output)
        subprocess.run(['scripts/worktree-setup.sh'], cwd=tree, check=True)
        if git('-C', tree, 'status', '--porcelain') or git('-C', tree, 'rev-parse', 'HEAD') != commit:
            raise ValueError('The publication worktree changed during setup.')
        run_in_tree(tree, store, channel, version, dry)
    finally:
        if output.is_dir() and not cache.exists():
            output.rename(cache)
        git('worktree', 'remove', '--force', tree)
        if not dry:
            ref = f'refs/heads/{name}'
            if git('rev-parse', ref) == commit:
                git('update-ref', '-d', ref, commit)
            else:
                print(f'Version bumps kept on local branch {name}. Merge it when ready.', flush=True)


def run_in_tree(tree, store, channel, version, dry):
    # Use the invoking publisher even when HEAD contains an older copy.
    global ROOT, BUILD
    original = ROOT, BUILD
    try:
        ROOT, BUILD = tree, tree / 'build'
        BUILD.mkdir(exist_ok=True)
        run(store, channel, version, dry)
    finally:
        ROOT, BUILD = original


def build(folder, channel):
    cmd = [ROOT / '.venv/bin/python', 'tools/kit.py', '--flasher-only', '--kit', folder]
    if channel == 'testing':
        cmd.append('--unsaved-layout')
    subprocess.run(cmd, cwd=ROOT, check=True)


def inventory():
    manifests = {}
    for image in kit.FLASH_IMAGES:
        index = BUILD / image / 'packages/store.json'
        for package, manifest in json.loads(index.read_text()).items():
            name = Path(package).stem
            path = ROOT / manifest
            if manifests.setdefault(name, path) != path:
                raise ValueError(f'{name}: different manifests across images')
    return manifests


def prepare(store, apps, names, *, check_only=False):
    cmd = ['php', 'bin/console', 'store:prepare', '--fw89', ROOT, '--out', apps, '--no-ansi']
    if check_only:
        cmd.append('--dry-run')
    for name in names:
        cmd.extend(['--app', name])
    return subprocess.run(cmd, cwd=store, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


def prepare_firmware_apps(store, apps, manifests):
    # A batch stops on the first version collision. Ask the store about each app in
    # that case, keeping its ELF fingerprint and listing comparison as the authority.
    conflict = 'package contents changed. Increase the application version'
    result = prepare(store, apps, [])
    if not result.returncode or conflict not in result.stdout:
        print(result.stdout, end='')
        result.check_returncode()
        return []
    changed = []
    for name, path in sorted(manifests.items()):
        result = prepare(store, apps, [name], check_only=True)
        if result.returncode and conflict in result.stdout:
            changed.append(path)
        elif result.returncode:
            print(result.stdout, end='')
            result.check_returncode()
    if not changed:
        raise ValueError('Version conflict disappeared during comparison. Retry.')
    return changed


def bump(path):
    if (path.name != 'fw89.json' or not path.resolve().is_relative_to(ROOT)
            or git('ls-files', '--', path) == ''):
        raise ValueError(f'Update the version in the owning repository first: {path}')
    text = path.read_text()
    obj = json.loads(text)
    old = obj['version']
    if not re.fullmatch(r'\d+(?:\.\d+){0,2}', old):
        raise ValueError(f'{path}: invalid version {old}')
    parts = [int(n) for n in old.split('.')]
    parts.extend([0] * (3 - len(parts)))
    parts[2] += 1
    if parts[2] > 65535:
        raise ValueError(f'{path}: patch version exceeds 65535')
    new = '.'.join(map(str, parts))
    updated = re.sub(r'("version"\s*:\s*")' + re.escape(old) + '"',
                     lambda m: m[1] + new + '"', text, count=1)
    if json.loads(updated) != {**obj, 'version': new}:
        raise ValueError(f'Cannot safely update the top-level version in {path}')
    print(f'{obj["name"]}: {old} -> {new}', flush=True)
    return updated


def commit_versions(changes):
    originals = {p: p.read_bytes() for p in changes}
    try:
        for path, text in changes.items():
            path.write_text(text)
        subprocess.run(['git', 'commit', '--only', '-m', 'Bump changed FW89 app patch versions',
                        '--', *changes], cwd=ROOT, check=True)
    except Exception:
        for path, data in originals.items():
            path.write_bytes(data)
        raise


def next_release(channel, today):
    labels = sorted(p.name for p in channel.glob('????-??-??-??') if p.is_dir())
    last = labels[-1] if labels else ''
    if last[:10] > today or last == today + '-99':
        raise ValueError(f'Cannot create a release for {today} after {last}')
    sequence = int(last[-2:]) + 1 if last.startswith(today) else 1
    return channel / f'{today}-{sequence:02}', channel / last if last else None


def stage_release(folder, dest, commit, version):
    dest.mkdir()
    for image in kit.FLASH_IMAGES:
        source = folder / 'flasher' / image
        updates = list(source.glob('*.upd89'))
        if len(updates) != 1:
            raise ValueError(f'Expected one firmware update in {source}')
        update = updates[0]
        plan = update.with_suffix('.release.json')
        data = json.loads(plan.read_text())
        if data['platform'] != image or not data['commit'] or not commit.startswith(data['commit']):
            raise ValueError(f'Unexpected platform or commit in {plan}')
        for path in [update, plan, update.with_suffix('.exports.json'), *source.glob('*.bin'),
                     *source.glob('*.pkg89'), *source.glob('*.so')]:
            shutil.copy2(path, dest / path.name)
        pool = dest / 'packages'
        pool.mkdir(exist_ok=True)
        for pkg in data['packages']:
            digest = pkg['sha256']
            if not re.fullmatch('[a-f0-9]{64}', digest):
                raise ValueError(f'Invalid package hash in {plan}')
            name = digest + '.pkg89'
            if not (pool / name).exists():
                shutil.copy2(source / 'packages' / name, pool / name)
    if version:
        (dest / 'VERSION').write_text(version + '\n')


def same_release(previous, release):
    # The plans cover the firmware, exports and system packages. A freshly
    # generated cable install can differ even for the very same update.
    if previous is None:
        return False
    number = release / 'VERSION'
    if number.exists() and (not (previous / 'VERSION').is_file()
                            or number.read_bytes() != (previous / 'VERSION').read_bytes()):
        return False
    plans = list(release.glob('*.release.json'))
    return bool(plans) and all((previous / p.name).is_file() and
                               (previous / p.name).read_bytes() == p.read_bytes() for p in plans)


def fingerprint(folder):
    return {p.relative_to(folder): hashlib.sha256(p.read_bytes()).digest()
            for p in folder.rglob('*') if p.is_file()}


def catalog(folder):
    return {p.name: fingerprint(p) for p in folder.glob('*') if p.is_dir()}


def publish(store, moves, backup):
    # Keep the previous uploads until the store has validated and installed its feeds.
    with ExitStack() as undo:
        for source, target in moves:
            target.parent.mkdir(parents=True, exist_ok=True)
            if target.exists():
                old = backup / target.name
                target.rename(old)
                undo.callback(old.rename, target)
            source.rename(target)
            undo.callback(target.rename, source)
        subprocess.run(['php', 'bin/console', 'store:publish'], cwd=store, check=True)
        undo.pop_all()


def run(store, channel, version, dry):
    if not (store / 'vendor/autoload.php').is_file():
        raise ValueError(f'Install Composer dependencies in {store} first')
    external = sorted(json.loads((store / 'sources.json').read_text())['apps'])
    commit = revision()
    cache = store / '.build'
    (cache / 'docker').mkdir(parents=True, exist_ok=True)
    uploads = store / 'uploads'
    live = uploads / 'apps'
    with (cache / 'fw89-release.lock').open('a') as lock, \
            tempfile.TemporaryDirectory(dir=cache) as tmp, tempfile.TemporaryDirectory(dir=BUILD) as out:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        work = Path(tmp)
        folder = Path(out) / 'initial'
        build(folder, channel)
        apps = work / 'apps'
        if live.exists():
            shutil.copytree(live, apps)
        else:
            apps.mkdir()
        before = catalog(apps)
        manifests = inventory()
        changed = prepare_firmware_apps(store, apps, manifests)
        if changed:
            changes = {path: bump(path) for path in changed}
        if changed and not dry:
            if revision() != commit:
                raise ValueError('FW89 changed during the build')
            commit_versions(changes)
            commit = revision()
            folder = Path(out) / 'rebuilt'
            build(folder, channel)
            result = prepare(store, apps, [])
            print(result.stdout, end='')
            result.check_returncode()
        if external:
            result = prepare(store, apps, external)
            print(result.stdout, end='')
            result.check_returncode()
        if revision() != commit:
            raise ValueError('FW89 changed during the build')
        if changed and dry:
            print('Dry run: these patch bumps require a local commit and a second kit build.')
            return
        release = work / 'release'
        stage_release(folder, release, commit, version)
        target, previous = next_release(uploads / channel, datetime.date.today().isoformat())
        moves = [(p, live / p.name) for p in sorted(apps.iterdir())
                 if p.is_dir() and before.get(p.name) != fingerprint(p)]
        if not same_release(previous, release):
            moves.append((release, target))
        for _, path in moves:
            print(f'Prepared {path.relative_to(store)}', flush=True)
        if dry:
            print('Dry run: no uploads or feeds changed.')
            return
        if not moves:
            print('Already up to date.')
            return
        with (cache / 'docker/lock').open('a') as app_lock:
            fcntl.flock(app_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            if catalog(live) != before:
                raise ValueError('Store uploads changed during the build. Retry.')
            if target.exists():
                raise ValueError(f'Release already exists: {target}')
            backup = work / 'backup'
            backup.mkdir()
            publish(store, moves, backup)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--store', type=Path, default=ROOT.parent / 'fw89-store-backend')
    parser.add_argument('--stable', action='store_true', help='publish to stable and require saved layouts')
    parser.add_argument('--version', help='optional firmware release number (MAJOR.MINOR.PATCH)')
    parser.add_argument('--dry-run', action='store_true', help='build and compare without committing or publishing')
    args = parser.parse_args()
    if args.version is not None and not re.fullmatch(r'\d+\.\d+\.\d+', args.version):
        parser.error('expected --version MAJOR.MINOR.PATCH')
    BUILD.mkdir(exist_ok=True)
    try:
        publish_from = run_from_head if git('status', '--porcelain') else run
        publish_from(args.store.resolve(), 'stable' if args.stable else 'testing', args.version, args.dry_run)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(f'publish: {error}')


if __name__ == '__main__':
    main()
