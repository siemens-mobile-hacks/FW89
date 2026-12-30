#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Share this PC's IPv4 connectivity with FW89 over an existing ADB connection."""
import argparse
import ctypes as c
import logging
import os
import select
import socket
import subprocess
import sys
import time

log = logging.getLogger('fw89')
HELLO = b'FW89-INTERNET/1\n'
MAX_FRAME = 1514
POLL_FLAGS = (select.POLLIN, select.POLLOUT, select.POLLPRI, select.POLLERR, select.POLLHUP)


# libslirp's version 1 ABI. Only the shared library is needed on the PC.
class Config(c.Structure):
    _fields_ = [
        ('version', c.c_uint32), ('restricted', c.c_int), ('ipv4', c.c_bool),
        ('network', c.c_uint32), ('mask', c.c_uint32), ('host', c.c_uint32),
        ('ipv6', c.c_bool), ('prefix6', c.c_uint32 * 4), ('bits', c.c_uint8),
        ('host6', c.c_uint32 * 4), ('hostname', c.c_char_p), ('tftp_server', c.c_char_p),
        ('tftp_path', c.c_char_p), ('bootfile', c.c_char_p), ('dhcp', c.c_uint32),
        ('dns', c.c_uint32), ('dns6', c.c_uint32 * 4), ('search', c.c_void_p),
        ('domain', c.c_char_p), ('mtu', c.c_size_t), ('mru', c.c_size_t),
        ('disable_host_loopback', c.c_bool), ('enable_emu', c.c_bool),
    ]


Send = c.CFUNCTYPE(c.c_ssize_t, c.c_void_p, c.c_size_t, c.c_void_p)
Error = c.CFUNCTYPE(None, c.c_char_p, c.c_void_p)
Clock = c.CFUNCTYPE(c.c_int64, c.c_void_p)
Register = c.CFUNCTYPE(None, c.c_int, c.c_void_p)
Notify = c.CFUNCTYPE(None, c.c_void_p)
AddPoll = c.CFUNCTYPE(c.c_int, c.c_int, c.c_int, c.c_void_p)
Revents = c.CFUNCTYPE(c.c_int, c.c_int, c.c_void_p)


class Callbacks(c.Structure):
    _fields_ = [
        ('send', Send), ('error', Error), ('clock', Clock),
        ('timer_new', c.c_void_p), ('timer_free', c.c_void_p), ('timer_mod', c.c_void_p),
        ('register', Register), ('unregister', Register), ('notify', Notify),
    ]


def ipv4(addr):
    return int.from_bytes(socket.inet_aton(addr), sys.byteorder)


class Gateway:
    def __init__(self, allow_host):
        try:
            lib = self.lib = c.CDLL('libslirp.so.0')
        except OSError as exc:
            raise OSError('Install libslirp (Arch/Manjaro: libslirp, Debian: libslirp0)') from exc
        lib.slirp_new.argtypes = [c.POINTER(Config), c.POINTER(Callbacks), c.c_void_p]
        lib.slirp_new.restype = c.c_void_p
        lib.slirp_input.argtypes = [c.c_void_p, c.c_char_p, c.c_int]
        lib.slirp_cleanup.argtypes = [c.c_void_p]
        lib.slirp_pollfds_fill.argtypes = [c.c_void_p, c.POINTER(c.c_uint32), AddPoll, c.c_void_p]
        lib.slirp_pollfds_poll.argtypes = [c.c_void_p, c.c_int, Revents, c.c_void_p]
        for fn in (lib.slirp_input, lib.slirp_cleanup, lib.slirp_pollfds_fill, lib.slirp_pollfds_poll):
            fn.restype = None

        self.out = bytearray()
        config = Config(version=1, ipv4=True, network=ipv4('10.89.0.0'), mask=ipv4('255.255.255.0'),
                        host=ipv4('10.89.0.2'), dhcp=ipv4('10.89.0.15'), dns=ipv4('10.89.0.3'),
                        mtu=1500, mru=1500, disable_host_loopback=not allow_host)
        # Only IPv6 router advertisements need timers. Rebuild the poll set
        # each iteration on this thread, so fd registration and wakeups are no-ops.
        noop = Register(lambda fd, ctx: None)
        self.callbacks = Callbacks(send=Send(self.send),
                                   error=Error(lambda msg, ctx: log.warning('slirp: %s', msg.decode(errors='replace'))),
                                   clock=Clock(lambda ctx: time.monotonic_ns()),
                                   register=noop, unregister=noop, notify=Notify(lambda ctx: None))
        self.ptr = lib.slirp_new(c.byref(config), c.byref(self.callbacks), None)
        if not self.ptr:
            raise OSError('libslirp could not start the IPv4 gateway')

    def close(self):
        self.lib.slirp_cleanup(self.ptr)

    def send(self, data, length, ctx):
        # Never block the network stack behind a slow serial link.
        if 14 <= length <= MAX_FRAME and len(self.out) + length + 2 <= 65536:
            self.out.extend(length.to_bytes(2, 'big'))
            self.out.extend(c.string_at(data, length))
            log.debug('PC -> phone %d bytes', length)
        else:
            log.debug('Dropped %d bytes (invalid size or queue full)', length)
        return length

    def input(self, buf):
        while len(buf) >= 2:
            size = int.from_bytes(buf[:2], 'big')
            if not 14 <= size <= MAX_FRAME:
                raise OSError(f'Invalid frame length from FW89: {size}')
            if len(buf) < size + 2:
                break
            log.debug('phone -> PC %d bytes', size)
            self.lib.slirp_input(self.ptr, bytes(buf[2:size + 2]), size)
            del buf[:size + 2]

    def poll(self, poller, timeout):
        @AddPoll
        def add(fd, events, ctx):
            poller.register(fd, sum(flag for i, flag in enumerate(POLL_FLAGS) if events & (1 << i)))
            return fd

        @Revents
        def ready(fd, ctx):
            events = result.get(fd, 0)
            return sum(1 << i for i, flag in enumerate(POLL_FLAGS) if events & flag)

        delay = c.c_uint32(timeout)
        self.lib.slirp_pollfds_fill(self.ptr, c.byref(delay), add, None)
        result = dict(poller.poll(delay.value))
        self.lib.slirp_pollfds_poll(self.ptr, 0, ready, None)
        return result


def relay(gateway, adb):
    rx, tx = adb.stdout.fileno(), adb.stdin.fileno()
    adb.stdin.write(HELLO)
    buf = bytearray()
    deadline = time.monotonic() + 15
    while len(buf) < len(HELLO):
        if not select.select([rx], [], [], max(0, deadline - time.monotonic()))[0]:
            raise OSError('Timeout waiting for FW89 Internet handshake')
        chunk = os.read(rx, len(HELLO) - len(buf))
        buf.extend(chunk)
        if not chunk or not HELLO.startswith(buf):
            raise OSError('No Internet handshake. Check adb devices and FW89 firmware version.')
    buf.clear()
    log.info('Sharing IPv4 with FW89 (10.89.0.15). Press Ctrl+C to stop.')
    os.set_blocking(tx, False)
    heartbeat = time.monotonic() + 2
    while True:
        poller = select.poll()
        poller.register(rx, select.POLLIN)
        if gateway.out:
            poller.register(tx, select.POLLOUT)
        events = gateway.poll(poller, max(0, int(1000 * (heartbeat - time.monotonic()))))
        if rx in events:
            chunk = os.read(rx, 16384)
            if not chunk:
                raise OSError('FW89 closed the Internet connection')
            buf.extend(chunk)
            gateway.input(buf)
        if tx in events:
            try:
                del gateway.out[:os.write(tx, gateway.out)]
            except BlockingIOError:
                pass
        if time.monotonic() >= heartbeat:
            if not gateway.out:
                gateway.out.extend(b'\0\0')
            heartbeat = time.monotonic() + 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('-s', '--serial', help='ADB device serial or host:port')
    parser.add_argument('--adb', default='adb', help='path to adb executable')
    parser.add_argument('--allow-host', action='store_true', help='allow PC loopback services via 10.89.0.2')
    parser.add_argument('-v', '--verbose', action='store_true', help='show packet sizes')
    args = parser.parse_args()
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO, format='%(message)s')
    cmd = [args.adb]
    if args.serial:
        cmd.extend(['-s', args.serial])
    cmd.extend(['shell', '-T', '-e', 'none', 'fw89', 'adb', 'internet'])
    gateway = Gateway(args.allow_host)
    try:
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as adb:
            try:
                relay(gateway, adb)
            finally:
                adb.stdin.close()
                try:
                    adb.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    adb.kill()
    finally:
        gateway.close()


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        log.info('Stopped sharing.')
    except OSError as exc:
        sys.exit(f'ADB Internet: {exc}')
