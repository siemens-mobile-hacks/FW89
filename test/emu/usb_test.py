#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""USB/IP host for FW89's bulk-only disks. No kernel USB/IP client or host mounts."""
import argparse
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import data_image
import obex_test
from card_test import SGOLD as CARD_SLOT, Phone, ROOT, FW89IMG, FW89
from keys_test import role_keys

sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_accessory  # noqa: E402
from bluemoon_peer import make_flash  # noqa: E402
from phone_smoke import SGOLD  # noqa: E402

OLD_CONNECTOR = ('s75', *SGOLD)  # the stocks release the serial lines and signal on DCD, and never let go


class Host:
    def __init__(self, port, adb=False, disks=True):
        self.seq = 0
        deadline = time.monotonic() + 60
        while True:
            self.sock = socket.create_connection(('127.0.0.1', port), timeout=30)
            self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self.sock.sendall(struct.pack('!HHI32s', 0x111, 0x8003, 0, b'1-1'))
            version, reply, status = struct.unpack('!HHI', self.read(8))
            assert (version, reply) == (0x111, 3)
            if not status:
                break
            self.sock.close()
            if time.monotonic() > deadline:
                raise TimeoutError('USB device did not enumerate')
            time.sleep(0.1)
        dev = self.read(312)
        bus, num = struct.unpack_from('!II', dev, 288)
        self.device = (bus << 16) | num
        length = 55 if adb else 32
        config = self.transfer(0, length, struct.pack('<BBHHH', 0x80, 6, 0x0200, 0, length))
        assert config[14:17] == bytes((8, 6, 0x50) if disks else (0xff, 0x42, 1)), config
        self.interfaces = config[4]
        self.out_ep, in_addr = config[20], config[27]
        assert (self.out_ep, in_addr) == (2, 0x81)
        self.in_ep = in_addr & 0x0f
        self.transfer(0, b'', struct.pack('<BBHHH', 0, 9, 1, 0, 0))
        if not disks:
            assert config[4] == 1
            return
        if adb:
            assert config[2:5] == bytes((55, 0, 2)), config
            assert config[34:40] == bytes((1, 0, 2, 0xff, 0x42, 1)), config
            self.adb_out, self.adb_in = config[43], config[50] & 15
            assert (self.adb_out, self.adb_in) == (4, 3)
        self.max_lun = self.transfer(0, 1, struct.pack('<BBHHH', 0xa1, 0xfe, 0, 0, 1))[0]

    def read(self, n):
        # With a timeout set, recv() returns what is there, MSG_WAITALL or not.
        data = b''
        while len(data) < n:
            part = self.sock.recv(n - len(data))
            assert part, 'USB/IP connection closed'
            data += part
        return data

    def transfer(self, ep, data, setup=b''):
        self.seq += 1
        incoming = isinstance(data, int)
        n = data if incoming else len(data)
        header = struct.pack('!10I8s', 1, self.seq, self.device, incoming, ep, 0, n, 0, 0, 0, setup)
        self.sock.sendall(header if incoming else header + data)
        response = self.read(48)
        assert struct.unpack_from('!II', response) == (3, self.seq)
        status, length = struct.unpack_from('!iI', response, 20)
        assert (status, length) == (0, n), (ep, status, length, n)
        return self.read(n) if incoming else None

    def command(self, lun, cdb, data=0):
        incoming = isinstance(data, int)
        n = data if incoming else len(data)
        tag = self.seq
        self.transfer(self.out_ep, struct.pack('<IIIBBB16s', 0x43425355, tag, n,
                                     0x80 if incoming and n else 0, lun, len(cdb), cdb))
        result = self.transfer(self.in_ep if incoming else self.out_ep, data) if n else None
        status = self.transfer(self.in_ep, 13)
        if status[12] == 1 and cdb[0] != 3:
            sense = self.command(lun, bytes.fromhex('030000001200'), 18)
            raise AssertionError(f'disk {lun} refused {cdb.hex()}: sense {sense.hex()}')
        assert struct.unpack('<IIIB', status) == (0x53425355, tag, 0, 0), (lun, cdb, status)
        return result

    def ready(self, lun):
        """A disk reports that it is becoming ready while the phone lists its files."""
        deadline = time.monotonic() + 30
        while True:
            tag = self.seq
            self.transfer(self.out_ep, struct.pack('<IIIBBB16s', 0x43425355, tag, 0, 0, lun, 6, b''))
            status = self.transfer(self.in_ep, 13)
            if status[12] == 0:
                return
            sense = self.command(lun, bytes.fromhex('030000001200'), 18)
            assert (sense[2], sense[12], sense[13]) == (2, 4, 1), sense
            assert time.monotonic() < deadline, f'disk {lun} not ready'
            time.sleep(0.1)


# The disks are in the order of every list of drives: the phone's own, then the card (platform/paths.h).
DATA = 0


def card_lun(host):
    return host.max_lun


def write_file(host, lun, name, eject=True, filename=None, attributes=32):
    def read(lba, blocks=1):
        return bytearray(host.command(lun, struct.pack('>BBIBHB', 0x28, 0, lba, 0, blocks, 0),
                                      512 * blocks))

    def write(lba, data):
        host.command(lun, struct.pack('>BBIBHB', 0x2a, 0, lba, 0, len(data) // 512, 0), data)

    inquiry = host.command(lun, bytes.fromhex('120000002400'), 36)
    assert inquiry[16:32].rstrip() == name
    host.ready(lun)
    mode = host.command(lun, bytes.fromhex('1a003f000400'), 4)
    assert not mode[2] & 128, f'{name!r} is write protected'
    size = host.command(lun, bytes.fromhex('25000000000000000000'), 8)
    last, block = struct.unpack('>II', size)
    assert block == 512 and last >= 8191
    boot = read(0)
    assert boot[510:] == b'\x55\xaa'
    bps, cluster, reserved, copies, entries = struct.unpack_from('<HBHBH', boot, 11)
    fat_size, = struct.unpack_from('<H', boot, 22)
    root = reserved + copies * fat_size
    first = root + (entries * 32 + 511) // 512
    assert bps == 512 and 4085 <= (last + 1 - first) // cluster < 65525
    # Cross the transport buffer boundary and compare the same FAT sectors
    # in one long read and in separate commands.
    assert read(reserved, 16) == b''.join(read(reserved + i) for i in range(16))
    # Use one free FAT16 cluster, preserving the rest of each sector.
    for sector in range(fat_size):
        fat = read(reserved + sector)
        index = next((i for i in range(256) if fat[i * 2:i * 2 + 2] == bytes(2)), None)
        if index is not None:
            break
    assert index is not None
    number = sector * 256 + index
    lba = first + (number - 2) * cluster
    content = b'usb write test\n'
    write(lba, content.ljust(512, b'\0'))
    fat[2 * index:2 * index + 2] = b'\xff\xff'
    for copy in range(copies):
        write(reserved + copy * fat_size + sector, fat)
    for offset in range(0, entries // 16, 2):
        directory = read(root + offset, 2)
        slot = next((i for i in range(0, len(directory), 32) if directory[i] in (0, 0xe5)), None)
        if slot is not None:
            break
    assert slot is not None
    filename = filename or (b'USBTEST TXT' if eject else b'UNPLUG  TXT')
    struct.pack_into('<11sB14xHI', directory, slot, filename, attributes, number, len(content))
    write(root + offset, directory)
    if not eject:
        return
    host.command(lun, bytes.fromhex('35000000000000000000'))
    assert read(lba).startswith(content)
    host.command(lun, bytes.fromhex('1b0000000200'))
    print(f'usb: {name.decode()} {last + 1} sectors, write, sync, read and eject passed')


def connect_obex(port):
    assert b'OK' in port.at('AT^SQWE=3')
    request = bytes.fromhex('10004006') + obex_test.header(0x46, obex_test.FLEXMEM)
    assert port.obex(obex_test.packet(0x80, request))[0] == 0xA0
    assert obex_test.info(port, 1) > 0


def saved_log(phone):
    pos = len(phone.serial())
    subprocess.run([sys.executable, ROOT / 'tools/emu/emu.py', 'serial', phone.name, '--send',
                    'cat /data/fw89var/logs/dmesg.log\\r'], check=True, stdout=subprocess.DEVNULL)
    phone.ls('/')
    return phone.serial()[pos:]


def disk_start(host, lun):
    """The first 512 KiB, which hold every file of the test's nearly empty /data."""
    return b''.join(host.command(lun, struct.pack('>BBIBHB', 0x28, 0, lba, 0, 64, 0), 64 * 512)
                    for lba in range(0, 1024, 64))


def short_entry(listing, name):
    """Offset of the short directory entry behind NAME's long one."""
    for at in range(0, len(listing) - 64, 32):
        n = listing[at] & 0x1f
        if not listing[at] & 0x40 or listing[at + 11] != 15 or not 0 < n <= 20:
            continue
        parts = [listing[i:i + 32] for i in range(at, at + n * 32, 32)]
        text = b''.join(p[1:11] + p[14:26] + p[28:32] for p in reversed(parts))
        if text.decode('utf-16-le', 'replace').split('\0')[0].lower() == name:
            return at + n * 32
    raise AssertionError(f'{name} is not listed')


def usb_ip_port(name):
    log = (emu.rundir(name) / 'emu.log').read_text(errors='replace')
    return int(re.search(r'USB/IP listening on 127\.0\.0\.1:(\d+)', log)[1])


def console(phone, command):
    subprocess.run([sys.executable, ROOT / 'tools/emu/emu.py', 'serial', phone.name, '--send',
                    command + '\\r'], check=True, stdout=subprocess.DEVNULL)


def check_both(phone, port, connector, card):
    """The phone goes on writing to /data. A file both sides change is kept twice, and one the PC
    marks read-only is write-protected."""
    console(phone, 'fw89 test-cfg trace=1')
    console(phone, 'echo old > /data/replace.txt')
    pos = len(phone.serial())
    emu.monitor(phone.name, connector + 'usb-cable')
    host = Host(port)
    try:
        host.ready(DATA)
        # A crash report doesn't wait for the PC to let go of the drive.
        start = len(phone.serial())
        console(phone, 'fw89 logs assert')
        phone.wait(start, r'logs: assert 0')
        report = phone.wait(start, r'logs: crash report (/data/fw89var/logs)/(crash-\d+\.log): asserting')
        assert 'usb: detached' not in phone.serial()[start:]
        console(phone, 'echo newer > /data/replace.txt')
        console(phone, 'echo phone > /data/both.txt')
        console(phone, 'echo added > /data/added.txt')
        console(phone, 'rm /data/unplug.txt')
        # Only a scan of the music brings it back. A card back from USB starts one of its own.
        index = '/data/fw89var/cache/mediad'
        if not card:
            console(phone, f'rm {index}/library.idx')
        emu.phone_sleep(phone.name, 2)
        assert card or 'library.idx' not in phone.ls(index)
        files = {k.lower(): v for k, v in phone.ls('/data').items()}
        assert files.get('replace.txt') == 6 and files.get('added.txt') == 6, files
        assert 'unplug.txt' not in files and not any(k.startswith('.fw89-') for k in files), files
        write_file(host, DATA, b'data', filename=b'BOTH    TXT', attributes=33)
        emu.monitor(phone.name, connector + 'data-cable')
        phone.wait(pos, 'usb: detached')
    finally:
        host.sock.close()
    pos += phone.wait(pos, 'ui: error The PC changed a file').end()
    console(phone, 'echo refused > /data/both.txt')
    keys = role_keys(phone.a.board)
    for _ in range(3):  # with the screen off a key only lights it
        emu.key(phone.name, keys['center'])
        emu.phone_sleep(phone.name, 1)
        if '+error' not in phone.serial()[pos:].rpartition('ui: shown ')[2].split('\n')[0]:
            break
    files = {k.lower(): v for k, v in phone.ls('/data').items()}
    assert files.get('both.txt') == 15 and files.get('both (phone).txt') == 6, files
    assert files.get('replace.txt') == 6 and files.get('added.txt') == 6, files
    assert 'unplug.txt' not in files and not any(k.startswith('.fw89-') for k in files), files
    assert phone.ls(report[1]).get(report[2]), 'the crash report is gone'
    console(phone, f'rm {report[1]}/{report[2]}')
    deadline = emu.PhoneDeadline(phone.name, 30)
    while 'library.idx' not in phone.ls(index):
        assert not deadline.expired(), 'the music was not scanned'
        emu.phone_sleep(phone.name, 1)
    pos = len(phone.serial())
    emu.monitor(phone.name, connector + 'usb-cable')
    host = Host(port)
    try:
        host.ready(DATA)
        listing = disk_start(host, DATA)
        marks = {name: listing[short_entry(listing, name) + 11] & 1 for name in ('both.txt', 'both (phone).txt')}
        assert marks == {'both.txt': 1, 'both (phone).txt': 0}, marks
        host.command(DATA, bytes.fromhex('1b0000000200'))
        emu.monitor(phone.name, connector + 'data-cable')
        phone.wait(pos, 'usb: detached')
    finally:
        host.sock.close()
    print('usb: the phone wrote to /data during the connection')


def last_lun(phone, card):
    """The card's disk comes last. A phone with a slot has it without a card too."""
    return int(card is not None or phone.a.board in CARD_SLOT)


def check_disks(phone, port, card):
    host = Host(port)
    try:
        phone.wait(0, 'usb: host configured')
        assert host.max_lun == last_lun(phone, card)
        if card:
            write_file(host, card_lun(host), b'SDCARD')
        write_file(host, DATA, b'data')
    finally:
        host.sock.close()


def check_uart_loopback(phone, connector, card):
    """The connector model follows TX at GPIO level. Return the terminal echo at byte level too."""
    port = obex_test.Port(phone.run_dir / 'serial.pty')
    try:
        port.read(0.1)
        emu.monitor(phone.name, connector + 'usb-cable')
        deadline = emu.PhoneDeadline(phone.name, 4)
        count = 0
        port.write(b'~')
        while not deadline.expired():
            if b'~' not in port.read(1, lambda data: b'~' in data):
                break
            count += 1
            time.sleep(0.025)
            port.write(b'~')
        assert count >= 3, f'no terminal loopback ({count} characters)'
        assert not deadline.expired(), 'UART echo kept USB waiting'
        phone.wait(0, 'usb: pull-up requested')
        check_disks(phone, usb_ip_port(phone.name), card)
        print(f'usb: terminal loopback stopped after {count} echoes')
    finally:
        port.close()


def check_uart_swap(phone, connector, card):
    """A powered serial cable keeps the serial port, and a USB cable after it gets the disks."""
    old = phone.a.board in OLD_CONNECTOR
    # The virtual UART answers even with the switch off. Check the pin trace too.
    port = obex_test.Port(phone.run_dir / 'serial.pty')
    try:
        pos = len(phone.serial())
        port.write(b'fw89 powerd fake-charger usb\r')
        phone.wait(pos, 'powerd: fake-charger 0')
        phone.wait(pos, 'charger=usb')
        probe = 'usb: a serial cable with power, not taken'
        if not old:
            phone.wait(pos, probe)
        emu.phone_sleep(phone.name, 2)
        assert 'usb: pull-up requested' not in phone.serial()
        # The old connector's phones know their cables by levels alone. The others ask once, while the line is quiet.
        asked = phone.serial().count(probe)
        assert asked == (0 if old else 1), asked
        pos = len(phone.serial())
        # A low RX alone can mean the data cable has just been removed.
        emu.monitor(phone.name, connector + 'none')
        emu.phone_sleep(phone.name, 1)
        emu.monitor(phone.name, connector + 'data-cable')
        assert 'usb: pull-up requested' not in phone.serial()
        # Simulate low samples during serial traffic. The virtual UART and
        # connector levels can be driven independently in this test.
        emu.monitor(phone.name, connector + 'usb-cable')
        end = emu.PhoneDeadline(phone.name, 0.6)
        while not end.expired():
            port.write(b'\r')
            emu.phone_sleep(phone.name, 0.04)
        emu.monitor(phone.name, connector + 'data-cable')
        if not old:
            phone.wait(pos, probe)
        emu.phone_sleep(phone.name, 2)
        assert 'usb: pull-up requested' not in phone.serial()
        # Another cable, another question.
        asked = phone.serial().count(probe)
        assert asked == (0 if old else 2), asked
        connect_obex(port)
        # Keep VBUS asserted across the swap. Only the connector lines change.
        emu.monitor(phone.name, connector + 'usb-cable')
        check_disks(phone, usb_ip_port(phone.name), card)
        # Release the test override via the virtual console while native VBUS is high.
        pos = len(phone.serial())
        port.write(b'fw89 powerd fake-charger off\r')
        phone.wait(pos, 'powerd: fake-charger 0')
        emu.monitor(phone.name, connector + 'data-cable')
        phone.wait(pos, 'usb: detached')
        assert b'OK' in port.at('AT')
        connect_obex(port)
        assert port.obex(obex_test.packet(0x81))[0] == 0xA0
        print('usb: powered UART and interrupted OBEX reconnect passed')
    finally:
        port.close()


def check_attach(trace, board):
    """The stock's connector order (doc/hw/usb.md): the pull-up last, onto a line cut off from the UART."""
    # Check actual writes, including transitions between the two idle reports.
    # The emulator synthesizes J even with no host, so J is not an assertion.
    writes = []
    pins = []
    registers = ('GPIO_PIN53_SERIAL_EN', 'USB_CLC', 'USB_CFG', 'USB_CONTROL', 'PMIC_SUPPLY_ENABLE_2')
    dcd = 'GPIO_PIN15_AC_DCD'
    pattern = re.compile(r'WRITE\[\d+\] [0-9A-F]+: ([0-9A-F]+) \((' +
                         '|'.join((*registers, dcd)) + r')\)')
    with trace.open() as stream:
        for line in stream:
            match = pattern.search(line.replace('PIN53_USB_SWITCH_EN', 'PIN53_SERIAL_EN'))  # the SGOLD bsp's name
            if match:
                write = (match[2], int(match[1], 16))
                if write[0] != dcd:
                    writes.append(write)
                if write[0] in (dcd, 'GPIO_PIN53_SERIAL_EN'):
                    pins.append(write)
    if board in SGOLD:
        # The light's step-up is another bit of the register, written in between.
        writes = [(reg, value & ~4 if reg == 'PMIC_SUPPLY_ENABLE_2' else value) for reg, value in writes]
        # The console selects the serial cable before USB saves the switch.
        assert writes[0] == ('GPIO_PIN53_SERIAL_EN', 0x700), writes
        first = writes.index(('USB_CLC', 0x100)) - 1
        assert set(writes[:first]) <= {('PMIC_SUPPLY_ENABLE_2', 9), ('GPIO_PIN53_SERIAL_EN', 0x700)}, writes
        writes = [w for i, w in enumerate(writes[first:]) if i == 0 or w != writes[first + i - 1]]
    if board not in OLD_CONNECTOR:
        # E71 keeps VBOOST enabled across the pull-up (doc/hw/usb.md).
        supply = 0x0f if board == 'e71' else 0x0b
        up = writes.index(('PMIC_SUPPLY_ENABLE_2', supply))
        if board == 'e71':
            assert ('PMIC_SUPPLY_ENABLE_2', 0x0d) in writes[:up], writes
            assert ('PMIC_SUPPLY_ENABLE_2', 0x0d) in writes[up + 1:], writes
        assert writes[up - 4:up] == [('USB_CLC', 0x100), ('GPIO_PIN53_SERIAL_EN', 0x500),
                                     ('USB_CFG', 3), ('USB_CONTROL', 1)], writes
        return
    assert writes == [
        *([] if board in SGOLD else [('PMIC_SUPPLY_ENABLE_2', 0x09)]), ('GPIO_PIN53_SERIAL_EN', 0x700),
        ('USB_CLC', 0x100), ('GPIO_PIN53_SERIAL_EN', 0x500),
        ('USB_CFG', 1 if board in SGOLD else 3), ('USB_CONTROL', 1), ('PMIC_SUPPLY_ENABLE_2', 0x0b),
        ('PMIC_SUPPLY_ENABLE_2', 0x09), ('USB_CFG', 0), ('USB_CONTROL', 0),
        ('GPIO_PIN53_SERIAL_EN', 0x700 if board in SGOLD else 0xa300),
    ], writes
    # The stock's order: DCD low, high, then the switch. An input again before the UART returns.
    switch = pins.index(('GPIO_PIN53_SERIAL_EN', 0x500))
    assert pins[switch - 2:switch] == [(dcd, 0x500), (dcd, 0x700)], pins
    assert not pins[switch + 1][1] & 0x400 and pins[switch + 1][0] == dcd, pins


def check_app(phone, port, connector):
    """The phone's USB screen: Sync now connects again, disk sharing can stop independently."""
    keys = role_keys(phone.a.board)
    pos = len(phone.serial())
    subprocess.run([sys.executable, ROOT / 'tools/emu/emu.py', 'serial', phone.name, '--send',
                    'fw89 test-cfg trace=1\\r'], check=True, stdout=subprocess.DEVNULL)
    emu.monitor(phone.name, connector + 'usb-cable')
    host = Host(port)
    host.ready(DATA)
    phone.wait(pos, 'ui: shown usb/usb')
    write_file(host, DATA, b'data', eject=False, filename=b'SYNCED  TXT')
    # Back on the idle screen the app goes on, and the switcher has it.
    emu.key(phone.name, keys['soft_right'])
    phone.wait(pos, 'ui: shown home')
    emu.key(phone.name, keys.get('app_switcher') or keys['end'])
    pos = len(phone.serial())
    emu.key(phone.name, keys['center'])
    phone.wait(pos, 'ui: shown usb/usb')
    emu.key(phone.name, keys['down'])
    emu.key(phone.name, keys['down'])
    emu.key(phone.name, keys['center'])
    pos += phone.wait(pos, 'usb: data saved').end()
    pos += phone.wait(pos, 'usb: detached').end()
    host.sock.close()
    host = Host(port)
    try:
        host.ready(DATA)
        assert 'SYNCE'.encode('utf-16-le') in disk_start(host, DATA)
        emu.phone_sleep(phone.name, 1)
        pos = len(phone.serial())
        emu.key(phone.name, keys['up'])
        emu.key(phone.name, keys['center'])
        phone.wait(pos, 'usb: detached')
    finally:
        host.sock.close()
    emu.phone_sleep(phone.name, 4)
    phone.wait(pos, 'usb: ADB attached')
    assert {k.lower() for k in phone.ls('/data')} >= {'synced.txt', 'usbtest.txt'}
    pos = len(phone.serial())
    emu.monitor(phone.name, connector + 'data-cable')
    emu.phone_sleep(phone.name, 2)
    emu.monitor(phone.name, connector + 'usb-cable')
    phone.wait(pos, 'usb: ADB attached')
    host = Host(port, disks=False)
    try:
        phone.wait(pos, 'ui: shown usb/usb')
        emu.phone_sleep(phone.name, 1)
        pos = len(phone.serial())
        emu.key(phone.name, keys['down'])
        emu.key(phone.name, keys['center'])
        phone.wait(pos, 'usb: detached')
    finally:
        host.sock.close()
    # Change ADB with the phone keys. The storage disk must return in both configurations.
    for step, interfaces in enumerate((2, 1, 2)):
        host = Host(port, adb=interfaces == 2)
        try:
            assert host.interfaces == interfaces
            host.ready(DATA)
            emu.phone_sleep(phone.name, 1)
            pos = len(phone.serial())
            if step == 2:
                emu.monitor(phone.name, connector + 'data-cable')
            else:
                if step == 0:  # The list keeps focus on ADB after reconnecting.
                    emu.key(phone.name, keys['up'])
                emu.key(phone.name, keys['center'])
            phone.wait(pos, 'usb: detached')
        finally:
            host.sock.close()
    print('usb: Sync now, ADB alone and sharing again on the phone passed')


def lend_card(phone, port, connector, name, safely=False):
    """A PC gets the card to write, and puts the file NAME on it."""
    pos = len(phone.serial())
    emu.monitor(phone.name, connector + 'usb-cable')
    host = Host(port)
    lun = card_lun(host)
    host.ready(lun)
    assert not host.command(lun, bytes.fromhex('1a003f000400'), 4)[2] & 0x80, 'card read-only'
    write_file(host, lun, b'SDCARD', eject=False, filename=name)
    if safely:
        try:
            host.transfer(0, b'', struct.pack('<BBHHH', 0, 9, 0, 0, 0))
        except (AssertionError, ConnectionError):
            pass  # the phone can detach before the emulator has sent the answer
    else:
        emu.monitor(phone.name, connector + 'data-cable')
    phone.wait(pos, 'usb: detached')
    host.sock.close()
    if safely:
        assert 'storaged: mounted /card' in phone.serial()[pos:]
        emu.monitor(phone.name, connector + 'data-cable')
        emu.phone_sleep(phone.name, 0.5)


def check_card(phone, port, connector):
    """The card returns after a PC's "Safely remove" with the cable in, and the next PC gets it to
    write while mediad is still in its folders, while a song plays or is paused, whoever opened
    it, while Pictures shows an animation and while the viewer has a text of it."""
    for i, name in enumerate((b'REMOVED TXT', b'SCANNED TXT', b'PLAYED  TXT')):
        if i == 2:
            # The player has this song and the next open.
            emu.phone_sleep(phone.name, 15)
            console(phone, 'fw89 media all 0')
            emu.phone_sleep(phone.name, 6)
        lend_card(phone, port, connector, name, safely=not i)
    files = {k.lower(): v for k, v in phone.ls('/card').items()}
    assert all(files.get(n) == 15 for n in ('removed.txt', 'scanned.txt', 'played.txt')), files
    pos = len(phone.serial())
    console(phone, 'fw89 media now')
    now = phone.wait(pos, r'media: now [^\r\n]*position=\d+ ')[0]
    assert 'track=-1' not in now and int(re.search(r'position=(\d+)', now)[1]) > 1000, now
    print('usb: the card is back after a safe removal and goes to the PC during a scan')
    # Another client's song, as Files and Music's folders open them: mediad doesn't know its path.
    for command, name in (('', b'ALONE   TXT'), ('fw89 audio pause', b'PAUSED  TXT')):
        emu.phone_sleep(phone.name, 10)
        pos = len(phone.serial())
        console(phone, 'fw89 audio play /card/Songs/0.mp3')
        phone.wait(pos, r'audio: play 0\r?\n')
        emu.phone_sleep(phone.name, 2)
        if command:
            console(phone, command)
            phone.wait(pos, r'audio: pause 0\r?\n')
        lend_card(phone, port, connector, name)
        pos = len(phone.serial())
        console(phone, 'fw89 audio status')
        phone.wait(pos, r'audio: status state=stopped ')
    emu.phone_sleep(phone.name, 5)
    console(phone, 'fw89 pictures open /card/spinner.gif')
    emu.phone_sleep(phone.name, 5)
    pos = len(phone.serial())
    console(phone, 'fw89 pictures state')
    phone.wait(pos, r'pictures: spinner\.gif [^\r\n]* err 0 ')
    lend_card(phone, port, connector, b'PICTURE TXT')
    emu.phone_sleep(phone.name, 5)
    console(phone, 'fw89 viewer open /card/text.txt')
    emu.phone_sleep(phone.name, 2)
    keys = role_keys(phone.a.board)

    def viewer():
        pos = len(phone.serial())
        console(phone, 'fw89 viewer state')
        return phone.wait(pos, r'viewer: text\.txt text [^\r\n]* size (\d+) top (\d+) [^\r\n]* err 0 ')

    for _ in range(2):  # with the screen off a key only lights it
        emu.key(phone.name, keys['right'])
        emu.phone_sleep(phone.name, 1)
        before = viewer()
        if int(before[2]) > 0:
            break
    assert int(before[2]) > 0, before[0]
    lend_card(phone, port, connector, b'VIEWER  TXT')
    emu.phone_sleep(phone.name, 2)
    after = viewer()
    assert (after[1], after[2]) == (before[1], before[2]), (before[0], after[0])
    files = {k.lower(): v for k, v in phone.ls('/card').items()}
    assert all(files.get(n) == 15 for n in ('alone.txt', 'paused.txt', 'picture.txt', 'viewer.txt')), files
    print('usb: the card goes to the PC from a song played alone, an animation and a text')


def run(a, flash, card):
    phone = Phone(a, flash)
    ports = os.openpty() if a.serial_usb else ()
    try:
        emu.start(a.name, a.device, flash, serial=True, sdcard=card,
                  accessory='data-cable', usb_ip=None if a.no_host or ports else '127.0.0.1:0',
                  **(dict(rw=True, sim=emu.sim_args('none')) if a.board in SGOLD else {}),
                  usb_serial=os.ttyname(ports[1]) if ports else None,
                  trace_io='GPIO,USB,PMIC' if a.no_host or a.uart_swap else None)
        phone.wait(0, 'fw89_main: ui 0')
        connector = 'qom-set /machine/peripheral/IO_CONNECTOR accessory '
        if a.uart_loopback:
            check_uart_loopback(phone, connector, card)
            return
        if a.uart_swap:
            check_uart_swap(phone, connector, card)
            return
        emu.monitor(a.name, connector + 'usb-cable')
        pos = phone.wait(0, 'usb: pull-up requested').end()
        serial = phone.serial()[:pos]
        clock = re.search(r'usb: clock osc=([0-9a-f]+) con0=([0-9a-f]+) con2=([0-9a-f]+) '
                          r'clc=([0-9a-f]+) ctrl=([0-9a-f]+) cfg=([0-9a-f]+)\b', serial)
        assert clock, 'missing USB clock diagnostic before pull-up'
        osc, con0, con2, clc, ctrl, cfg = (int(value, 16) for value in clock.groups())
        assert (clc, ctrl, cfg) == (0x100, 1, 1 if a.board in SGOLD else 3), clock[0]
        if a.board in SGOLD:
            # USB sets phase 4's divider, power and bypass bits, and the CLK48M mux (doc/hw/usb.md).
            # The CPU governor programs its own phase 2 divider at 208 MHz.
            assert con0 >> 24 == 0x22, clock[0]
            assert osc & 0x1010 == 0x1010 and con2 & 0xc000 == 0x8000, clock[0]
        else:
            phase = 0x1120080b if a.board in ('s75', 's68', 'c81') else 0x2220080b
            assert con0 == phase, clock[0]
        if a.board == 's75':
            # Bit 9 reads the live pin level in input mode.
            assert re.search(r'usb: serial=a300->500 rx=8[13]00 tx=[13]00 cts=8[13]00 rts=(?:20)?3\b',
                             serial)
        if ports:
            # The virtual serial host configures the device before looking
            # for a modem interface. Storage itself is tested over USB/IP.
            pos = phone.wait(0, r'usb: data [1-9][0-9]* sectors', 30).end()
            assert re.search(r'usb: configured .*setup=(?!ffff)[0-9a-f]{4}', phone.serial()[:pos])
            seen = re.search(r'usb: history( .*) changes=\d+ reset=(\d+) setup=(\d+) supply=0[bf] read=0',
                             phone.serial()[:pos])
            assert seen and ':J' in seen[1] and int(seen[2]) <= int(seen[3]), seen
            emu.monitor(a.name, connector + 'data-cable')
            phone.wait(pos, 'usb: detached')
            print('usb: serial host configured the storage device and detached')
            return
        if a.no_host:
            if a.board in OLD_CONNECTOR:
                for _ in range(2):
                    pos += phone.wait(pos, rf'usb: waiting .*supply=0[bf] read=0 pin=500 cfg={cfg}', 30).end()
            else:
                pos += phone.wait(pos, 'usb: retry attach', 30).end()
                phone.wait(pos, 'usb: waiting', 30)
            emu.monitor(a.name, connector + 'data-cable')
            phone.wait(pos, 'usb: detached')
            assert phone.serial().count('usb: retry attach') == (0 if a.board in OLD_CONNECTOR else 1)
            assert 'usb: host configured' not in phone.serial()
            if a.board in OLD_CONNECTOR:
                # Still sampled after the second idle report, with the pull-up requested.
                assert re.search(r'usb: history \d+:.* changes=[1-9]\d* reset=-?\d+ setup=-1 '
                                 r'supply=0[bf] read=0', phone.serial())
            print('usb: idle cable handling and detach passed')
            return
        port = usb_ip_port(a.name)
        check_disks(phone, port, card)
        # Eject ends sharing while ADB reconnects on its own.
        ended = phone.wait(0, 'usb: detached').end()
        emu.phone_sleep(a.name, 3)
        phone.wait(ended, 'usb: ADB attached')
        emu.monitor(a.name, connector + 'data-cable')
        emu.phone_sleep(a.name, 1)
        for path in (('/card', '/data') if card else ('/data',)):
            files = {k.lower(): v for k, v in phone.ls(path).items()}
            assert files.get('usbtest.txt') == 15, (path, files)
        # Well before the log writer's own next try, 30 s after one that found /data held.
        log = saved_log(phone)
        # The telephony stack's lines can land inside "usb: host configured".
        assert 'usb: configured ms=' in log and 'usb: detached' in log, log[-600:]
        # A second cable insertion must start a new session. Unplug while
        # the FAT changes are still buffered, without a SCSI cache flush.
        pos = len(phone.serial())
        emu.monitor(a.name, connector + 'usb-cable')
        host = Host(port)
        try:
            host.ready(DATA)
            assert disk_start(host, DATA).count(b'usb: host configured') == 2
            write_file(host, DATA, b'data', eject=False)
            emu.monitor(a.name, connector + 'data-cable')
        finally:
            host.sock.close()
        phone.wait(pos, 'usb: detached')
        files = {k.lower(): v for k, v in phone.ls('/data').items()}
        assert files.get('unplug.txt') == 15 and files.get('usbtest.txt') == 15
        print('usb: reconnect and unplug without eject passed')
        print('usb: the log is saved at every hand-over')
        check_both(phone, port, connector, card)
        check_app(phone, port, connector)
        if card:
            check_card(phone, port, connector)
    finally:
        emu.stop(a.name, quiet=True)
        for fd in ports:
            os.close(fd)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--board', required=True)
    parser.add_argument('--phone', help="with --board s66: another SGOLD phone, on its own stock")
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--card', action='store_true',
                        help='with a card on an SGOLD phone, for an emulator that has its card controller')
    host = parser.add_mutually_exclusive_group()
    host.add_argument('--serial-usb', action='store_true', help='check configuration with --serial USB=<pty>')
    host.add_argument('--no-host', action='store_true', help='exercise attachment without USB/IP')
    host.add_argument('--uart-loopback', action='store_true', help='return terminal echo while a USB cable is plugged in')
    host.add_argument('--uart-swap', action='store_true', help='exercise OBEX on a powered serial cable and across a USB swap')
    a = parser.parse_args()
    if not a.no_build:
        subprocess.run(FW89 + ['build', '--board', 'sgold' if a.board in SGOLD else a.board],
                       check=True)
    if a.phone:
        a.board = a.phone
        if not os.environ.get('FW89_FULLFLASH_' + a.board.upper()):
            print(f'skipped: FW89_FULLFLASH_{a.board.upper()} not set')
            sys.exit(77)
    out = ROOT / 'build' / a.board
    fmap = out / 'gen/flashmap.json'
    with tempfile.TemporaryDirectory(prefix=a.name, dir=ROOT / 'build') as work:
        flash = Path(work) / 'flash.bin'
        a.device = stock_accessory.device_of(a.board, work)
        card = None
        if a.board != 's68' and (a.board not in SGOLD or a.card):
            card = Path(work) / 'card.img'
            subprocess.run(['mkfs.fat', '-F', '16', '-C', card, '16384'], check=True)
            songs = Path(work) / 'Songs'
            songs.mkdir()
            (songs / '0.mp3').write_bytes((b'\xff\xfb\x90\0' + bytes(413)) * 2000)
            (songs / '1.mp3').write_bytes((b'\xff\xfb\x90\0' + bytes(413)) * 2000)
            text = Path(work) / 'text.txt'
            text.write_text(''.join(f'line {i}\n' for i in range(200)))
            for i in range(250):
                (songs / f'song{i}.mp3').write_bytes(b'\xff\xfb\x90\0' + bytes(413))
            subprocess.run(['mcopy', '-s', '-i', card, songs, text,
                            ROOT / 'test/ui/pictures/spinner.gif', '::/'], check=True)
        base = os.environ['FW89_FULLFLASH_' + a.board.upper()]
        if a.board in SGOLD:
            make_flash(a.board, base, flash, disk=True,
                       apps=[f'{n}.elf' for n in ('music', 'pictures', 'viewer')] if a.card else ())
        else:
            subprocess.run([FW89IMG, 'build-flash', '--flashmap', fmap, '--base', base,
                            '--image', out / f'fw89-{a.board}.img', '--out', flash,
                            *data_image.args(a.board, fmap)], check=True)
            data_image.install_default_packages(a.board, flash, fmap)
        run(a, flash, card)
        if a.no_host or a.uart_swap:
            check_attach(emu.rundir(a.name) / 'trace.log', a.board)
    print(f'PASS {a.board}: USB storage')


if __name__ == '__main__':
    main()
