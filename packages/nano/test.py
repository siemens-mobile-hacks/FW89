#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the separately built Nano package on an EL71 debug image."""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path
from zipfile import ZipFile

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(ROOT / 'tools/sdk'))
import fw89pkg  # noqa: E402
from emu import phone_sleep  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--board', choices=['el71'], default='el71')
parser.add_argument('--name', default=ROOT.name + '-nano')
parser.add_argument('--no-build', action='store_true')
parser.add_argument('--bench', action='store_true')
args = parser.parse_args()
name = args.name
out = ROOT / 'build/check/nano'
data = out / 'data'
card = out / 'card'
flash = out / 'flash.bin'


def run(*args):
    subprocess.run([sys.executable, *args], cwd=ROOT, check=True)


def emu(action, *args):
    run('tools/emu/emu.py', action, name, *args)


def send(line, expect, timeout=15):
    emu('serial', '--send', line + r'\n', '--expect', expect, '--timeout', str(timeout))


def shot(title):
    phone_sleep(name, 2)
    path = out / (title + '.png')
    emu('shot', path)
    with Image.open(path) as image:
        return image.convert('RGB').getpixel((120, 160))


def build_loop_check():
    classes = out / 'classes'
    classes.mkdir(exist_ok=True)
    subprocess.run(['javac', '-source', '8', '-target', '8', '-Xlint:-options',
                    '-d', classes, '-sourcepath', 'test/java/stubs',
                    'packages/nano/LoopCheck.java'], cwd=ROOT, check=True)
    with ZipFile(data / 'loop.jar', 'w') as jar:
        jar.writestr('META-INF/MANIFEST.MF',
                     'Manifest-Version: 1.0\r\nMIDlet-1: LoopCheck,,LoopCheck\r\n'
                     'MIDlet-Name: LoopCheck\r\nMIDlet-Version: 1.0\r\nMIDlet-Vendor: FW89\r\n'
                     'MicroEdition-Configuration: CLDC-1.1\r\nMicroEdition-Profile: MIDP-2.0\r\n\r\n')
        for name in ('LoopCheck', 'LoopCheck$Entry', 'LoopCheck$Offset'):
            jar.write(classes / (name + '.class'), name + '.class')


def main():
    data.mkdir(parents=True, exist_ok=True)
    build_loop_check()
    package = ROOT / 'build/nano/nano.pkg89'
    with ZipFile(package) as archive:
        manifest = fw89pkg.binary_info(archive.read('modules/nano.bin'), 'nano')[0]
        assert ('core', '1.2') in manifest['requires']
        assert 'firmware' not in manifest, 'Nano needs public SDK imports only'
    shutil.copy(package, data)
    for jar in ('hello.jar', 'rms.jar', 'bench.jar'):
        shutil.copy(ROOT / 'test/java' / jar, data)
    # A game of Nano before 0.6.5
    (data / 'nano/0123abcd').mkdir(parents=True, exist_ok=True)
    (data / 'nano/0123abcd/state').write_bytes(b'old')
    # Nano 0.6.5 kept a game's savegames on the card, and its own files among them.
    game = 2166136261
    for byte in (data / 'hello.jar').read_bytes():
        game = (game ^ byte) * 16777619 & 0xffffffff
    shutil.rmtree(card, ignore_errors=True)
    (card / f'fw89var/apps/nano/{game:08x}/files').mkdir(parents=True)
    (card / f'fw89var/apps/nano/{game:08x}/progress.rms').write_bytes(b'old')
    (card / f'fw89var/apps/nano/{game:08x}/files/song.txt').write_bytes(b'old')
    # An image: with a directory as the card QEMU ends when a folder is renamed.
    image = out / 'card.img'
    image.unlink(missing_ok=True)
    subprocess.run(['mkfs.vfat', '-F', '32', '-s', '1', '-C', image, '40960'], check=True)
    subprocess.run(['mcopy', '-s', '-i', image, card / 'fw89var', '::'], check=True)
    run('tools/fw89.py', 'flash', '--board', 'el71', '--data-dir', data,
        '--no-samples', '--out', flash)
    try:
        emu('start', '--device', 'siemens-el71', '--flash', flash, '--serial', '--rw',
            '--sdcard', image)
        emu('serial', '--expect', 'input: END released', '--timeout', '150')
        phone_sleep(name, 3)
        send('fw89 terminal mirror', 'terminal: OK')
        send('fw89 terminal type install /data/nano.pkg89', r'terminal[|] nano installed', 90)
        send('fw89 terminal type open nano', 'terminal: OK')
        send('fw89 ui-state', 'ui-state: nano/main')
        shot('launcher')
        emu('key', 'f2')
        phone_sleep(name, 1)
        send('fw89 terminal type open nano /data/hello.jar', 'nano: started HelloMIDlet', 30)
        send('fw89 ui-state', 'ui-state: nano/game')
        before = shot('hello')
        send('fw89 fs ls /data/fw89var/apps/nano/0123abcd', 'state')
        send(f'fw89 fs ls /data/fw89var/apps/nano/{game:08x}', 'progress.rms')
        send(f'fw89 fs ls /card/fw89var/apps/nano/files-{game:08x}', 'song.txt')
        emu('key', 'f3')
        phone_sleep(name, 1)
        send('fw89 ui-state', 'ui-state: nano/tools')
        emu('key', 'kp_enter')
        phone_sleep(name, 3)
        emu('key', '5')
        after = shot('key')
        emu('key', 'f3')
        phone_sleep(name, 1)
        emu('key', 'down')
        phone_sleep(name, 1)
        emu('key', 'kp_enter')
        phone_sleep(name, 2)
        restored = shot('restored')
        assert restored == before, (restored, before)
        # Saving again replaces the state there is.
        serial = ROOT / 'build/run' / name / 'serial.log'
        saves = serial.read_bytes().count(b'nano: state save 0')
        emu('key', 'f3')
        phone_sleep(name, 1)
        emu('key', 'kp_enter')
        phone_sleep(name, 3)
        assert serial.read_bytes().count(b'nano: state save 0') > saves > 0, 'the second save failed'
        send('fw89 fs ls /card/fw89var/apps/nano', f'state-{game:08x}')
        assert before[2] > before[0] and after[0] > after[2], (before, after)
        for n in (1, 2):
            emu('key', 'f4:1100')
            phone_sleep(name, 2)
            send('fw89 ui-state', 'ui-state: terminal/console')
            send('fw89 terminal type open nano /data/rms.jar', 'nano: started RmsMIDlet', 30)
            shot(f'rms-{n}')
        # The first record and timestamp stay the same. The count and last record change.
        with Image.open(out / 'rms-1.png') as one, Image.open(out / 'rms-2.png') as two:
            def same(y):
                box = (0, y, 240, y + 14)
                return one.crop(box).tobytes() == two.crop(box).tobytes()
            assert same(74) and not same(38) and not same(110), 'RMS did not persist'
        emu('key', 'f4:1100')
        phone_sleep(name, 2)
        send('fw89 terminal type open nano /data/loop.jar', 'LoopCheck passed', 30)
        if args.bench:
            emu('key', 'f4:1100')
            phone_sleep(name, 2)
            send('fw89 terminal type open nano /data/bench.jar', 'Bench: (total|failed)', 90)
        send('fw89 terminal type uninstall nano', r'terminal[|] nano uninstalled', 60)
        if args.bench:
            send('fw89 j2me open /data/bench.jar', 'Bench: (total|failed)', 90)
            phone_sleep(name, 2)
        send('fw89 j2me open /data/hello.jar', 'HelloMIDlet: canvas', 30)
        shot('phoneme')
        log = (ROOT / 'build/run' / name / 'serial.log').read_bytes()
        assert b'nano: state save 0' in log and b'nano: state load 0' in log
        assert not any(bad in log for bad in (b'PANIC', b'unclaimed fault', b'Bench: failed'))
        if args.bench:
            assert log.count(b'Bench: total ') == 2
            assert log.count(b'Bench: png-check ok') == 2
            assert b'nano: Bench: scene 7d54ffdd ' in log, 'Nano rendering changed'
        print('PASS Nano installation, launcher, Canvas, input, save/load, RMS, loop guards, removal and phoneME')
    finally:
        emu('stop')
        shutil.copy(ROOT / 'build/run' / name / 'serial.log', out)


if __name__ == '__main__':
    main()
