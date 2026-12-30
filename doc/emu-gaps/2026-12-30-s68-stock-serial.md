# S68 v31 reaches idle but does not answer the serial probe

- Phone S68, stock v31, language pack 7
- Open on pmb887x-emu 5ce5b26bc7, QEMU 09e814446e, node-sie-ffs 5d5966a

## What happens

The stock firmware reaches the expected idle screen. The serial client gets no answer to
AT at any speed or to BFC, including after the harness restarts the phone. The same failure
occurs on a fresh copy of the original v31 backup with no FW89 boot or filesystem changes.
The cause in the stock configuration, emulator or serial harness is still unknown.

## What should happen

The client should connect to OBEX and read the directory the RAM boot wrote. With S68 v52
the same test reads all nine entries and verifies the results of the interrupted write.

## Minimal reproducer

Set `FW89_FULLFLASH_S68` to the stock v31 backup. With the S68 RAM image built, run

```sh
python3 test/emu/ramboot_stock_test.py --board s68 --no-build --ballast 2048
```

For a stock-only control, run this from the FW89 root with the project Python. The harness
boots a disposable copy, checks the idle screen and tries to connect before looking for
the probe file. On the unmodified backup the file need not exist. The failure occurs
during the connection, before a file request can be sent.

```python
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, 'test/emu')
import ramboot_stock_test as stock

base = os.environ['FW89_FULLFLASH_S68']
ready = stock.ready_screen('s68', base)
with tempfile.TemporaryDirectory(dir='tmp') as work:
    copy = stock.stock_copy(base, base, Path(work).resolve())
    result = stock.node('view', 's68', copy, ready, stock.DIR, probe='fw89-stock/a.bin')
    print(result.get('error', '').splitlines()[:1])
```

## Effect on FW89

The full-disk check and the RAM boot after the power cut complete. The final check of
what stock v31 can read remains unverified. Keep the serial and file checks enabled.
