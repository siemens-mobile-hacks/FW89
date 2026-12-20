# A remote trxmux address is also used as the local bind address

On pmb887x-emu dd0ab6e4fe, start an EL71 with an isolated Osmocom
network at 192.0.2.2 and the emulator host at 192.0.2.1. With a test
flash at the path below, run

```
python3 tools/emu/emu.py start remote-mux --device siemens-el71 \
    --flash build/run/before.bin --serial --gsm trxmux:192.0.2.2:5750
```

The emulator exits before boot with
`gsm-osmotrx: cannot bind 192.0.2.2:0: Cannot assign requested address`.
In qemu/hw/gsm/gsm-osmotrx.c, gsm_osmotrx_open_socket uses the
configured peer address in the local sockaddr passed to bind as well
as the remote one passed to connect. The mux client needs a local
source address and an independent destination. The ordinary local
127.0.0.1 mux endpoint works. This failure occurs before any handset
radio code runs.
