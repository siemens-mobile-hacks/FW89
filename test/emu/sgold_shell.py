#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Read-only SGOLD shell, entry through a private flash overlay and the cable loader."""
import argparse
import filecmp
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageDraw

from nuttx_nsh import Console, EMU, ROOT, WINDOW_S, wadog_intervals
from ramboot_test import boot
from sgold_nsh import require, without_start_image
from key_log import board_keys, QEMU_KEYS

sys.path.insert(0, str(ROOT / 'tools/emu'))
from emu import PhoneDeadline, monitor  # noqa: E402

sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_light  # noqa: E402

sys.path.insert(0, str(ROOT))
from tools.sgold import audio  # noqa: E402

PROFILES = {
    's66': (333, 'lr38826', 24),
    's65': (323, 'lr38826', 24),
    'cx65': (341, 'lr38826', 22),
    'cx70': (322, 'lr38826', 22),
    'm65': (321, 'lr38826', 22),
    'c75': (341, 'ssd1286', 22),
    'me75': (5004, 'ssd1286', 22),
    'cx75': (5000, 'pcf8882', 24),
    'm75': (0, 'ssd1286', 24),
    'sk65': (0, 'lr38826', 60),
    'sk65ru': (0, 'lr38826', 60),
}

SIRIUS = ('cx75', 'm75')
SK65 = ('sk65', 'sk65ru')


def phone_menu_key(phone):
    """On the idle screen. The SK65's END opens the switcher (D213)."""
    return 'f2' if phone in SK65 else 'f4'


GROUPS = {'r65': [p for p in PROFILES if p not in SIRIUS + SK65],
          'sirius': SIRIUS, 'sk': SK65, 'all': list(PROFILES)}
EXPANDER_KEYS = {
    **{'QWERTY_' + chr(i): chr(i).lower() for i in range(ord('A'), ord('Z') + 1)},
    'QWERTY_SPACE': 'spc', 'QWERTY_SPACE_LEFT': 'tab', 'QWERTY_BACKSPACE': 'backspace',
    'QWERTY_ENTER': 'ret', 'QWERTY_SHIFT_LEFT': 'shift', 'QWERTY_SHIFT_RIGHT': 'shift_r',
    'QWERTY_ALT': 'alt', 'QWERTY_BLUE': 'ctrl', 'QWERTY_COMMA': 'comma', 'QWERTY_DOT': 'dot',
    'QWERTY_MINUS': 'minus', 'QWERTY_QUESTION': 'slash',
}
# FW89's key name -> the emulator's key. The CX75's, M75's and CF75's side keys have the stock's names
# in FW89 and the bsp's in the emulator (tools/boardgen/r65_stock.py R65_SIDE_KEYS).
SGOLD_KEYS = {**QEMU_KEYS, **EXPANDER_KEYS, 'PLAY_PAUSE': QEMU_KEYS['VOLUME_DOWN'],
              'CAMERA': QEMU_KEYS['VOLUME_UP']}

# Reviewed SGOLD RGB captures, excluding the variable memory and version labels.
GOLDENS = {
    'sk65': '44bcb759ab124bd03c93b95465dc5f6fd27e7effe9b0716ba710470ee942b0b9',
    'cx75': '5a386fc4f50742988eb1d8e57fa28c4466f7664fd3ea618ed7a643785e70f9a2',
    'm75': 'aefc0bb5ebac62fa091429236456a950e70c2357397e3baa6a2587542aba6a07',
    'c75': 'd48e50714af5030149262bc1767839645262d6426133bb0331039f8f0e0255c6',
    'cx65': '8ea1f78631613a6f86b5da33d6d9a27984865ef5c7aafd2aeeabf4a117eaf19f',
    'cx70': '390032b6a0cdf9ccef8fc04dc929dc02a4e976bf71d8d6c043f2cd93374e90a2',
    'm65': '67a5704672347ba6f88908bc37d63d154c001de56be52391a47d2ac82f9c8a2f',
    'me75': '4448d0e0b12111a1c425402355bc69343404024e781e764bdd63963215f6bac3',
    's65': 'd281fd358964934299afd01aaaaa20791405bb8102c7f27fffe4ae552e4d9832',
    's66': '3f262f6acc0c7c18fb1cbe3a0ed9352c75761e30e201709c54865b67d73ec9bf',
    'menu': '832001a29a5b82bd914a77a4c82f442249f1c272b8eb0609778e63303b6e33c5',
    'below': '2952b3ebedb2f9aea30b6cfc16aa03ece61174cf50cbec179085046e4a4d6f19',
}
FAULT = r'PANIC|Assertion failed|Data abort|Prefetch abort|WARN scu|shell failed|stopped:'
MEM = r'shell: keys (\d+) free (\d+) largest (\d+) stack (\d+)/(\d+)'
TICK = r'tick: \d+ ticks in \d+ GPTU0 interrupts\r?\n'  # from an interrupt, also in the middle of a line


def fullflash(profile):
    """The phone's fullflash, or None with a line that says it is skipped. Both SK65 keyboards run on
    one dump."""
    names = [f'FW89_FULLFLASH_{p.upper()}' for p in ([profile, 'sk65'] if profile == 'sk65ru' else [profile])]
    path = next((os.environ[n] for n in names if os.environ.get(n)), None)
    if not path:
        print(f'skipped {profile}: {names[0]} not set', flush=True)
        return None
    if profile == 'm65':  # tools/sgold/package.py takes no other
        with open(path, 'rb') as f:
            f.seek(0x8003C)
            if f.read(4) != b'CJKT':
                print('skipped m65: the dump has no CJKT at A008003C, so its stock does not start', flush=True)
                return None
    return Path(path)


def default_apps(flash, swap=None):
    """The kit's apps file in an S66 flash: the image's default packages (D131). SWAP: (a default
    package, the optional one that takes its room)."""
    sys.path.insert(0, str(ROOT))
    import tools.fw89 as fw89
    packages = [Path(p) for p in fw89.default_packages('sgold')]
    if swap:
        packages = [p.with_name(f'{swap[1]}.pkg89') if p.stem == swap[0] else p for p in packages]
    fw89.write_sgold_apps(ROOT / 'build/sgold/fw89-sgold.img', Path(flash), None, packages)


def dsp_started(board, image):
    """The line FW89 logs once IMAGE (bytes) has started BOARD's DSP, with the stream it must take."""
    own = audio.R65_DSP_STREAM[board]
    held = own in [audio.S66_STREAM, *audio.streams(image)]
    return (r'sgold: DSP mask 0602 accepted \d+ records, branch 0020, stream '
            + (own[:8] + r'\s*$' if held else audio.S66_STREAM[:8] + ": the S66's, this image has none"))


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def compare(name, path, screen, profile):
    out = path / f'{screen}.png'
    run(*EMU, 'shot', name, out)
    with Image.open(out) as source:
        require(source.size == (132, 176), f'unexpected display dimensions: {source.size}')
        image = source.convert('RGB')
    draw = ImageDraw.Draw(image)
    draw.rectangle((82, 0, 131, 14), fill='black')
    if screen == 'idle':
        draw.rectangle((0, 50, 131, 68), fill='black')
    if screen == 'menu':
        draw.rectangle((36, 53, 129, 66), fill='black')
    digest = hashlib.sha256(image.tobytes()).hexdigest()
    require(digest == GOLDENS[profile if screen == 'idle' else screen], f'unexpected {screen} pixels: {digest}, see {out}')


def wait(con, pattern, offset=0, timeout=20):
    deadline = PhoneDeadline(con.name, timeout)
    while True:
        log = con.text()[offset:]
        require(not re.search(FAULT, log), f'guest fault: {log[-320:]}')
        match = re.search(pattern, log) or re.search(pattern, re.sub(TICK, '', log))
        if match:
            return match
        require(not deadline.expired(), f'waiting for {pattern}: {log[-320:]}')
        time.sleep(0.025)


def trace_now(con):
    """The phone's time: the last record of its trace (--trace-time)."""
    with open(con.log.parent / 'trace.log', 'rb') as f:
        f.seek(max(0, os.fstat(f.fileno()).st_size - 4096))
        times = re.findall(rb'^\[\s*([\d.]+)\] \[', f.read(), re.M)
    return float(times[-1]) if times else 0.0


def trace_rest(con, seconds):
    """emu.phone_sleep() counts the CPU's time, which a sleeping phone hardly spends."""
    end, stop = trace_now(con) + seconds, time.monotonic() + 60 + 20 * seconds
    while trace_now(con) < end:
        require(time.monotonic() < stop, f'the phone\'s time stands still at {trace_now(con):.2f} s')
        time.sleep(.2)


def command(con, line, answer, timeout=30):
    """The match of answer after "fw89 LINE" on con's console. Sent again if the console never showed it:
    the accessory detection after a start or a charger's change takes the console's pins."""
    start = len(con.text())
    for last in (False, False, True):
        run(*EMU, 'serial', con.name, '--send', f'\\rfw89 {line}\\r')
        deadline = PhoneDeadline(con.name, 5)
        while not (heard := f'fw89 {line}' in con.text()[start:]) and not deadline.expired():
            time.sleep(.05)
        if heard or last:
            return wait(con, answer, start, timeout)


def display_info(con):
    return command(con, 'display-info', r'display: panel (\S+) (\d+)x(\d+)\D', timeout=20)


def check_input(name, con, profile, total, artifacts):
    keys = board_keys(artifacts / 's66-ram', profile) + ['END_CALL']
    require(len(keys) == len(set(keys)) == total, f'{profile} keypad size')
    bindings = SGOLD_KEYS
    if profile in SK65:
        start = len(con.text())
        monitor(name, 'qom-set /machine/peripheral/SLIDER open false')
        wait(con, 'sgold: keyboard position 2', start)
        start = len(con.text())
        monitor(name, 'sendkey q-w 300')
        for action in ('press', 'release'):
            for key in ('Q', 'W'):
                wait(con, f'sgold: QWERTY_{key} {action}', start)
        if profile == 'sk65ru':
            start = len(con.text())
            monitor(name, 'sendkey shift_r 200')
            wait(con, 'sgold: QWERTY_SHIFT_LEFT release', start)
    for key in keys:
        start = len(con.text())
        monitor(name, f'sendkey {bindings[key]} 1050')
        wait(con, f'sgold: {key} release', start)
        events = re.findall(r'sgold: (\w+) (press|long|repeat|release)', con.text()[start:])
        require([e for e in events if e[1] != 'repeat'] ==
                [(key, a) for a in ('press', 'long', 'release')], f'{key}: {events}')
        require(((key, 'repeat') in events) == (key != 'END_CALL'), f'{key}: repeat mismatch')
    if profile in SK65:
        start = len(con.text())
        monitor(name, 'qom-set /machine/peripheral/SLIDER open true')
        wait(con, 'sgold: keyboard position 1', start)
    print(f'keys: {profile} {total} keys passed', flush=True)


def exercise(name, flash, payload, cycles, profile, all_keys, artifacts):
    hwid, panel, total = PROFILES[profile]
    sirius = profile in SIRIUS
    model = 'sk65' if profile in SK65 else profile
    ram = 16 if sirius or profile in SK65 else 8
    con = Console(name)
    path = con.log.parent
    run(*EMU, 'start', name, '--device', 'siemens-' + profile, '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--trace-io', 'GPIO,PMIC', '--trace-time',
        *(['--wait-serial'] if payload else []))
    try:
        if payload:
            failures = []
            boot(name, payload, 921600, 'ui: shown home|' + FAULT, 180, failures)
            require(not failures, '; '.join(failures))
        wait(con, MEM)
        log = con.text()
        cpu = 26 if payload else 104
        require(f'board={model} hwid={hwid} cpu={cpu} os=nuttx' in log, 'unexpected board or clock')
        require('chip 1a00 rev 05, flash cs0 0089:880d 32M' in log, 'unexpected flash')
        require(f'ram={ram}M' in log, 'unexpected SDRAM')
        require('FIQ selftest OK' in log and 'diagnostic, no flash writer' in log, 'wrong build')
        require(f'sgold: display {panel} 132x176' in log, 'incorrect panel')
        require(re.search(r'rtc: 32 kHz clock (started|running)', log), 'RTC 32 kHz clock not started')
        # The stock's path on every model (doc/hw/backlight.md facts 3-5): ID, master, VBOOST_EN.
        pmic_id, master = (0x94, 0x38) if sirius else (0xFC, 0x20)
        # The RAM image switches the light on at the board's start level, a flash boot at the UI's
        # top brightness (display_backlight_set(): the CX70's is the stock's 100 %).
        level = ({'m75': 0x20} if payload else {'cx70': 0x50}).get(profile, 0x40)
        on = f'07=0d 12={level:02x} 13={level:02x} 14={master:02x}'
        require(f'light: PMIC ID={pmic_id:02x} master={master:02x}' in log, 'wrong light identification')
        if payload:
            wait(con, f'light: on {on}')
            wait(con, 'light: off 07=09 12=00 13=00', timeout=80)
        else:
            require(f'light: read {on}' in log, 'wrong light readback')
            require('shell: backlight failed' not in log, 'backlight failed')
        # The emulator buffers the trace: its file can end before what the console already shows.
        deadline = time.monotonic() + 20
        while True:
            light = stock_light.classify(stock_light.parse((path / 'trace.log').read_text(errors='replace')))
            if light and light['keypad_follows'] or time.monotonic() > deadline:
                break
            time.sleep(0.2)
        require(light and (light['boost'], light['level'], light['control_before'],
                           light['keypad_follows']) == ('vboost', level, master, True),
                f'light path differs from the stock: {light}')
        if payload:
            require('imgcheck: a ok' in log and 'imgcheck: b ok' in log, 'missing CRC checks')
        if 'input: END held' in log:
            wait(con, 'input: END released')
        if profile in SK65:
            layout = 'RU' if profile == 'sk65ru' else 'US'
            require(f'SK65 layout {layout} position 1' in log, 'wrong keyboard')
            require('cs2 0089:881c 32M' in log, 'missing second flash die')
        compare(name, path, 'idle', model)
        count = 0

        def press(key, screen):
            nonlocal count
            start = len(con.text())
            monitor(name, f'sendkey {key} 100')
            count += 1
            wait(con, f'shell: keys {count} free ', start)
            wait(con, f'ui: shown {screen} keys {count}\\b', start)

        def leave():
            if profile in SK65:
                press('f4', 'switcher')  # no other key opens it there (D213)
            press('f4', 'home')

        for step in range(cycles):
            press('kp_enter', 'menu')
            if step == 0:
                if payload:
                    wait(con, 'light: on', con.text().index('light: off'))
                compare(name, path, 'menu', profile)
            press('down', 'menu')
            if step == 0:
                compare(name, path, 'below', profile)
            press('up', 'menu')
            # The 3x4 launcher (ccc199be): About is first under * (Other).
            press('kp_multiply', 'menu')
            press('kp_enter', 'about/info')
            press('f2', 'menu')
            leave()
            if (step + 1) % 10 == 0:
                print(f'navigation: {name} {step + 1}/{cycles}', flush=True)
        press('kp_enter', 'menu')
        press('right', 'menu')  # from Other to Files, which the shell doesn't have
        press('kp_enter', r'menu\+toast')
        wait(con, f'ui: shown menu keys {count}\\b')
        leave()
        if all_keys:
            check_input(name, con, profile, total, artifacts)
    finally:
        run(*EMU, 'stop', name)
    require(filecmp.cmp(flash, path / 'flash.bin', shallow=False), 'NOR changed')
    log = con.text()
    require(log.count(f'board={model} hwid=') == 1 and not re.search(FAULT, log), 'reset or fault')
    stats = [tuple(map(int, m)) for m in re.findall(MEM, re.sub(TICK, '', log))][:count + 1]
    require([m[0] for m in stats] == list(range(count + 1)), 'missing memory samples')
    free = min(m[1] for m in stats)
    largest = min(m[2] for m in stats)
    peak = max(m[3] for m in stats)
    require(0 < peak < stats[0][4] - 256 and min(free, largest) > 3 << 20, 'memory budget')
    keys = 8 if profile in SK65 else 7  # of one round
    require(stats[cycles * keys][1] >= stats[keys][1] - 1024, 'idle heap drift')
    require((ram - 2) << 20 < free < ram << 20, 'heap inconsistent with SDRAM')
    trace = (path / 'trace.log').read_text(errors='replace')
    writes = re.findall(r'\[PMIC\] WRITE\[1\] ([0-9A-F]{2}: [0-9A-F]{2})', without_start_image(trace))
    # doc/hw/backlight.md fact 3, the stocks' light-on: the master, VBOOST_EN, both sinks.
    expected = ['0C: 06', f'14: {master:02X}', '07: 0D', f'12: {level:02X}', f'13: {level:02X}']
    if payload:
        from sgold_nsh import check_s66_ram_light
        check_s66_ram_light(trace, wake=True, master=master, level=level)
    else:
        require(writes == expected, f'wrong backlight or extra PMIC writes: {writes[:12]}')
    intervals = wadog_intervals(trace)
    require(intervals and min(intervals) >= WINDOW_S[0] and max(intervals) <= WINDOW_S[1],
            f'watchdog gap: {intervals[:5]}')
    require(cycles < 100 or sum(intervals) >= 60, 'less than 60 s scheduled operation')
    print(f'PASS {name}: {cycles} cycles, minimum free {free}, largest {largest}, '
          f'stack {peak}/{stats[0][4]}, NOR unchanged', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', required=True)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--cycles', type=int, default=100)
    parser.add_argument('--profile', choices=[*PROFILES, *GROUPS], default='s66')
    parser.add_argument('--all-keys', action='store_true')
    parser.add_argument('--only', choices=['flash', 'ram'])
    parser.add_argument('--artifacts', type=Path, help='frozen build tree for --no-build')
    args = parser.parse_args()
    if args.artifacts and not args.no_build:
        parser.error('--artifacts requires --no-build')
    artifacts = args.artifacts.resolve() if args.artifacts else ROOT / 'build'
    require(args.cycles > 0, 'expected at least one cycle')
    bases = {p: fullflash(p) for p in GROUPS.get(args.profile, [args.profile])}
    profiles = [p for p in bases if bases[p]]
    if not profiles:
        sys.exit(77)
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='sgold-shell-') as tmp:
        for mode in ('flash', 'ram'):
            if args.only and mode != args.only:
                continue
            cable = mode == 'ram'
            if not args.no_build:
                run(sys.executable, 'tools/fw89.py', 'build', '--board', args.board,
                    *(['--ram'] if cable else []))
            for profile in profiles:
                base = bases[profile]
                flash = Path(tmp) / f'{profile}-{mode}.bin'
                if cable:
                    shutil.copyfile(base, flash)
                    payload = artifacts / 's66-ram/fw89-s66.bin'
                    if profile in SK65:
                        source = payload
                        payload = Path(tmp) / f'{profile}-layout.bin'
                        run(sys.executable, 'tools/sgold/package.py', '--board', profile,
                            '--ram', '--base', base, '--image', source, '--out', payload)
                else:
                    payload = None
                    run(sys.executable, 'tools/sgold/package.py', '--board', profile,
                        '--base', base, '--image', artifacts / 's66/fw89-s66.img', '--out', flash)
                exercise(f'{args.name}-{profile}-{mode}', flash, payload, args.cycles,
                         profile, args.all_keys, artifacts)
                flash.unlink()



if __name__ == '__main__':
    try:
        main()
    except (OSError, subprocess.CalledProcessError, ValueError) as exc:
        sys.exit(f'FAIL SGOLD: {exc}')
