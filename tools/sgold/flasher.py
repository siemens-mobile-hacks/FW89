#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make S66 Siemens web-tools Flasher buffers offline from the owner's stock backup."""
import argparse
import hashlib
from pathlib import Path
import tempfile

if __package__:
    from .full import BODY, BOOT_END, START, package, write_new
    from .layout_plan import MAX_RANGES, SECTOR
else:
    from full import BODY, BOOT_END, START, package, write_new
    from layout_plan import MAX_RANGES, SECTOR


def sha(data):
    return hashlib.sha256(data).hexdigest()


def prepare(base, image, out, readback=None, recover=None):
    # Firmware snapshots these two S66 resources before any writes. A different
    # stream or route would block startup even with matching partition tables.
    for lo, hi, digest in (
        (0x119d838, 0x11a04de, '7a399ec7c11c4d655f1b3e1d5423ebf3fbb0ce1b0ef11db410b86c9d15f10726'),
        (0x11a8886, 0x11aac6e, '63b53f6e21d9670d38a3f469e773bbbefae2bc24cb6849e6f74910ff866a6fce'),
    ):
        if sha(base[lo:hi]) != digest:
            raise ValueError(f'unsupported S66 audio resource at {lo:#x}')
    with tempfile.TemporaryDirectory() as directory:
        target = Path(directory) / 'emulator.bin'
        package('s66', base, image, target)
        installed = target.read_bytes()
    end = (START + len(image) + SECTOR - 1) // SECTOR * SECTOR
    spans = [('body', BODY, end), ('startup', START, BOOT_END)]
    if readback is not None:
        if readback != installed:
            raise ValueError('full readback mismatch, do not boot')
        print('Matched the complete expected 32 MiB before first boot')
        return
    actions = [('install', installed), ('undo-os-only', base)]
    if recover is not None:
        package('s66', base, image, recover, verify=True, after_run=True, pooled=True)
        installed = recover.read_bytes()
        spans = [(f'disk{i}', start, stop) for i, (start, stop) in enumerate(MAX_RANGES)] + spans
        actions = [('restore-original', base)]
    out.mkdir(mode=0o700)
    instructions = [
        'S66 BC65 0200 only. Experimental, emulator tested only. Keep these files private.',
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
            'Undo restores OS sectors only and requires intact stock volumes.',
            'After formatting use --recover with the complete original and a fresh read.',
        ])
    instructions.extend(['', 'File   |   From Address   |   Size   |   Use From Offset'])
    hashes = []
    simulated = bytearray(installed if recover is not None else base)
    for action, source in actions:
        (out / action).mkdir(mode=0o700)
        for index, (part, start, stop) in enumerate(spans, 1):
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
    parser.add_argument('--base', required=True, type=Path, help='original 32 MiB S66 stock read')
    parser.add_argument('--image', required=True, type=Path, help='FW89 S66 full .img')
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--out', type=Path, help='new directory for private install and undo files')
    group.add_argument('--verify', type=Path, help='complete flash read after install before boot')
    parser.add_argument('--recover', type=Path, help='create stock restore buffers from a fresh '
                        'full read of FW89 after formatting, losing all newer data')
    args = parser.parse_args()
    if args.recover and not args.out:
        parser.error('--recover requires --out')
    try:
        prepare(args.base.read_bytes(), args.image.read_bytes(), args.out,
                args.verify.read_bytes() if args.verify else None, args.recover)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
