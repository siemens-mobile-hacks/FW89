# A remote trxmux address is also used as the local bind address

- Phones: all
- Status: open, seen in the source of 631b8405c5

## What happens

`gsm_osmotrx_open_socket` (`qemu/hw/gsm/gsm-osmotrx.c`) uses the configured peer address both in the
local address passed to `bind` and in the remote one passed to `connect`. With the Osmocom network
on another host the emulator exits before boot:
`gsm-osmotrx: cannot bind 192.0.2.2:0: Cannot assign requested address`.

## What should happen

The mux client has a local source address of its own.

## Minimal reproducer

With the network at 192.0.2.2 and the emulator host at 192.0.2.1:

```sh
python3 tools/emu/emu.py start remote-mux --device siemens-el71 --flash <fullflash> --serial --gsm trxmux:192.0.2.2:5750
```

## Effect on FW89

The Osmocom network must run on the emulator's host, or its mux port must be exposed on 127.0.0.1.
