#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check the first USB connection in SGOLD phones' emulator traces, a stock's or FW89's
(doc/hw/usb.md, "SGOLD phones").

    tools/emu/emu.py start NAME --device siemens-s66 --flash COPY.bin --rw --accessory none \\
        --trace-io USB,PMIC,GPIO,SCU,CGU --trace-time
    tools/emu/emu.py mon NAME 'qom-set /machine/peripheral/IO_CONNECTOR accessory usb-cable'
    tools/re/sgold_usb_trace.py build/run/NAME/trace.log...

Every trace has to have ORDER's writes in ORDER's order; the endpoints and interrupts, FW89's own there,
are left out. Prints the times in ms before the pull-up. Exits 1 after a trace that differs."""
import argparse
from pathlib import Path
import re
import sys

RELEASED = [('AC_CTS', 0x100), ('AC_DCD', 0x100), ('AC_RTS', 0x100), ('AC_RX', 0x100), ('AC_TX', 0x700)]
ORDER = [('AC_RTS', 0x003), ('AC_DCD', 0x500), ('AC_DCD', 0x700),
         ('PHASE4', 0x22), ('OSC4', 0x01), ('OSC4', 0x11), ('CLK48M', 2),
         ('SCU_RST_REQ', 0x200), ('SCU_RST_REQ', 0), ('USB_CLC', 0x100), ('USB_SWITCH_EN', 0x500),
         ('USB_CFG', 1), ('USB_CONTROL', 1), ('USB_DEVICE_ADDRESS', 0), ('USB_DEVICE_ADDRESS', 0x80),
         ('PULL_UP', 1)]
WRITE = re.compile(r'(?:\[\s*([\d.]+)\] )?\[(\w+)\]\s+WRITE\[\d+\] \w+: (\w+) \((\w+)\)')
# The fields other parts of the phone share a register with.
FIELDS = {'CGU_CON0': ('PHASE4', lambda v: v >> 24), 'CGU_CON2': ('CLK48M', lambda v: v >> 14 & 3),
          'CGU_OSC': ('OSC4', lambda v: (v >> 4 & 1) | (v >> 8 & 0x10)),
          'PMIC_SUPPLY_ENABLE_2': ('PULL_UP', lambda v: v >> 1 & 1)}


def writes(lines):
    """(ms, name, value) of every change; a repeated value of a shared field is somebody else's write."""
    last = {}
    for line in lines:
        m = WRITE.match(line)
        if not m:
            continue
        name, value = re.sub(r'^GPIO_PIN\d+_', '', m[4]), int(m[3], 16)
        if name in FIELDS:
            name, field = FIELDS[name]
            value = field(value)
            if last.get(name) == value:
                continue
            last[name] = value
        elif name.startswith('AC_') and value & 0x8000:
            continue  # the stock's driver first makes the pin an input
        elif name not in {n for n, _ in RELEASED + ORDER}:
            continue
        yield float(m[1] or 0) * 1000, name, value


def check(lines):
    seen = []
    for t, name, value in writes(lines):
        seen.append((t, name, value))
        if (name, value) == ('PULL_UP', 1):
            break
    else:
        raise ValueError('no pull-up')
    got = [(n, v) for _, n, v in seen][-len(ORDER):]
    if got != ORDER:
        raise ValueError(f'order {got}')
    first = max(i for i, (_, n, v) in enumerate(seen) if (n, v) == ('AC_RTS', 3))
    state = {n: v for _, n, v in seen[:first]}
    wrong = [(n, state.get(n)) for n, v in RELEASED if state.get(n) != v]
    if wrong:
        raise ValueError(f'pins before the cable\'s signal {wrong}')
    end = seen[-1][0]
    dcd = [t for t, n, v in seen if (n, v) == ('AC_DCD', 0x700)][-1]
    switch = [t for t, n, v in seen if (n, v) == ('USB_SWITCH_EN', 0x500)][-1]
    return f'released {end - seen[first][0]:.3f} DCD high {end - dcd:.3f} switch {end - switch:.3f}'


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('trace', type=Path, nargs='+')
    failed = False
    for trace in parser.parse_args().trace:
        try:
            with trace.open(errors='replace') as lines:
                print(trace.parent.name or trace, check(lines))
        except ValueError as e:
            failed = True
            print(trace.parent.name or trace, 'FAIL', e)
    sys.exit(failed)


if __name__ == '__main__':
    main()
