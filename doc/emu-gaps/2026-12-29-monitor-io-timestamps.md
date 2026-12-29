# Monitor reads can have decreasing I/O trace timestamps

- Phones include E71 and S68.
- Status is open. Reproduced on pmb887x-emu 4338c1f979 with QEMU 0a9c588e71 and hwdb 3bac400.

## What happens

The monitor reads three consecutive registers in one command with the CPU running.
The printed addresses advance from GPTU0_T1RCBA to GPTU0_T2 to GPTU0_T2RC0.
The virtual timestamps can go backwards within the command. These are the trace
times in seconds, in output order.

| Phone | F4900050 | F4900054 | F4900058 | Decrease |
|---|---:|---:|---:|---:|
| E71 | 13.208766810 | 13.208766762 | 13.208766762 | 48 ns |
| S68 with two Intel dies | 7.062838547 | 7.062838720 | 7.062838610 | 110 ns |

Both images used FW89 at afd987817. The effect was intermittent. On E71 one of
1,664 monitor commands had this ordering. On S68 it happened on the first of 1,792.

## What should happen

The timestamp of a later read on the same monitor connection should be at least
as large as that of the previous read. This concerns the trace time printed before
the address. The GPTU counter itself is expected to wrap.

## Minimal reproducer

Use an empty data volume and a disposable flash copy. The commands below use a
prepared unified firmware worktree with FW89_FULLFLASH_E71 set. On afd987817
add `--debug` to the flash command to select the original test image.

~~~sh
python3 tools/fw89.py flash --board e71 --no-samples --out tmp/clock-e71.bin
python3 tools/emu/emu.py start nor-lib-clock-e71 --device siemens-e71 \
    --flash tmp/clock-e71.bin --rw --serial --sim none --battery 4150 \
    --trace-io GPTU0,USART0 --trace-log GPTU0 --trace-time
python3 tools/emu/emu.py wait nor-lib-clock-e71 --serial 'fw89_main: ui 0' --timeout 150
python3 tools/emu/emu.py wait nor-lib-clock-e71 --seconds 2
python3 - <<'PY'
import socket
import time
from tools.emu import emu

name = 'nor-lib-clock-e71'
emu.serial_send(name, b'fw89 fs rate 15 8\r')
with socket.socket(socket.AF_UNIX) as s:
    s.settimeout(120)
    s.connect(str(emu.rundir(name) / 'mon.sock'))
    def prompt():
        buf = b''
        while not buf.endswith(b'(qemu) '):
            more = s.recv(65536)
            assert more
            buf += more
    prompt()
    for _ in range(1800):
        s.sendall(b'xp /3wx 0xf4900050\n')
        prompt()
        time.sleep(.008)
PY
python3 tools/emu/emu.py stop nor-lib-clock-e71
python3 - <<'PY'
import re
from pathlib import Path

rows = []
trace = Path('build/run/nor-lib-clock-e71/trace.log')
with trace.open(errors='replace') as f:
    for line in f:
        if 'PC:' in line:
            continue
        m = re.match(r'\[\s*(\d+)\.(\d{9})\] \[GPTU0\]\s+READ\[4\] F490005([048]):', line)
        if not m:
            continue
        if m[3] == '0':
            rows = []
        rows.append((m[3], int(m[1]) * 10**9 + int(m[2])))
        if [r[0] for r in rows] == ['0', '4', '8']:
            if rows[0][1] > rows[1][1] or rows[1][1] > rows[2][1]:
                print(rows)
PY
~~~

## Effect on FW89

The monitor reads cannot reliably bound the time from a timer rollover to its
acknowledgement during a file write. The HAL tests time delivery against a programmed
deadline. Guest writes to GPTU0_SRC6 give intervals between acknowledgements during
file operations. Neither test needs monitor reads of the running counter.
