# SPDX-License-Identifier: MIT
"""Whether an image is the one its sources would make now (doc/development.md, "Building FW89").

An image is left alone only if everything that goes into it and every file it left are what they
were when it was built, by their contents: a file's date never decides. When in doubt it is built."""
import concurrent.futures
import hashlib
import json
import os
import shutil
import subprocess
from pathlib import Path

STAMP = 'build.json'
# They say how to build or test, not what is built.
NOT_INPUTS = ('FW89_BUILD_JOBS', 'FW89_CCACHE', 'FW89_CHECK_', 'FW89_EMU_', 'FW89_KIT_REV', 'FW89_RAM_LOADER',
              'FW89_UNSAVED_LAYOUT')
OTHER_VARIABLES = ('AGAVE_ARCHIVE', 'AGAVE_SOURCE', 'CC', 'CXX', 'JDK_DIR', 'JAVA_HOME', 'SOURCE_DATE_EPOCH',
                   'CFLAGS', 'CPPFLAGS', 'CXXFLAGS', 'LDFLAGS', 'EXTRAFLAGS', 'CROSSDEV', 'MAKEFLAGS', 'CPATH',
                   'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH')
COMPILERS = ('arm-none-eabi-gcc', 'arm-none-eabi-g++', 'arm-none-eabi-ld', 'arm-none-eabi-as', 'gcc', 'cmake',
             'ninja', 'node', 'javac')


def _file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while block := f.read(1 << 20):
            h.update(block)
    return h.hexdigest()


def _path(path):
    """A file's contents, a link's target, a directory's files."""
    path = Path(path)
    if path.is_symlink():
        return 'link ' + os.readlink(path)
    if path.is_dir():
        return {p.relative_to(path).as_posix(): _path(p) for p in sorted(path.rglob('*'))
                if p.is_symlink() or not p.is_dir()}
    if path.is_file():
        return f'{path.stat().st_mode & 0o111:o} {_file(path)}'
    return 'none'


def _repository(repo):
    """The commit and each file that differs from it. Submodules are repositories of their own."""
    def git(*args):
        return subprocess.run(['git', '-C', str(repo), *args], check=True, capture_output=True).stdout
    entries = git('ls-files', '-s', '-z').decode(errors='surrogateescape').split('\0')
    links = [e.split('\t', 1)[1] for e in entries if e.startswith('160000 ')]
    changed = {}
    fields = iter(git('status', '--porcelain=v1', '-z', '--untracked-files=all', '--no-renames',
                      '--ignore-submodules=all').decode(errors='surrogateescape').split('\0'))
    for field in fields:
        if field:
            changed[field[3:]] = _path(Path(repo) / field[3:])
    with concurrent.futures.ThreadPoolExecutor(max(1, len(links))) as pool:
        modules = dict(zip(links, pool.map(lambda name: _repository(Path(repo) / name)
                                           if (Path(repo) / name / '.git').exists() else None, links)))
    return {'head': git('rev-parse', 'HEAD').decode().strip(), 'changed': changed, 'modules': modules}


def _environment():
    """The variables a build reads; one that names a file counts by the file's contents."""
    result = {}
    for name, value in sorted(os.environ.items()):
        if name in OTHER_VARIABLES or name.startswith('FW89_') and not name.startswith(NOT_INPUTS):
            if name == 'FW89_SGOLD_DUMPS' and value:
                # Match the generators' recursive search, directory order and per-phone overrides.
                # Explicit fullflashes already contribute their contents under their own names.
                from sgold.routes import dumps
                result[name] = [(phone, _file(path)) for phone, path in dumps().items()
                                if not os.environ.get('FW89_FULLFLASH_' + phone.upper())]
            elif value and os.path.isdir(value):
                # May hold many gigabytes: a new date is enough to build again.
                result[name] = sorted([p.name, p.stat().st_size, p.stat().st_mtime_ns] for p in Path(value).iterdir())
            else:
                result[name] = _file(value) if value and os.path.isfile(value) else value
    return result


def inputs(root, target):
    """A hash of everything the image TARGET (any JSON value) is made from."""
    root = Path(root)
    tools = {}
    for name in COMPILERS:
        path = shutil.which(name)
        tools[name] = path and [os.path.realpath(path), _file(path)]
    osmocom = root / 'build/osmocom-src'
    data = {'target': target, 'sources': _repository(root), 'environment': _environment(), 'tools': tools,
            'osmocom': _path(osmocom.resolve()) if osmocom.exists() else None}
    return hashlib.sha256(json.dumps(data, sort_keys=True).encode('utf-8', 'surrogateescape')).hexdigest()


def outputs(dirs):
    """What a build leaves for others in DIRS. Its own objects, the logs, and the flashes and the
    bare image made in the same directories don't count."""
    result = {}
    for out in map(Path, dirs):
        for path in sorted(out.iterdir()) if out.is_dir() else []:
            name = path.name
            if name.startswith('fw89-bare') or path.suffix == '.log':
                continue
            if name in ('gen', 'packages', 'sdk', 'updater', 'flasher', 'image') or \
                    name.startswith(('fw89-', 'FW89_', 'nuttx-nsh.')):
                result[f'{out.name}/{name}'] = _path(path)
    return hashlib.sha256(json.dumps(result, sort_keys=True).encode()).hexdigest() if result else None


def current(out, key, dirs):
    try:
        saved = json.loads((Path(out) / STAMP).read_text())
    except (OSError, ValueError):
        return False
    return saved.get('inputs') == key and saved.get('outputs') is not None and saved['outputs'] == outputs(dirs)


def forget(out):
    (Path(out) / STAMP).unlink(missing_ok=True)


def save(out, key, dirs):
    (Path(out) / STAMP).write_text(json.dumps({'inputs': key, 'outputs': outputs(dirs)}) + '\n')
