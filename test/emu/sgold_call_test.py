#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A call's sound on an emulated SGOLD phone against the phone's own stock routing script
(doc/hw/audio-scripts.md "SGOLD", "A call on SGOLD").

  test/emu/sgold_call_test.py --board s66 [--phone cx75] --name N [--no-build]

`fw89 audio call on` makes audiod take the phone for in a call, without a network. The call is then moved to
the loudspeaker, given other levels, muted, moved back and ended, and others follow. Every DSP command
and PMIC write must be what the script in the phone's fullflash ($FW89_FULLFLASH_<PHONE>) gives for the stock's
own request (tools/re/sgold_call_trace.py). The S66's last call comes in the middle of a recording at 16 kHz,
which it must end first and whose converter setting it must take back to 8 kHz. No speech: test/emu/sgold_gsmnet_call.py has a network."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from sgold_audio import with_files
from sgold_shell import Console, EMU, ROOT, default_apps, require, run, wait
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/re'), str(ROOT / 'tools/emu')]
import audio_scripts  # noqa: E402
import emu  # noqa: E402
import sgold_call_trace  # noqa: E402
from sgold import routes  # noqa: E402
from tools.sgold.full import package  # noqa: E402

STEPS = (  # console command, what the stock asks its script for
    ('call on', 'route earpiece 3'), ('call 1', 'route loudspeaker 3'), ('call-vol 4', 'volume loudspeaker 4'),
    ('call-vol 1', 'volume loudspeaker 1'), ('call -1 1', 'route loudspeaker 1 muted'),
    ('call -1 0', 'route loudspeaker 1'), ('call 0', 'route earpiece 1'), ('call off', 'over'),
    ('call on', 'route earpiece 1'), ('call off', 'over'),
    ('call on', 'route earpiece 1'), ('call off', 'over'))
RECORDED = len(STEPS) - 2  # the call that finds the microphone in use


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', choices=['s66'], default='s66')
    parser.add_argument('--phone', default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    base = os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base:
        print(f'skipped: FW89_FULLFLASH_{a.phone.upper()} not set')
        sys.exit(77)
    base, records = Path(base), a.phone == 's66'
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash = Path(directory) / 'flash.bin'
        start = base.read_bytes()
        if records:  # room on the disk, and the Recorder
            (Path(directory) / 'files/Music').mkdir(parents=True)
            start = bytes(with_files(Path(directory), start, Path(directory) / 'files'))
        package(a.phone, start, image.read_bytes(), flash)
        if records:
            default_apps(flash)
        con = Console(a.name)
        try:
            run(*EMU, 'start', a.name, '--device', f'siemens-{a.phone}', '--flash', flash, '--rw', '--serial',
                '--sim', 'none', '--gsm', 'off', '--trace-io', 'DSP,PMIC', '--trace-time')
            wait(con, r'fw89_main: ui 0', timeout=90)
            emu.phone_sleep(a.name, 3)
            for i, (command, _) in enumerate(STEPS):
                mark = len(con.text())
                if records and i == RECORDED:
                    recorded = mark
                    emu.serial_send(a.name, b'fw89 app-open recorder\r')
                    wait(con, r'app-open: OK', mark, 30)
                    emu.phone_sleep(a.name, 1)
                    emu.monitor(a.name, 'sendkey kp_enter 120')
                    wait(con, r'microphone on ok=1[^\n]* 59=03', mark, 30)
                    emu.phone_sleep(a.name, 2)
                    mark = len(con.text())
                emu.serial_send(a.name, f'fw89 audio {command}\r'.encode())
                wait(con, r'audio: call [^\n]*, PMIC [^\n]*readback=1', mark, 30)
                emu.phone_sleep(a.name, 1)
            mark = len(con.text())
            emu.serial_send(a.name, b'fw89 audio call-vol 5\r')
            wait(con, r'audio: call-vol -\d+', mark, 30)
            text = con.text()
        finally:
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    print('\n'.join(re.findall(r'audio: call[^\r\n]*', text)))
    require('script of this phone' in text, "the image has no routing script of this phone's own stock")
    require(not re.search(r'audio: call [^\n]*: -\d+, PMIC', text), 'a request failed')
    if records:
        during = text[recorded:]
        ended = re.search(r'microphone: PCM 16000 Hz, (\d+) frames', during)
        require(ended and int(ended[1]) > 100, f'nothing was recorded before the call: {ended}')
        off, route = during.find('microphone off ok=1'), during.find('audio: call route')
        require(0 < off < route, 'the call\'s route opened before the microphone was free')
        require(re.search(r'audio: call route[^\n]* 59=00', during[route:]), 'the call has the recording\'s converter rate')
        print(ended[0])
    script = audio_scripts.phone_script(audio_scripts.find_sgold_scripts(base.read_bytes()), routes.TYPES[a.phone])
    found, _ = sgold_call_trace.requests(script, audio_scripts.read_trace(con.log.parent / 'trace.log', sgold=True))
    got = [sgold_call_trace.name(entry, request) for _, entry, request, _ in found]
    want = [w for _, w in STEPS]
    require(got == want, f'requests {got}, not {want}')
    require(not any(wrong for *_, wrong in found), 'PMIC writes the script does not have: ' +
            '; '.join(str(wrong) for *_, wrong in found if wrong))
    print(f'PASS {a.phone}: every DSP command and PMIC write of {len(found)} requests as the stock\'s')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration) as exc:
        sys.exit(f'FAIL {exc!r}')
