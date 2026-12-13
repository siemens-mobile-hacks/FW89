#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Dial the local web relay's 300 echo service twice, with real keypad and sound paths.

PMB887X_EMU must be a launcher for the native web QEMU fork. Set FW89_GSM_RELAY to
the local gsmrelay/smsrelay/relay.py. No remote service or physical radio is used.
"""
import argparse
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import time
import wave

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'third_party/siegsm/test/emu'))
import gsmnet_audio as audio  # noqa: E402
from gsmnet_pair import Failure, Phone, SKIP, check, emu, flash_for, read, sustain  # noqa: E402


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def wait_relay(process, log, offset, text, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline and process.poll() is None:
        if text in read(log, offset):
            return
        time.sleep(0.2)
    raise Failure(f'expected {text!r}, see {log}')


def check_tone(phone, source, label, start, end):
    try:
        low, high = audio.levels(phone.wav, start, end, source)
    except (OSError, ValueError) as error:
        raise Failure(str(error)) from error
    print(f'{phone.board}: {label} {audio.TONES[source]} Hz low {low:.2f} high {high:.2f}')
    if high < 8 or high < 10 * low:
        raise Failure(f'{phone.board}: missing or ungated {label}')


def call(phone, relay, log, index):
    print(f'{phone.board}: 300 attempt {index}', flush=True)
    phone.pos = phone.log.stat().st_size
    offset = log.stat().st_size
    phone.press('3', '0', '0', 'f3')
    phone.await_line('telephony: call outgoing dialing 300')
    phone.await_line('telephony: call outgoing active 300')
    phone.await_line('audiod: handset call on 0')
    phone.shot(log.parent, f'active-{index}')
    if index == 1:
        # The greeting comes from the relay. The bot records 300 uplink frames
        # and plays them back after the local microphone has gone quiet.
        wait_relay(relay, log, offset, 'playing back 6.0 s', 90)
        start = phone.wav.stat().st_size
        sustain([phone], 7)
        phone.recordings.append((start, phone.wav.stat().st_size))
    else:
        sustain([phone], 3)
    if 'telephony: call ended' in read(phone.log, phone.pos):
        raise Failure('call dropped before End')
    phone.pos = phone.log.stat().st_size
    phone.press('f4')
    # CC RELEASE from the web cell carries no cause. Check our DISCONNECT at the relay.
    phone.await_line(r'telephony: call ended \(cause (?:0|16)\)')
    wait_relay(relay, log, offset, 'DISC cause 16', 15)
    phone.await_line('audiod: handset call off 0')
    phone.press('kp_enter')
    phone.await_line('ui: shown home keys')
    phone.await_line(r'telephony: tch end .* bad=0')
    phone.await_line(r'telephony: registered .* signal [0-9]', timeout=120)
    wait_relay(relay, log, offset, 'channel end (normal)', 20)
    trace = read(log, offset)
    if trace.count('phone -> CC SETUP') != 1 or 'phone -> CC CONNECT ACK' not in trace:
        raise Failure(f'expected one SETUP and a CONNECT ACK, see {log}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', default='gsm-relay')
    parser.add_argument('--board', choices=['el71', 's75'], default='el71')
    parser.add_argument('--relay', type=Path, default=os.environ.get('FW89_GSM_RELAY'))
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--flash', type=Path, help='debug emulator fullflash')
    group.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.relay:
        print('skipped: set FW89_GSM_RELAY and use the web fork launcher')
        return SKIP
    if not re.fullmatch('[a-zA-Z0-9_-]+', args.name):
        parser.error('invalid instance prefix')
    if not args.relay.is_file():
        parser.error('missing relay.py')
    if args.no_build and not os.environ.get(f'FW89_FULLFLASH_{args.board.upper()}'):
        print(f'skipped: need {args.board} fullflash')
        return SKIP
    flash = args.flash or flash_for(args.board, args.name)
    phone = Phone(args.name, args.board, '1000', flash.resolve())
    folder = ROOT / 'build' / 'run' / f'{phone.name}-relay'
    folder.mkdir(parents=True, exist_ok=True)
    log = folder / 'relay.log'
    pcm = folder / 'mic.pcm'
    audio.microphone(pcm, args.board)
    # The web microphone loops. End the test signal at 10.5 s, then keep
    # silent well beyond both calls so local sidetone cannot pass as echo.
    pcm.write_bytes(pcm.read_bytes() * 4 + bytes(120 * 8000 * 2))
    os.environ['PMB887X_MIC_FILE'] = str(pcm)
    peer = 's75' if args.board == 'el71' else 'el71'
    tone = folder / 'greeting.pcm'
    audio.microphone(tone, peer)
    prompt = folder / 'greeting.wav'
    with wave.open(str(prompt), 'wb') as wavefile:
        wavefile.setparams((1, 2, 8000, 0, 'NONE', ''))
        wavefile.writeframes(tone.read_bytes() * 2)
    port = free_port()
    with log.open('w') as stream:
        relay = subprocess.Popen([sys.executable, '-u', args.relay.resolve(), '--port', str(port),
                                  '--allow', '127.0.0.1', '--pic-host', '127.0.0.1:0',
                                  '--prompt', prompt, '--balances', folder / 'balances.json'], cwd=folder,
                                 stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT)
        try:
            wait_relay(relay, log, 0, f'listening on {port}', 20)
            check(emu, 'start', phone.name, '--device', f'siemens-{args.board}', '--flash',
                  phone.flash, '--serial', '--wav', '--gsm', 'off', '--',
                  '-machine', 'pmb887x,gsm-network=gsm0',
                  '-chardev', f'socket,id=gsmrelay,host=127.0.0.1,port={port},reconnect-ms=2000',
                  '-object', 'gsm-bts,id=gsm0,relay=gsmrelay')
            try:
                phone.wake()
                phone.await_line(r'telephony: registered .* signal [1-9]', timeout=300)
                for index in (1, 2):
                    call(phone, relay, log, index)
            finally:
                emu('stop', phone.name)
        finally:
            relay.terminate()
            relay.wait(timeout=10)
    check_tone(phone, args.board, 'echo', *phone.recordings[0])
    check_tone(phone, peer, 'greeting', audio.HEADER, audio.HEADER + 6 * audio.RATE * 4)
    print(f'PASS {args.board} 300 microphone echo, normal clearing, re-registration and redial')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Failure as error:
        print(f'FAIL {error}')
        sys.exit(1)
