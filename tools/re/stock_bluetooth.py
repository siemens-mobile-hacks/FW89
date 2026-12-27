#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What an SGOLD stock tells its Bluetooth controller, the PMB8761 BlueMoon, read from its own run
(facts only: doc/hw/bluetooth-stock.md, "BlueMoon start" and "BlueMoon sleep").

    tools/re/stock_bluetooth.py FULLFLASH...                 the register writes and commands
    tools/re/stock_bluetooth.py --check FULLFLASH...         also compare them with FW89's (SEQUENCE)
    tools/re/stock_bluetooth.py --check --sleep FULLFLASH... the same for the controller's sleep
    tools/re/stock_bluetooth.py --fault greeting FULLFLASH   what the stock does when that goes wrong

Boots a copy of each dump in pmb887x-emu ($PMB887X_EMU, through tools/emu/emu.py) with a virtual SIM
and tools/emu/bluemoon_peer.py as the controller, switches Bluetooth on in the phone's menu (KEYS)
and lists what the phone writes to USART1, its pins, CLK32 and the PMIC's register 58, with the
commands it sends, until it gives up or --seconds have passed. The phone's address and radio settings
are never shown, nor a paired device's address. Without --sleep the controller doesn't say that it is ready
after HCI Reset: the stock then stops there and closes the line, which shows its close too.

--fault: greeting (the controller stays silent), answer (no answer to the UART settings), status (the
UART settings are refused), event (no completion event after them), restart (none after the restart).
--shots DIR keeps the screen after each key, for a phone whose menu differs.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stock_light  # noqa: E402

ROOT = stock_light.ROOT
sys.path.insert(0, str(ROOT / 'tools/emu'))
from bluemoon_peer import BlueMoon, event, phone_wire  # noqa: E402


def setup(ok, row):
    """Menu, Setup, Connectivity (after so many rows), Bluetooth's switch."""
    return f'f4 {ok} right down {ok} ' + 'down ' * row + f'{ok} down down down {ok} f1'


KEYS = {
    's65': setup('ret', 7), 'sp65': setup('ret', 7),
    'cx75': setup('ret', 7), 'm75': setup('ret', 7),
    's66': 'f2 f4 f4 f4 f1 right down ret ' + 'down ' * 11 + 'ret ret down down ret f1',
    'sk65': 'kp_divide:2500 ' + setup('home', 6),
}
# Phone seconds before the first key: the SK65 has to have locked its keypad, which the first key undoes.
BOOT = {'sk65': 110}
REGISTERS = {
    'F1800000': 'CLC', 'F1800010': 'CON', 'F1800014': 'BG', 'F1800018': 'FDV', 'F1800050': 'WHBCON',
    'F180005C': 'FCCON', 'F1800040': 'RXFCON', 'F1800044': 'TXFCON', 'F4300060': 'RXD', 'F4300064': 'TXD',
    'F4300068': 'RTS', 'F430006C': 'CTS', 'F43000C4': 'WAKEUP', 'F4300104': 'IRDA_SD',
}
CALL = (0x20, 1, 2, 3, 4, 5, 6, 1)  # Page Scan Repetition Mode Change, which asks for nothing
WRITE = re.compile(r'\[ *([0-9.]+)\] \[\w+\] +WRITE\[\d\] (\w+): (\w+)')

# FW89's own writes, hal/src/usart/bt_uart.c (test/host/hal/test_bluetooth_sgold.c checks them there).
# Values as the stock's; what is left out of the stock's own list is named in simplify().
OPEN = ['CLK32=1', 'CLC=200', 'RXD=201', 'TXD=210', 'CTS=201', 'RTS=210', 'IRDA_SD=700', 'WHBCON=20',
        'CON=8801', 'RXFCON=103', 'TXFCON=103', 'BG=9', 'FDV=16B', 'FCCON=613', 'WAKEUP=500', 'RESET=2',
        'RESET=6']
FAST = ['BG=2', 'FDV=1B3']
CLOSE = ['CLK32=0', 'CON=0', 'WHBCON=710', 'FCCON=0', 'RXFCON=103', 'TXFCON=103', 'CLC=0',
         'RESET=2']
# What FW89 does differently: it lets USART1 report lost bytes (CON's OEN), and drops what the line of
# a controller in reset gave.
OPEN_FW89 = [w.replace('CON=8801', 'CON=8881') if w[:4] == 'CON=' else w for w in OPEN] + ['RXFCON=103', 'WHBCON=400']
# USART1 stopped and started around the controller's sleep, and the line that wakes it ("BlueMoon sleep").
FLUSH = ['RXFCON=103', 'TXFCON=103']
STOP = ' '.join(['BG=0', 'FDV=0'] + FLUSH)
WAKE = ' '.join(['BG=2', 'FDV=1B3'] + FLUSH + ['WAKEUP=700', 'WAKEUP=500'])
WAKE_FW89 = ' '.join(['BG=2', 'FDV=1B3'] + FLUSH + ['WHBCON=400', 'WAKEUP=700', 'WAKEUP=500'])
# What follows HCI Reset and the event after it, on all but the S66.
FC22 = ['fc11 0100', 'fc22 00', 'fc24', 'fc11 0001']
SLEEP_COMMANDS = ['fc07 01', 'fc0b', 'fc0c', 'fc07 01', 'fc0b']
COMMANDS = ['fc11 0100', 'fc8d 42eb8000', 'fc8d 42ec8000', 'fc1e record', 'fc1f record', 'fc89 1a0122',
            'fc11 0001', '0c03']


def writes(trace, clock_shared=False):
    """(time, name, value) from the menu's switch-on: the last time CLK32 comes on before a run of USART1
    writes that opens it. The stock's initialisation at boot, which only closes it, comes before. With
    clock_shared something else holds CLK32: it is left out, and the list starts at USART1's clock."""
    out, clock = [], None
    for line in trace.splitlines():
        m = WRITE.match(line)
        if not m:
            continue
        t, address, value = float(m[1]), m[2], int(m[3], 16)
        if address == 'F45000AC':
            bit = value >> 24 & 1
            if clock is not None and bit != clock and not clock_shared:
                out.append((t, 'CLK32', bit))
            clock = bit
        elif address == '58':
            out.append((t, 'RESET', value))
        elif address in REGISTERS:
            out.append((t, REGISTERS[address], value))
    opened = next((i for i, (_, n, v) in enumerate(out) if (n, v & ~0x80) == ('CON', 0x8801)), len(out))
    start = ('CLC', 0x200) if clock_shared else ('CLK32', 1)
    first = next((i for i in range(opened - 1, -1, -1) if out[i][1:] == start), opened)
    return out[first:]


def simplify(steps):
    """The stock's list without the steps that change nothing: a pin's or FCCON's value on the way to its
    last one or the one it has, its automatic baud detection (BG = 0, RXFCON = 101), which it overwrites within a
    microsecond without starting, and a second identical setting of the rate."""
    pins = ('RXD', 'TXD', 'RTS', 'CTS', 'WAKEUP', 'IRDA_SD', 'FCCON')
    out, last = [], {}
    for i, (t, name, value) in enumerate(steps):
        # Driven high by hand either way; the CX75's version 25 takes the pull-down off again.
        if (name, value) == ('IRDA_SD', 0x4710):
            value = 0x700
        later, before = steps[i + 1:i + 60], steps[max(i - 60, 0):i]
        if name in pins and any(n == name and s - t < 1e-4 for s, n, _ in later):
            continue
        if (name, value) in (('BG', 0), ('RXFCON', 0x101), ('TXFCON', 0x101)):
            continue
        if name in ('BG', 'FDV') and any(n == name and v == value and t - s < 1e-4 for s, n, v in before):
            continue
        if name in pins and last.get(name) == value:
            continue
        last[name] = value
        out.append((t, name, value))
    return out


def split(steps):
    """(the steps without the controller's sleep, the sleep's): from USART1's first stop to its close."""
    first = next((i for i, s in enumerate(steps[:-1]) if s[1:] == ('BG', 0) and steps[i + 1][1:] == ('FDV', 0)), None)
    if first is None:
        return steps, []
    last = next((i for i in range(first, len(steps)) if steps[i][1:] in (('CLK32', 0), ('CON', 0))), len(steps))
    return steps[:first] + steps[last:], steps[first:last]


def sleeps(steps):
    """The sleep's steps as text, without what changes nothing: CON and FCCON, saved and put back, and the
    line set low once more."""
    out, line = [], 0x500
    for _, name, value in steps:
        if name in ('CON', 'FCCON', 'KP_IN6') or (name == 'WAKEUP' and value == line):
            continue
        line = value if name == 'WAKEUP' else line
        out.append(f'{name}={value:X}')
    return ' '.join(out)


def check_sleep(steps, commands, phone, fw89=False):
    """Problems of a run in which the controller slept and called the phone."""
    text, wake = sleeps(split(steps)[1]), WAKE_FW89 if fw89 else WAKE
    problems = []
    # The CX75 and M75 give the controller 62.5 ms, which the played one can miss on a loaded host: FC0C again.
    line = ' WAKEUP=700 WAKEUP=500'
    while line + line in text:
        text = text.replace(line + line, line)
    # The close can come between such an FC0C and its FF 0D.
    if not re.fullmatch(f'({STOP} {wake} ?)+(WAKEUP=700|{STOP})?', text):
        problems.append(f'sleep: written {text}, expected {STOP} {wake} in turn')
    rest = commands[len(COMMANDS):]
    want = ([] if phone == 's66' else FC22) + ['1001']
    if rest[:len(want)] != want:
        problems.append(f'after HCI Reset: {rest[:5]}, expected {want}')
    after = [c for c in rest if c.startswith(('fc07', 'fc0b', 'fc0c'))]
    after = [c for i, c in enumerate(after) if c != 'fc0c' or after[i - 1] != c]
    if after[:len(SLEEP_COMMANDS)] != SLEEP_COMMANDS:
        problems.append(f'sleep: commands {after}')
    return problems


def command(packet):
    op, data = packet[1] | packet[2] << 8, packet[4:].hex()
    hidden = {0xfc1e: 'record', 0xfc1f: 'record', 0xc13: 'name', 0x405: 'device', 0x419: 'device'}
    return f'{op:04x} {hidden.get(op, data)}'.strip()


def run(path, phone, args):
    name = f'{ROOT.name}-stock-bt-{phone}-{os.getpid()}'
    emu = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    # Without the event after HCI Reset the stock stops there and closes the line after a while.
    fault = {None: {} if args.sleep else {'quiet': {0x0c03}}, 'greeting': {'mute': True}, 'answer': {'drop': {0xfc1e}},
             'status': {'refuse': {0xfc1e: 1}}, 'event': {'quiet': {0xfc1e}},
             'restart': {'quiet': {0xfc11}}}[args.fault]
    run_dir = ROOT / 'build/run' / name
    device = f'siemens-{phone}'
    quiet = {'cwd': ROOT, 'stdout': subprocess.DEVNULL}
    (ROOT / 'build').mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='sbt-') as d:
        line = Path(d) / 'usart1.sock'
        with BlueMoon(line, run_dir / 'trace.log', **fault) as chip:
            chip.wake_phone = phone_wire(name)
            subprocess.run(emu + ['start', name, '--device', device, '--flash', str(path), '--sim', 'virtual',
                                  '--trace-io', 'PMIC,USART1,GPIO' + ('' if args.sleep else ',CGU'), '--trace-time', '--bt-serial', str(line)],
                           check=True, **quiet)
            try:
                subprocess.run(emu + ['wait', name, '--seconds', str(args.boot_seconds or BOOT.get(phone, 60))], check=True, **quiet)
                for i, key in enumerate(KEYS[phone].split()):
                    subprocess.run(emu + ['key', name, key], check=True, **quiet)
                    subprocess.run(emu + ['wait', name, '--seconds', '1'], check=True, **quiet)
                    if args.shots:
                        args.shots.mkdir(parents=True, exist_ok=True)
                        subprocess.run(emu + ['shot', name, str(args.shots / f'{phone}-{i:02}.png')], **quiet)
                subprocess.run(emu + ['wait', name, '--seconds', str(args.seconds)], check=True, **quiet)
                if args.sleep:
                    if not chip.asleep:
                        raise ValueError(f'{phone}: the controller was not sent to sleep')
                    chip.send(event(*CALL))
                    subprocess.run(emu + ['wait', name, '--seconds', '10'], check=True, **quiet)
                    if chip.early:
                        raise ValueError(f'{phone}: packets for a sleeping controller')
            finally:
                subprocess.run(emu + ['stop', name], **quiet)
            text = (run_dir / 'trace.log').read_text(errors='replace')
            shutil.rmtree(run_dir, ignore_errors=True)
            return writes(text, args.sleep), [command(p) for _, p in chip.packets]


def check(steps, commands, fw89=False, clock_shared=False, closed=True):
    """Problems of a run without a fault: the stock's list isn't what FW89 does, or FW89's own run isn't."""
    got = [f'{n}={v:X}' for _, n, v in simplify(split(steps)[0])]
    problems = []
    for what, want in (('open', OPEN_FW89 if fw89 else OPEN), ('fast', FAST),
                       *([('close', CLOSE)] if closed else [])):
        if clock_shared:
            want = [w for w in want if not w.startswith('CLK32')]
        part, got = got[:len(want)], got[len(want):]
        if part != want:
            problems.append(f'{what}: written {" ".join(part)}, expected {" ".join(want)}')
    if commands[:len(COMMANDS)] != COMMANDS:
        problems.append(f'commands: {commands}')
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--sleep', action='store_true',
                        help='the controller sleeps, calls the phone once and sleeps again')
    parser.add_argument('--fault', choices=('greeting', 'answer', 'status', 'event', 'restart'))
    parser.add_argument('--boot-seconds', type=float, help='phone seconds before the first key (default 60, SK65 110)')
    parser.add_argument('--seconds', type=float, default=60, help='phone seconds after the last key')
    parser.add_argument('--shots', type=Path)
    parser.add_argument('--raw', action='store_true', help='every write, nothing left out')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    failed = 0
    for path in args.fullflash:
        phone = stock_light.phone_of(path)
        print(f'== {phone} {Path(path).name}')
        if phone not in KEYS:
            print('no BlueMoon phone')
            continue
        steps, commands = run(path, phone, args)
        shown = steps if args.raw else simplify(steps)
        for t, name, value in shown:
            print(f'{t - shown[0][0]:10.4f} {name}={value:X}')
        print('commands:', ', '.join(commands), flush=True)
        if args.check:
            for problem in check(steps, commands, clock_shared=args.sleep, closed=not args.sleep) + \
                    (check_sleep(steps, commands, phone) if args.sleep else []):
                print('MISMATCH', problem)
                failed = 1
    return failed


if __name__ == '__main__':
    sys.exit(main())
