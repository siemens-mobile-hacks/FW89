#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""services/java/src/stock_version.h names every phone of boards/images.toml (but the generic
"sgold") once, by its descriptor's model, with a two-digit version: com.siemens.OSVersion and
"SIE-<model>/<version>" exist on each (doc/java.md "System properties")."""
import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


def main():
    phones = tomllib.loads((ROOT / 'boards/images.toml').read_text())['phones']
    header = (ROOT / 'services/java/src/stock_version.h').read_text()
    entries = re.findall(r'\{"([A-Z0-9]+)", "([0-9]+)"\}', header)
    models = [m for m, _ in entries]
    want = sorted(p.upper() for p in phones if p != 'sgold')
    errors = []
    if sorted(models) != want:
        errors.append(f'models {sorted(models)} != phones {want}')
    errors += [f'{m}: version {v}' for m, v in entries if not re.fullmatch(r'[0-9]{2}', v)]
    for e in errors:
        print('FAIL', e)
    print('test_stock_version:', 'FAIL' if errors else f'ok, {len(models)} models')
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
