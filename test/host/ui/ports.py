# SPDX-License-Identifier: MIT
"""Exercise menu search, folders, idle widgets, SMS links and text editing on both displays."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
HOST = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'build/host/ui'


def check_layout(path, bottom):
    raw = path.read_bytes()
    assert raw[:2] == bytes([1, 6])
    assert len(raw) == 2 + 6 * 49
    rows = [(raw[n:n+48].split(b'\0')[0], raw[n+48]) for n in range(2, len(raw), 49)]
    assert rows == [(b'@:free', 1), (b'', 1), (bottom, 2), (b'', 0), (b'@:clock', 2), (b'', 0)]


def run(board, app, work):
    if app == 'viewer':
        for codec in ('utf-8', 'utf-16', 'cp1251'):
            edit(board, work, codec)
        sample = work / 'edit.txt'
        sibling = work / 'edit.txt.tmp'
        sibling.write_bytes(b'existing file')
        before = sample.read_bytes()
        walk(board, app, work, 'write-conflict')
        assert sample.read_bytes() == before
        assert sibling.read_bytes() == b'existing file'
        sibling.unlink()
        stream(board, work, sample)
        book = work / 'book.txt'
        book.write_text('Intro\n' * 60 + 'Глава 2\n' + 'More text\n' * 60)
        out = walk(board, app, work, 'reading')
        def shot(name):
            return (out / (name + '.png')).read_bytes()
        assert shot('beginning') != shot('chapter') == shot('resumed')
        assert shot('larger') != shot('resumed')
    else:
        out = walk(board, app, work, app)
        if app == 'menu':
            check_layout(out / 'model/mainmenu/widget', b'music:player')
            assert (out / 'slots.png').read_bytes() != (out / 'selected.png').read_bytes()
            saved = work / f'widgets-{board}'
            saved.mkdir()
            # The single-widget format, Next alarm, where firmware before SDK 1.1 kept it
            (saved / 'mainmenu.widget').write_bytes(bytes([1]))
            choices = saved / 'mainmenu/widget'
            walk(board, app, work, 'widgets', kept=saved)
            check_layout(choices, b'alarm:alarm')
            swapped = (saved / 'after.png').read_bytes()
            assert swapped != (saved / 'before.png').read_bytes()
            walk(board, app, work, 'widgets', kept=saved)
            assert (saved / 'before.png').read_bytes() == swapped
            choices.write_bytes(bytes([1, 5]))
            walk(board, app, work, 'widgets', kept=saved)
            check_layout(choices, b'alarm:alarm')
        if app == 'contacts':
            photos = walk(board, app, work, 'photo')
            data = photos / 'contacts'
            thumb, = data.glob('contacts/photo*')
            assert thumb.stat().st_size > 4
            thumb.write_bytes(b'bad')
            walk(board, app, work, 'fallback', kept=data)
            assert (photos / 'incoming-photo.png').read_bytes() != (data / 'fallback.png').read_bytes()
            (work / 'damaged.jpg').write_bytes(b'not a picture')
            out = walk(board, app, work, 'photo-damaged')
            assert not list((out / 'contacts').glob('contacts/photo*'))
        if app == 'organizer':
            assert (out / 'notes/pin').read_bytes() == bytes([0])


def edit(board, work, codec):
    original = 'Привет\r\nHello\r\n'.encode(codec)
    sample = work / 'edit.txt'
    sample.write_bytes(original)
    out = walk(board, 'viewer', work, 'viewer', codec)
    assert (out / 'changed.png').read_bytes() != (out / 'restored.png').read_bytes()
    assert sample.read_bytes() == original


def stream(board, work, sample):
    block = b'abc\r\n'
    invalid = block * 20000 + b'bad ending\n'
    sample.write_bytes(invalid)
    walk(board, 'viewer', work, 'stream-invalid')
    assert sample.read_bytes() == invalid
    # Cancel and retry the save.
    original = block * 420000
    sample.write_bytes(original)
    # Records that a power loss left behind don't stop a save.
    kept = work / f'stream-{board}'
    (kept / 'viewer').mkdir(parents=True)
    for i in range(2):
        (kept / f'viewer/undo{i}').write_bytes(b'left behind')
    out = walk(board, 'viewer', work, 'stream', kept=kept)
    assert sample.read_bytes() == b'A' + original
    assert not (out / 'viewer/undo0').exists()
    assert not (work / 'edit.txt.tmp').exists()
    for codec in ('utf-8', 'utf-16', 'cp1251'):
        # Split a CRLF at the first block boundary, then jump beyond 64 KiB.
        prefix = 'x' * (2046 if codec == 'utf-16' else 4095)
        if codec == 'cp1251':
            prefix = 'Я' + prefix[1:]
        original = (prefix + '\r\n' + 'Привет!\r\n' * 9000).encode(codec)
        sample.write_bytes(original)
        out = walk(board, 'viewer', work, 'stream-undo', codec)
        assert (out / 'saved.png').read_bytes() != (out / 'undone.png').read_bytes()
        assert sample.read_bytes() == original
        assert not list(out.glob('viewer/undo*'))
        assert not (work / 'edit.txt.tmp').exists()


def walk(board, app, work, scenario, suffix='', kept=None):
    out = work / f'{scenario}-{board}-{suffix}'
    if kept:
        out = kept
    else:
        out.mkdir()
    env = dict(os.environ, MENU_MODEL_DIR=str(out / 'model'), FW89_TEST_BT='1', ASAN_OPTIONS='detect_leaks=0:exitcode=99')
    if scenario == 'photo':
        env['FW89_TEST_CONTACT_PHOTO'] = str(ROOT / 'test/ui/pictures/landscape.jpg')
    if scenario == 'photo-damaged':
        env['FW89_TEST_CONTACT_PHOTO'] = str(work / 'damaged.jpg')
    subprocess.run([HOST / f'ui_{app}_{board}', '--walk', ROOT / f'test/ui/ports-{scenario}.walk',
                    '--root', work, '--out', out, '--data-kept' if kept else '--data'],
                   check=True, env=env)
    return out


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(dir=HOST) as directory:
        for board in (sys.argv[2:] or ['el71', 's75']):
            for app in ('menu', 'contacts', 'viewer', 'organizer'):
                run(board, app, Path(directory))
