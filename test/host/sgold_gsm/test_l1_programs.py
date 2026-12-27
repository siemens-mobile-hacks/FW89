# SPDX-License-Identifier: MIT
"""FW89's TPU programs against those in every SGOLD stock with a dump (FW89_FULLFLASH_<PHONE>,
FW89_SGOLD_DUMPS), with each of the phone's two transceivers: a burst, an access burst, the neighbour monitors
and the interference measurement, event by event. And that the board data tells the right stocks apart
(tools/re/sgold_l1_programs.py, doc/hw/gsm-l1-sgold.md "The drivers' programs").

It doesn't tell which telegram stands in a slot nor which group an event is in: tools/re/sgold_l1_trace.py
compares those in the emulator, for the phone's transceiver there. MODU_INIT's words are test_l1_sgold_radio's.

    test_l1_programs.py TEST_L1_SGOLD_RADIO"""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/re'), str(ROOT / 'tools/boardgen')]
import r65_stock  # noqa: E402
import sgold_l1_programs as p  # noqa: E402
from sgold import routes  # noqa: E402

OPS = {0x4000: 'S', 0x8000: 'C'}
PROGRAMS = {'normal': p.NORMAL, 'access': p.ACCESS, 'neighbours': p.NEIGHBOURS, 'interference': p.INTERFERENCE}
FRAME = (0x3C0, 0x1000)  # the frame's own events
STATES = {'S15', 'C15'}  # the battery's and temperature's samples, which FW89 takes with the ADC's driver


def plain(op, tick, triggers):
    """Without the number of the telegram's slot, which is each firmware's own."""
    rf = triggers & 0x3F
    return op, tick, triggers & ~0x3F | (0x3F if 8 <= rf < 0x30 else rf)


def ours(binary, chip, dummy):
    out = {}
    for line in subprocess.run([binary, str(chip), str(int(dummy))], check=True, capture_output=True,
                               text=True).stdout.splitlines():
        name, *events = line.split()
        for e in events:
            op, tick, triggers = e.split(':')
            if int(triggers, 16) not in FRAME:
                out.setdefault(name, set()).add(plain(OPS[int(op)], int(tick), int(triggers, 16)))
    return out


def stock(program, sampled):
    return {plain(op, tick, triggers) for op, group, tick, triggers in p.bank(program)
            if op in 'SC' and triggers not in FRAME and triggers & 0x3F != p.UNUSED and
            (sampled or op + str(group) not in STATES)}


def main():
    dumps, wrong = routes.dumps(), 0
    if not dumps:
        print('no FW89_FULLFLASH_<PHONE> or FW89_SGOLD_DUMPS with a SGOLD dump: skipped')
        return 77
    for phone, path in dumps.items():
        found = p.drivers(path.read_bytes())
        dummy = phone in r65_stock.R65_DUMMY_BY_DRIVER
        chips = {'pmb6270': 2, 'hitachi': 1 if phone in r65_stock.R65_HD155165 else 0}
        for name, chip in chips.items():
            bits, programs = found[name]
            wanted = (0x2C if chip == 0 else 0x15) if dummy else None
            if bits != wanted:
                print(f'{phone} {name}: the stock has {bits} dummy bits, FW89 takes {wanted}')
                wrong += 1
            fw89 = ours(sys.argv[1], chip, dummy)
            for what, i in PROGRAMS.items():
                theirs = stock(programs[i], what in ('normal', 'access'))
                if theirs != fw89[what]:
                    print(f'{phone} {name}, {what}: only the stock',
                          [f'{o}@{t:X} {x:X}' for o, t, x in sorted(theirs - fw89[what], key=lambda e: e[1])],
                          'only FW89', [f'{o}@{t:X} {x:X}' for o, t, x in sorted(fw89[what] - theirs, key=lambda e: e[1])])
                    wrong += 1
        print(f'{phone}: compared')
    return wrong != 0


if __name__ == '__main__':
    sys.exit(main())
