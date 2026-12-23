#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make Siemens web-tools Flasher buffers offline from the owner's stock backup of a layout-A
SGOLD phone (S66, S65, SL65, CX65, CX70, M65): FW89's startup block and body, and the undo."""
import argparse
import hashlib
from pathlib import Path
import struct
import sys
import tempfile

if __package__:
    from .audio import embedded, resources
    from .full import BODY, BOOT_END, START, package, write_new
    from .layout_plan import APPS, CHANGED_RANGES, SECTOR
    from .package import LAYOUT_A, R65, check_base, check_descriptors
else:
    from audio import embedded, resources
    from full import BODY, BOOT_END, START, package, write_new
    from layout_plan import APPS, CHANGED_RANGES, SECTOR
    from package import LAYOUT_A, R65, check_base, check_descriptors

# The boards whose stock layout (A) and descriptor offsets are verified (package.R65).
BOARDS = tuple(b for b in LAYOUT_A if b in R65)
# Where every SGOLD bootcore looks for the service hook (doc/hw/uart-boot.md facts 29-31).
HEADER = 0xA0080100
LS_MAGIC = 0x534C0200
# Layout A's crash log sector (doc/hw/sgold-flash.md "Crash log"). FW89 arms it only blank, so
# stock bytes there (patches of the stock OS) are erased by the install and put back by the undo.
CRASHLOG = (0x17E0000, 0x1800000)
CRASHLOG_PARTS = ('install/3-crashlog_From_017E.bin', 'undo-os-only/3-crashlog_From_017E.bin')

# The undo's last part: packages in the apps area (D111) replace the stock OS there. Its number
# follows the crash log's when there is one.
APPS_PARTS = ('undo-os-only/3-apps_From_0100.bin', 'undo-os-only/4-apps_From_0100.bin',
              'install/3-apps_From_0100.bin', 'install/4-apps_From_0100.bin')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def bootcore_hook(base):
    """The bootcore's own code passes HEADER to its service-hook check, and the stock keeps a valid
    header there (tools/re/stock_bootsvc.py): FW89's header in the same place then answers the
    bootcore after the install. Refused otherwise."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 're'))
    import stock_bootsvc
    if stock_bootsvc.bootcore_version(base) not in (0x0200, 0x0202):
        raise ValueError('not a BC65 0200/0202 bootcore')
    _, found = stock_bootsvc.header_addresses(base)
    if not found or {f['header'] for f in found} != {HEADER}:
        raise ValueError(f'the bootcore does not check the service hook at {HEADER:#x}')
    stock = stock_bootsvc.stock_header(base, HEADER)
    if not stock or not stock['valid'] or struct.unpack_from('<I', base, HEADER - 0xA0000000)[0] != LS_MAGIC:
        raise ValueError(f'no stock service hook {LS_MAGIC:#x} at {HEADER:#x}')


def prepare(base, image, out, readback=None, recover=None, board='s66', apps=None):
    """apps: the apps area with the default packages (fw89.py flash --board s66 --apps-out), written
    last by the install; without it the area keeps the stock's bytes, which FW89 takes as empty."""
    if apps is not None and len(apps) != APPS[1] - APPS[0]:
        raise ValueError(f'the apps file is not {APPS[1] - APPS[0]:#x} bytes')
    if apps is not None and recover is not None:
        raise ValueError('--recover writes the stock back and takes no apps file')
    if board not in BOARDS:
        raise ValueError(f'{board}: not a verified layout-A board ({", ".join(BOARDS)})')
    if recover is not None and board != 's66':
        raise ValueError('--recover is for the S66 pooled disk only')
    check_base(board, base)
    check_descriptors(board, base)
    bootcore_hook(base)
    # New images carry the checked route and stream in the firmware bank. Legacy images still
    # depend on the owner's original S66 NOR contents.
    if board == 's66' and not embedded(image):
        resources(base)
    with tempfile.TemporaryDirectory() as directory:
        target = Path(directory) / 'emulator.bin'
        package(board, base, image, target)
        installed = target.read_bytes()
    end = (START + len(image) + SECTOR - 1) // SECTOR * SECTOR
    spans = [('body', BODY, end), ('startup', START, BOOT_END)]
    start, stop = CRASHLOG
    if recover is None and base[start:stop] != b'\xff' * (stop - start):
        if installed[start:stop] != base[start:stop]:
            raise ValueError('the crash log sector changed in the package')
        installed = installed[:start] + b'\xff' * (stop - start) + installed[stop:]
        spans.append(('crashlog', start, stop))
    if apps is not None:
        installed = installed[:APPS[0]] + apps + installed[APPS[1]:]
    if readback is not None:
        if readback != installed:
            raise ValueError('full readback mismatch, do not boot')
        print('Matched the complete expected 32 MiB before first boot')
        return
    actions = [('install', installed), ('undo-os-only', base)]
    if recover is not None:
        package(board, base, image, recover, verify=True, after_run=True, pooled=True)
        installed = recover.read_bytes()
        spans = [(f'disk{i}', start, stop) for i, (start, stop) in enumerate(CHANGED_RANGES)] + spans
        actions = [('restore-original', base)]
    out.mkdir(mode=0o700)
    instructions = [
        f'{board.upper()} BC65 {struct.unpack_from("<H", base, 0x200)[0]:04X} only, this phone\'s '
        'backup only. Experimental, emulator tested only. Keep these files private.',
        ('RESTORE erases all new data. Check the fresh read against Installed first.'
         if recover else 'Check the SHA-256 of a fresh 32 MiB read against Original before installing.'),
        f'Original  {sha(base)}', f'Installed  {sha(installed)}',
        'Use Siemens web-tools Flasher. Choose one directory. Write in numerical order.',
        'Check all fields after Open File. Read back and compare each range before continuing.',
        'Do not boot between writes. Verify a full readback before first boot.',
        'Stop on any mismatch. Keep the untouched original off the handset.',
    ]
    if recover:
        instructions.append('Verify the entire result against Original before starting stock.')
    else:
        instructions.extend([
            'Undo restores the OS sectors, the apps area among them (installed packages are lost), '
            'and requires intact stock volumes.',
        ])
        if apps is not None:
            instructions.append(
                'Updating an FW89 that says "Phone memory has the old layout": do NOT write the '
                'apps file, that phone keeps its files there. Erase drives makes the new layout.')
        if board == 's66':
            instructions.append('After formatting use --recover with the complete original and a '
                                'fresh read.')
    instructions.extend(['', 'File   |   From Address   |   Size   |   Use From Offset'])
    hashes = []
    simulated = bytearray(installed if recover is not None else base)
    for action, source in actions:
        (out / action).mkdir(mode=0o700)
        with_apps = action == 'undo-os-only' or (action == 'install' and apps is not None)
        parts = spans + [('apps', *APPS)] if with_apps else spans
        for index, (part, start, stop) in enumerate(parts, 1):
            name = f'{action}/{index}-{part}_From_{start >> 16:04X}.bin'
            data = source[start:stop]
            write_new(out / name, data)
            simulated[start:stop] = (out / name).read_bytes()
            hashes.append(f'{sha(data)}  {name}')
            instructions.append(f'{name} | 0x{start:08X} | 0x{len(data):08X} | 0x00000000')
        if simulated != source:
            raise ValueError(f'{action} does not reproduce the expected fullflash')
    write_new(out / 'SHA256SUMS', ('\n'.join(hashes) + '\n').encode())
    write_new(out / 'README.txt', ('\n'.join(instructions) + '\n').encode())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=BOARDS, default='s66')
    parser.add_argument('--base', required=True, type=Path, help='original 32 MiB stock read')
    parser.add_argument('--image', required=True, type=Path, help='FW89 sgold-132x176 .img')
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--out', type=Path, help='new directory for private install and undo files')
    group.add_argument('--verify', type=Path, help='complete flash read after install before boot')
    parser.add_argument('--recover', type=Path, help='create stock restore buffers from a fresh '
                        'full read of FW89 after formatting, losing all newer data')
    parser.add_argument('--apps', type=Path, help='apps file (Music, Java, ...) to install too; '
                        'give it to --verify as well')
    args = parser.parse_args()
    if args.recover and not args.out:
        parser.error('--recover requires --out')
    try:
        prepare(args.base.read_bytes(), args.image.read_bytes(), args.out,
                args.verify.read_bytes() if args.verify else None, args.recover, args.board,
                args.apps.read_bytes() if args.apps else None)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
