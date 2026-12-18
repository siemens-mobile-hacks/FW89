#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Report S66 MMC commands launched in a timestamped DIF,GPIO trace."""

import argparse
import re

# doc/hw/sgold-s66-card.md, serial S1D13716 register writes.
_EVENT = re.compile(
    r'^\[\s*([0-9.]+)\] \[(?:DIF|GPIO)\]\s+WRITE\[4\] [\dA-F]+: '
    r'([\dA-F]+) \((DIF_TB|GPIO_PIN(25|54|55)_\w+)\)')
_ARGUMENT = (0x6110, 0x6112, 0x6114, 0x6116)
_SEQUENCE = (*_ARGUMENT, 0x610C, 0x6104)


def writes(lines):
    """Yield complete single-register writes with a known select and RS."""
    pins = {}
    address = None
    writing = False
    for line in lines:
        match = _EVENT.match(line)
        if not match:
            continue
        time, word, _, pin = match.groups()
        value = int(word, 16)
        if pin:
            pins[int(pin)] = value >> 9 & 1
            continue
        if pins.get(54) != 0 or pins.get(55) != 1 or 25 not in pins:
            writing = False
        elif pins[25] == 0:
            writing = value == 0
            address = None
        elif writing:
            if address is None:
                address = value
            else:
                yield time, address, value
                writing = False


def launches(transactions):
    """Require fresh argument bytes, command and start in stock order."""
    values = []
    for time, address, value in transactions:
        if address == _ARGUMENT[0]:
            values.clear()
        if address != _SEQUENCE[len(values)] or value > 255:
            values.clear()
            continue
        values.append(value)
        if len(values) == len(_SEQUENCE):
            if values[4] < 64 and value in (0x40, 0x60, 0x68, 0x70):
                yield time, values[4], int.from_bytes(values[:4], 'big'), value
            values.clear()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=argparse.FileType('r', encoding='utf-8'))
    args = parser.parse_args()
    count = 0
    for time, command, argument, start in launches(writes(args.trace)):
        print(f'{time} CMD{command} arg={argument:08X} start={start:02X}')
        count += 1
    if not count:
        parser.error('no complete MMC command launches found')


if __name__ == '__main__':
    main()
