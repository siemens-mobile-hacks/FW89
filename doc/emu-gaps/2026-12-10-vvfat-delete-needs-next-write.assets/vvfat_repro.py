#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# RAM-boots the EL71 debug payload with a vvfat directory card, runs card file operations and
# lists the host directory afterwards. argv[1]: worktree root.
import os
import shutil
import sys
import time
from pathlib import Path

ROOT = Path(sys.argv[1])
sys.path.insert(0, str(ROOT / 'test/emu'))
import ramboot_test as rt  # noqa: E402

name = 'cardw-vvfat'
card = ROOT / 'build/run' / f'{name}-card'
if card.exists():
    shutil.rmtree(card)
card.mkdir(parents=True)
(card / 'keep.txt').write_bytes(b'keep\n' * 10)
base = os.environ['FW89_FULLFLASH_EL71']
rt.run(rt.EMU + ['start', name, '--device', 'siemens-el71', '--flash', base, '--rw', '--serial',
                 '--wait-serial', '--sdcard', card])
failures = []
ops = ['fs write /card/a.bin 65536 1', 'fs rm /card/a.bin',
       'fs write /card/b.bin 65536 2', 'fs mv /card/b.bin /card/c.bin', 'fs rm /card/c.bin',
       'fs write /card/d.bin 65536 3', 'fs mv /card/d.bin /card/e.bin',
       'fs ls /card']
try:
    rt.boot(name, ROOT / 'build/el71-ram-debug/fw89-el71.bin', 921600, rt.UI_UP['el71'], 240,
            failures)
    for op in ops:
        rt.expect(name, f'fw89 {op}', r'fs: (write|mv|rm|ls done|FAIL)[^\r\n]*\r?\n', failures)
        print('host after', op, ':', sorted(p.name for p in card.iterdir()), flush=True)
    time.sleep(5)
finally:
    rt.emu_ok('stop', name)
print('failures', failures)
print('host dir at the end:', sorted(p.name for p in card.iterdir()))
serial = (ROOT / 'build/run' / name / 'serial.log').read_text(errors='replace')
print('\n'.join(l for l in serial.splitlines() if l.startswith(('fs:', 'storaged:'))))
