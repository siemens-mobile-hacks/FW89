# SPDX-License-Identifier: MIT
"""Publish the S66 portable Flasher kit and optional local private buffers, and the private
buffers of the other layout-A phones (flasher.BOARDS) from their owners' backups."""
from pathlib import Path
import tempfile
import zipfile

from . import flasher, full

ROOT = Path(__file__).resolve().parents[2]
ZIP_NAME = 'FW89-s66-Flasher.zip'
APPS_NAME = 'fw89-s66-apps.bin'  # flasher.py's --apps
# flasher.py and full.py with every module they load, where the source tree has them.
TOOLS = tuple(f'tools/{name}.py' for name in (
    'sgold/flasher', 'sgold/full', 'sgold/contract', 'sgold/audio', 'sgold/layout_plan', 'sgold/package',
    'dsp_bundle', 're/stock_volumes', 're/stock_bootsvc', 're/stock_identity',
    'boardgen/boardgen', 'boardgen/bsp', 'boardgen/emit', 'boardgen/overlay',
    'boardgen/r65_display', 'boardgen/r65_stock'))
PRIVATE = ('README.txt', 'SHA256SUMS', 'install/1-body_From_0084.bin',
           'install/2-startup_From_0008.bin', 'undo-os-only/1-body_From_0084.bin',
           'undo-os-only/2-startup_From_0008.bin')


def destination(out, board='s66'):
    root = out / 'flasher' / board
    if root.parent.is_symlink() or root.is_symlink():
        raise ValueError('refusing redirected Flasher output')
    return root


def clear(out):
    """Invalidate generated deliverables before compiling. Never delete arbitrary backups."""
    for board in flasher.BOARDS:
        if board != 's66':
            clear_private(out, board)
    root = destination(out)
    (root / ZIP_NAME).unlink(missing_ok=True)
    private = root / 'private'
    dirs = (private, private / 'install', private / 'undo-os-only')
    if any(path.is_symlink() for path in dirs):
        raise ValueError('refusing redirected private output')
    for name in PRIVATE + flasher.CRASHLOG_PARTS + flasher.APPS_PARTS:
        (private / name).unlink(missing_ok=True)
    for path in reversed(dirs):
        if path.exists():
            path.rmdir()
    if root.exists():
        root.rmdir()


def portable(image, apps=None):
    # Only source-controlled support files and this exact firmware. No staging tree walk.
    files = {'fw89-s66.img': image, 'README.md': (ROOT / 'doc/s66-flasher.md').read_bytes(),
             'LICENSE': (ROOT / 'LICENSE').read_bytes()}
    if apps is not None:
        files[APPS_NAME] = apps
    for path in TOOLS:
        files[path] = (ROOT / path).read_bytes()
    for name in ('s66-installation', 's66-flasher', 'hw/sgold-ffs', 'hw/sgold-flash',
                 'hw/sgold-s66-dsp', 'hw/sgold-s66-power'):
        path = f'doc/{name}.md'
        files[path] = (ROOT / path).read_bytes()
    for label in ('en-setup', 'en-setup-confirm', 'en-done', 'en-erase', 'en-next', 'en-confirm',
                  'ru-erase', 'ru-next', 'ru-confirm'):
        name = f's66-{label}.png'
        files['screens/' + name] = (ROOT / 'doc/s66-flasher.assets' / name).read_bytes()
    files['SHA256SUMS'] = ''.join(f'{flasher.sha(data)}  {name}\n'
                                  for name, data in files.items()).encode()
    return files


def publish(out, image, stock=None, apps=None):
    """Stage beside the final directory so rename publishes the complete set at once."""
    root = destination(out)
    full.validate_image(image)
    root.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=root.parent, prefix='.s66-') as directory:
        stage = Path(directory) / 's66'
        stage.mkdir(mode=0o700)
        files = portable(image, apps)
        archive = stage / ZIP_NAME
        with zipfile.ZipFile(archive, 'x') as kit:
            for name, data in files.items():
                kit.writestr(zipfile.ZipInfo(name), data, compress_type=zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(archive) as kit:
            if kit.namelist() != list(files) or any(kit.read(k) != v for k, v in files.items()):
                raise ValueError('Flasher ZIP readback failed')
        if stock:
            flasher.prepare(Path(stock).read_bytes(), image, stage / 'private', apps=apps)
        stage.rename(root)
    return root / ZIP_NAME


def clear_private(out, board):
    root = destination(out, board)
    private = root / 'private'
    dirs = (private, private / 'install', private / 'undo-os-only')
    if any(path.is_symlink() for path in dirs):
        raise ValueError('refusing redirected private output')
    for name in PRIVATE + flasher.CRASHLOG_PARTS + flasher.APPS_PARTS:
        (private / name).unlink(missing_ok=True)
    for path in reversed((root,) + dirs):
        if path.exists():
            path.rmdir()


def publish_private(out, image, board, stock, apps=None):
    """flasher/<board>/private from that phone's own backup (no portable archive)."""
    root = destination(out, board)
    full.validate_image(image)
    clear_private(out, board)
    root.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=root.parent, prefix=f'.{board}-') as directory:
        stage = Path(directory) / board
        stage.mkdir(mode=0o700)
        flasher.prepare(Path(stock).read_bytes(), image, stage / 'private', board=board, apps=apps)
        stage.rename(root)
    return root / 'private'
