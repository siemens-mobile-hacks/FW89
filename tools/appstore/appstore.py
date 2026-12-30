# SPDX-License-Identifier: MIT
"""The apps store on the host (D111): installs packages into an apps-area image as the phone
would, with lib/appstore itself (tools/appstore/storetool.c, built here with the host's cc).

The core is read from the image's ELF: its export table (fw89_exports), the console programs'
stand-ins (program.c's tracked malloc and the like) and the structure versions, so a module is
linked exactly as the phone links it: the phone finds the modules current and runs them as they are.

  core_file(elf, out)                      the core description storetool reads
  install(image, base, spans, core, items) installs into IMAGE (bytes from BASE)
"""
import hashlib
import io
import os
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/sdk'))
sys.path.insert(0, str(ROOT / 'tools'))
import elf32  # noqa: E402

SOURCES = [ROOT / 'tools/appstore/storetool.c', ROOT / 'lib/appstore/src/appstore.c',
           ROOT / 'lib/appstore/src/release.c', ROOT / 'lib/appstore/src/emit.c', ROOT / 'lib/appstore/src/relocs.c',
           ROOT / 'lib/elfload/src/elfload.c']
HEADERS = [ROOT / 'lib/appstore/include/appstore/appstore.h', ROOT / 'lib/appstore/src/record.h',
           ROOT / 'lib/appstore/src/relocs.h', ROOT / 'lib/appstore/include/appstore/release.h',
           ROOT / 'lib/elfload/include/elfload/elfload.h']
# What modules get for these (sdk/src/program.c module_resolve_core): sdk/src/threads.c.
THREADS = {'pthread_create': 'module_thread_create', 'pthread_exit': 'module_thread_exit'}
# program.c's stand-ins for a console program (sdk/src/program.c "tracked").
TRACKED = {'calloc': 'program_calloc', 'free': 'program_free', 'malloc': 'program_malloc',
           'realloc': 'program_realloc', 'strdup': 'program_strdup', 'strndup': 'program_strndup'}
CORE_ID = 1  # lib/appstore's APPSTORE_CORE
# (address, size) of installed packages' variables and hot code, as sdk/src/store.c store_env has
# them. The rest, up to 0xA0000000, is for the variables of packages in memory.
DATA_WINDOW = 0x9F000000, 0x800000
HOT_WINDOW = 0x9F800000, 0x400000


def storetool(build_dir=None):
    """The tool, built if its sources are newer."""
    import hosttool  # noqa: E402
    out = Path(build_dir or ROOT / 'build/tools') / 'storetool'
    return hosttool.build(out, SOURCES + HEADERS, [
        os.environ.get('CC', 'cc'), '-std=c17', '-D_POSIX_C_SOURCE=200809L', '-O1', '-Wall',
        '-Wextra', '-Werror', f'-I{ROOT}/lib/appstore/include', f'-I{ROOT}/lib/elfload/include',
        *SOURCES])


def _reader(elf):
    def read(addr, size):
        for s in elf.sections:
            if s.alloc and s.type != elf32.SHT_NOBITS and s.addr <= addr and \
                    addr + size <= s.addr + s.size:
                return s.data[addr - s.addr:addr - s.addr + size]
        raise ValueError(f'{addr:#x} is not in the image')

    def cstr(addr):
        out = bytearray()
        while True:
            b = read(addr + len(out), 1)
            if b == b'\0':
                return out.decode()
            out += b
    return read, cstr


def core_description(elf_path, version):
    """The text for storetool of the core ELF."""
    elf = elf32.Elf(Path(elf_path).read_bytes())
    syms = {s.name: s for s in elf.symbols if s.defined and s.name}
    read, cstr = _reader(elf)
    count = struct.unpack('<I', read(syms['fw89_exports_count'].value, 4))[0]
    table = syms['fw89_exports'].value
    exports = []
    for i in range(count):
        name_p, addr, structs = struct.unpack('<IIQ', read(table + 16 * i, 16))
        exports.append((cstr(name_p), addr, structs))
    def standins(table):
        # In an image with fixed slots, theirs (tools/sdk/slots.py).
        found = {name: syms.get(f'fw89_slot_{fn}') or syms.get(fn) for name, fn in table.items()}
        return {name: s.value for name, s in found.items() if s}
    threads, tracked = standins(THREADS), standins(TRACKED)
    abi_count = struct.unpack('<I', read(syms['fw89_abi_structs_count'].value, 4))[0]
    abi = []
    for i in range(abi_count):
        name_p, version_, minimum = struct.unpack(
            '<IHH', read(syms['fw89_abi_structs'].value + 8 * i, 8))
        abi.append((cstr(name_p), version_, minimum))
    fw = []
    if 'fw89_fw_exports_count' in syms:
        fcount = struct.unpack('<I', read(syms['fw89_fw_exports_count'].value, 4))[0]
        for i in range(fcount):
            name_p, addr, mask = struct.unpack('<IIQ', read(syms['fw89_fw_exports'].value + 16 * i, 16))
            name = cstr(name_p)
            fw.append((name, threads.get(name, addr), mask))
    lines = [f'core-version {version}', f'core-id {CORE_ID}',
             'data-window {:#x} {:#x}'.format(*DATA_WINDOW),
             'hot-window {:#x} {:#x}'.format(*HOT_WINDOW)]
    lines += [f'abi {n} {v} {m}' for n, v, m in abi]
    for name, addr, structs in exports:
        extra = f' {tracked[name]:#x}' if name in tracked else ''
        lines.append(f'export {name} {threads.get(name, addr):#x} {structs}{extra}')
    lines += [f'fwexport {name} {addr:#x} {mask}' for name, addr, mask in fw]
    return '\n'.join(lines) + '\n'


def items_of(path):
    """A package file as storetool commands: [("install", elf_bytes, bundle) or
    ("res", bundle, [(name, bytes)])]."""
    return items_in(Path(path).read_bytes())


def items_in(data):
    if data[:4] != b'PK\x03\x04':
        return [('install', data, None)]
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        man = dict(line.split('=', 1) for line in z.read('manifest').decode().splitlines()
                   if '=' in line)
        if man.get('fw89-package') != '2':
            raise ValueError('expected fw89-package=2')
        bundle = man['name']
        names = [n for n in z.namelist() if not n.startswith('share/')]
        inner = [n for n in names if n.endswith('.pkg89')]
        if inner:
            return [item for n in inner for item in items_in(z.read(n))]
        out = [('install', z.read(n), bundle) for n in names if n.endswith(('.elf', '.so'))]
        out += [('bin', z.read(n), bundle) for n in names if n.startswith('modules/') and n.endswith('.bin')]
        files = [(n[len('share/'):], z.read(n)) for n in z.namelist()
                 if n.startswith('share/') and not n.endswith('/')]
        if files:
            out.append(('res', bundle, files))
    return out


def install(image, base, spans, core_text, packages, shift=0, extra=(), first=0, managed=False):
    """Installs PACKAGES (.elf, .so or .pkg89 paths) into IMAGE (a bytearray of the flash from BASE)
    in its SPANS ([(start, size, block, readonly)]); returns storetool's output. The records get a
    stamp of the core and the packages: the phone prefers them to copies another file left above it. FIRST: the
    first record's number, for a file that covers only a part of the area."""
    tool = storetool()
    with tempfile.TemporaryDirectory(prefix='appstore-') as tmp:
        tmp = Path(tmp)
        (tmp / 'core.txt').write_text(core_text)
        (tmp / 'image.bin').write_bytes(image)
        cmds = []
        n = 0
        for pkg in packages:
            for item in items_of(pkg):
                if cmds:
                    cmds.append(',')
                if managed and item[0] != 'bin':
                    digest = hashlib.sha256()
                    for key, body in ([('', item[1])] if item[0] == 'install' else item[2]):
                        digest.update(key.encode() + b'\0' + hashlib.sha256(body).digest())
                    cmds += ['receipt', digest.hexdigest()[:32], ',']
                if item[0] in ('install', 'bin'):
                    f = tmp / f'm{n}.elf'
                    f.write_bytes(item[1])
                    cmds += [item[0], str(f)] + ([item[2]] if item[2] else [])
                else:
                    cmds += ['res', item[1]]
                    for name, body in item[2]:
                        f = tmp / f'r{n}'
                        n += 1
                        f.write_bytes(body)
                        cmds.append(f'{name}={f}')
                n += 1
        for c in extra:
            if cmds:
                cmds.append(',')
            cmds += list(c)
        args = [str(tool), '--core', str(tmp / 'core.txt'), '--image', str(tmp / 'image.bin'),
                '--base', hex(base)]
        for start, size, block, ro in spans:
            args += ['--span', f'{start:#x}:{size:#x}:{block:#x}' + (':ro' if ro else '')]
        if managed:
            args += ['--managed']
        if shift:
            args += ['--shift', hex(shift)]
        stamp = zlib.crc32(core_text.encode())
        for pkg in packages:
            stamp = zlib.crc32(Path(pkg).read_bytes(), stamp)
        args += ['--stamp', hex(stamp or 1), '--first', str(first)]
        p = subprocess.run(args + (cmds or ['list']), capture_output=True, text=True)
        if p.returncode:
            raise RuntimeError(f'storetool failed:\n{p.stdout}{p.stderr}')
        image[:] = (tmp / 'image.bin').read_bytes()
        return p.stdout
