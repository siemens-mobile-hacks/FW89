#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run on the Android tethering phone with Python 3 (e.g. Termux).
Forward one PC's SSH connection to FW89. SSH stays encrypted end to end.
"""
import argparse
import asyncio
from ipaddress import IPv4Address


async def copy(reader, writer):
    while data := await reader.read(32768):
        writer.write(data)
        await writer.drain()
    writer.write_eof()


async def relay(reader, writer, pc, phone):
    remote = None
    try:
        if writer.get_extra_info('peername')[0] != pc:
            return
        peer, remote = await asyncio.wait_for(asyncio.open_connection(phone, 2222), 10)
        await asyncio.gather(copy(reader, remote), copy(peer, writer))
    except (OSError, asyncio.TimeoutError) as error:
        print(f'Connection ended ({error})')
    finally:
        writer.close()
        if remote:
            remote.close()


async def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('android_wifi', type=IPv4Address)
    parser.add_argument('pc_wifi', type=IPv4Address)
    parser.add_argument('fw89_pan', type=IPv4Address)
    args = parser.parse_args()
    for address in vars(args).values():
        if address.is_unspecified or address.is_multicast or address.is_reserved:
            parser.error('Use specific unicast IPv4 addresses')
    if args.android_wifi == args.fw89_pan:
        parser.error('Specify separate Android Wi-Fi and FW89 PAN addresses')

    async def accept(reader, writer):
        await relay(reader, writer, str(args.pc_wifi), str(args.fw89_pan))

    server = await asyncio.start_server(accept, str(args.android_wifi), 2222)
    async with server:
        print(f'On {args.pc_wifi} run ssh -p 2222 fw89@{args.android_wifi}', flush=True)
        await server.serve_forever()


if __name__ == '__main__':
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
