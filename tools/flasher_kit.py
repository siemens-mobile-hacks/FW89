# SPDX-License-Identifier: MIT
"""Make one portable Flasher ZIP per phone, isolating local backup-derived files."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def archive(path, files):
    entries = dict(files)
    entries['SHA256SUMS'] = ''.join(f'{hashlib.sha256(data).hexdigest()}  {name}\n'
                                    for name, data in files.items()).encode()
    with zipfile.ZipFile(path, 'x') as kit:
        for name, data in entries.items():
            kit.writestr(zipfile.ZipInfo(name), data, compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(path) as kit:
        if kit.namelist() != list(entries) or any(kit.read(k) != v for k, v in entries.items()):
            raise ValueError('Flasher ZIP readback failed')


def destination(out, board):
    root = out / 'flasher' / board
    if root.parent.is_symlink() or root.is_symlink():
        raise ValueError('refusing redirected Flasher output')
    return root


def clear(out, board):
    root = destination(out, board)
    if root.exists():
        if not (root / f'FW89-{board}-Flasher.zip').is_file():
            raise ValueError(f'unrecognized generated directory {root}')
        # Only remove our own previous output, never extra files in the build tree.
        manifest = root / '.generated'
        if manifest.is_symlink() or not manifest.is_file():
            raise ValueError(f'missing generated file inventory in {root}')
        if manifest.read_text() != inventory(root):
            raise ValueError(f'files changed under {root}, move them aside before rebuilding')
        shutil.rmtree(root)


def inventory(root):
    return ''.join(f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.relative_to(root)}\n'
                   for p in sorted(root.rglob('*')) if p.is_file() and p != root / '.generated')


def publish(out, board, stock):
    root = destination(out, board)
    root.parent.mkdir(parents=True, exist_ok=True)
    tool = ROOT / 'tools/flasher_ranges.py'
    image = out / f'fw89-{board}.img'
    flashmap = out / 'gen/flashmap.json'
    files = {image.name: image.read_bytes(), 'gen/flashmap.json': flashmap.read_bytes(),
             'flasher.py': tool.read_bytes(), 'LICENSE': (ROOT / 'LICENSE').read_bytes(),
             'README.md': (ROOT / 'doc/flasher.md').read_text().replace('@BOARD@', board).encode()}
    if __package__:
        from . import flasher_ranges as ranges
    else:
        import flasher_ranges as ranges
    m = json.loads(files['gen/flashmap.json'])
    ranges.check_map(board, m)
    ranges.check_image(files[image.name], m)
    ranges.embedded(files[image.name], board, m)
    name = f'FW89-{board}-Flasher.zip'
    with tempfile.TemporaryDirectory(dir=root.parent, prefix=f'.{board}-') as directory:
        stage = Path(directory) / board
        stage.mkdir(mode=0o700)
        archive(stage / name, files)
        if stock:
            subprocess.run([sys.executable, tool, '--board', board, '--base', Path(stock).resolve(),
                            '--image', image, '--flashmap', flashmap, '--out', stage / 'private'],
                           check=True, stdout=subprocess.DEVNULL)
        (stage / '.generated').write_text(inventory(stage))
        stage.rename(root)
    return root / name


def bundle_132(kits, dest):
    """Use only the three archives produced in the current invocation."""
    files = {'README.md': (ROOT / 'doc/flasher-132.md').read_bytes(),
             'prepare.py': (ROOT / 'tools/flasher_132.py').read_bytes()}
    with zipfile.ZipFile(kits['s66']) as kit:
        for member in kit.namelist():
            files['s66/' + member] = kit.read(member)
    for board in ('s75', 's68'):
        with zipfile.ZipFile(kits[board]) as kit:
            files[f'sgold2/{board}.json'] = kit.read('gen/flashmap.json')
            for src, target in [(f'fw89-{board}.img', 'fw89-132x176.img'),
                                ('flasher.py', 'flasher.py'), ('LICENSE', 'LICENSE')]:
                data = kit.read(src)
                if files.setdefault('sgold2/' + target, data) != data:
                    raise ValueError(f'S75 and S68 kits disagree on {target}')
    dest.parent.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as folder:
        path = Path(folder) / dest.name
        archive(path, files)
        path.replace(dest)
