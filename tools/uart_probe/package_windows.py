#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build a private, offline x64 Windows UART comparison from the mounted kit."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile
import tarfile

HERE = Path(__file__).resolve().parent
NODE = 'node-v22.22.1-win-x64'
NODE_HASH = '877cb93829e14fffbbc7903e7d8037336c9a79f3ea43c5d0b8c2379b79da56de'
BINDING_HASH = 'SR8qYxA2qsW65+dG/THRm7aaZtLeqsd4hPne9HwqVu3PJpdLT6oNEuuskIWKbKWYBI77yJVQU4J2TXP0qxGLTg=='
BANNER = """@echo off
setlocal
pushd "%~dp0"
set "NODE_OPTIONS="
set "NODE_PATH="
set "DEBUG="
echo FW89 private UART comparison - {model}
echo Keep this folder private. No flashing is performed.
"app\\node.exe" "app\\windows.mjs" {board}
set "rc=%ERRORLEVEL%"
if "%rc%"=="2" echo Comparison completed with differences. Keep the log.
if "%rc%"=="1" echo Test stopped. Check the error above.
popd
pause
exit /b %rc%
"""


def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def build(kit, cache, out):
    import base64
    runtime = cache / (NODE + '.zip')
    binding = cache / 'win32.tgz'
    if digest(runtime) != NODE_HASH or hashlib.sha512(binding.read_bytes()).digest() != base64.b64decode(BINDING_HASH):
        raise ValueError('Windows dependency checksum mismatch')
    bsp = kit / 'bsp'
    packages = bsp / 'node_modules/.pnpm'
    with tempfile.TemporaryDirectory() as t:
        root = Path(t) / 'FW89 UART'
        app = root / 'app'
        modules = app / 'node_modules'
        modules.mkdir(parents=True)
        with zipfile.ZipFile(runtime) as z:
            for name in ('node.exe', 'LICENSE'):
                (app / (name if name == 'node.exe' else 'NODE-LICENSE.txt')).write_bytes(z.read(NODE + '/' + name))
        with tarfile.open(binding) as tar:
            for item in tar:
                if not item.isfile():
                    continue
                rel = Path(item.name).relative_to('package')
                if '..' in rel.parts:
                    raise ValueError('Invalid native package path')
                dest = modules / '@serialport-rs/win32-x64' / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(tar.extractfile(item).read())
        def copy_package(src, name):
            shutil.copytree(src, modules / name, ignore=shutil.ignore_patterns(
                'node_modules', '*.map', '*.d.ts', 'test', 'tests', 'bench', 'docs', '*.tsbuildinfo'))
        copy_package(bsp / 'host/node_modules/@sie-js/serial', '@sie-js/serial')
        for name, version in [('serialport-rs', '1.2.0'), ('debug', '4.4.3'), ('ms', '2.1.3'),
                              ('sprintf-js', '1.1.3'), ('lz4js', '0.2.0')]:
            copy_package(packages / (name + '@' + version) / 'node_modules' / name, name)
        esbuild = next(packages.glob('esbuild@*/node_modules/esbuild/bin/esbuild'))
        subprocess.run([esbuild, bsp / 'host/src/diagnostics.ts', '--format=esm', '--platform=node',
                        '--outfile=' + str(app / 'diagnostics.mjs')], check=True)
        shutil.copyfile(bsp / 'LICENSE', app / 'BSP-LICENSE.txt')
        shutil.copyfile(HERE.parents[1] / 'LICENSE', app / 'FW89-LICENSE.txt')
        for name in ('probe.mjs', 'windows.mjs'):
            shutil.copyfile(HERE / name, app / name)
        for model, folder, cpu in [('s75', 'bsp-keyed-s75', '8876'), ('s66', 'bsp-keyed', '8875')]:
            name = 'preloader-siemens-pmb' + cpu + '.bin'
            source = kit / folder / 'boot' / name
            if source.read_bytes() == (bsp / 'boot' / name).read_bytes():
                raise ValueError('Expected a device-specific preloader')
            shutil.copyfile(source, app / (model + '-boot.bin'))
            image = kit / 'uart-probe' / (model + '.bin')
            if digest(image) + '  ' + image.name not in (image.parent / 'SHA256SUMS').read_text().splitlines():
                raise ValueError('Unexpected probe checksum')
            shutil.copyfile(image, app / image.name)
        (app / 'checksums.json').write_text(json.dumps({p.name: digest(p) for p in app.glob('*.bin')}, indent=2))
        for title, board in [('Run S75', 's75'), ('Run S66', 's66'), ('Check kit', 'check')]:
            (root / (title + '.cmd')).write_bytes(BANNER.format(board=board, model=board.upper()).replace('\n', '\r\n').encode())
        (root / 'README.txt').write_bytes((HERE / 'windows.txt').read_text().replace('\n', '\r\n').encode())
        with tempfile.NamedTemporaryFile(dir=out.parent, delete=False) as f:
            with zipfile.ZipFile(f, 'w', zipfile.ZIP_DEFLATED, compresslevel=5) as z:
                for p in sorted(root.rglob('*')):
                    if p.is_file():
                        z.write(p, p.relative_to(root.parent))
        Path(f.name).replace(out)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kit', type=Path)
    parser.add_argument('cache', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    build(args.kit.resolve(), args.cache, args.output)
