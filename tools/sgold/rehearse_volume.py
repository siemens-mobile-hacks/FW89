#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S66 offline feasibility check. Only temporary files are written. No installer output."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

from .layout_plan import plan, SECTOR

NAMES = {'FFS': 'Data', 'FFS_B': 'Cache', 'FFS_C': 'Config'}


def run(base: Path, tools: Path):
    original = base.read_bytes()
    layout = plan(original)
    env = {k: v for k, v in os.environ.items() if not k.startswith('SIEFFSIMG_')}
    env['SIEFFSIMG_RO'] = '1'
    with tempfile.TemporaryDirectory(prefix='s66-merge-') as tmp:
        scratch = Path(tmp)
        tree = scratch / 'tree'
        tree.mkdir()

        def inspect(image, volume, blocks, extract):
            result = {}
            table = scratch / 'map'
            table.write_text(''.join(f'{b:x}\n' for b in blocks))
            opts = dict(env={**env, 'SIEFFSIMG_MAP': str(table)}, stderr=subprocess.PIPE)
            cmd = [tools / 'sieffsimg', image, '0', str(SECTOR), str(len(blocks)), 'SGOLD', volume, '1024']
            for row in subprocess.check_output([*cmd, 'ls'], **opts).decode().splitlines():
                path, size, kind = row.split('\t')
                if not path.startswith('/') or any(s in ('', '.', '..') for s in path[1:].split('/')):
                    raise ValueError('unsafe or ambiguous input name')
                relative = NAMES[volume] + path if extract else path[1:]
                if relative in result:
                    raise ValueError('duplicate path')
                if kind == 'd':
                    if extract:
                        (tree / relative).mkdir()
                    result[relative] = None
                elif kind == 'f':
                    out = tree / relative if extract else scratch / 'verify'
                    subprocess.run([*cmd, 'get', path, out], check=True, **opts)
                    data = out.read_bytes()
                    if len(data) != int(size):
                        raise ValueError('short file')
                    result[relative] = hashlib.sha256(data).digest()
                    if not extract:
                        out.unlink()
                else:
                    raise ValueError('unexpected entry')
            return result

        expected = {}
        for name, blocks in layout['stock'].items():
            (tree / NAMES[name]).mkdir()
            expected[NAMES[name]] = None
            volume = scratch / name
            volume.write_bytes(b''.join(original[int(b, 16):int(b, 16) + SECTOR] for b in blocks))
            entries = inspect(volume, name, range(0, len(blocks) * SECTOR, SECTOR), True)
            print(name, sum(x is not None for x in entries.values()), 'files', flush=True)
            expected.update(entries)
        single = scratch / 'combined'
        order = [int(b, 16) for b in layout['proposed_single_volume']]
        subprocess.run([tools / 'sgold-pack', tree, single, 'FFS', str(len(order))], check=True, env=env)
        packed = single.read_bytes()
        if len(packed) != layout['raw_bytes']:
            raise ValueError('unexpected output size')
        trial = bytearray(original)
        for i, off in enumerate(order):
            trial[off:off + SECTOR] = packed[i * SECTOR:(i + 1) * SECTOR]
        full = scratch / 'trial'
        full.write_bytes(trial)
        if inspect(full, 'FFS', order, False) != expected:
            raise ValueError('tree did not round-trip')
        for off in order:
            trial[off:off + SECTOR] = original[off:off + SECTOR]
        if trial != original or base.read_bytes() != original:
            raise ValueError('rollback mismatch')
        print('PASS paths, contents, non-volume bytes and offline rollback. Metadata excluded.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    parser.add_argument('--tools', type=Path, default=Path('third_party/sieffs/build'))
    args = parser.parse_args()
    run(args.base, args.tools)
