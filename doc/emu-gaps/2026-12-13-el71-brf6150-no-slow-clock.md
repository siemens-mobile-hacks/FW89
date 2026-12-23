# The BRF6150 answers HCI without its 32 kHz slow clock

- Phones: el71, e71, s75, s68 (seen on the el71)
- Status: open, seen in the source of 631b8405c5

## What happens

`qemu/hw/bluetooth/brf6150/brf6150.c` has the inputs `NSHUT_DOWN` and `CTS_HCI` and answers H4
commands whether or not the phone supplies the slow clock. With GPIO 61 at its reset state and
`CGU_CON2.CLK32K_EN` clear, discovery, pairing, PAN and HTTP all pass.

## What should happen

The controller stays silent on HCI until CLK32 runs, while still raising RTS. On the owner's EL71
without the clock: reset release, CTS active after 130 ms, HCI Reset sent, then no byte and no
framing or overrun error for 2.5 s (`bluetooth: cmd 0c03 failed -110`, `rx=0`). Stock EL71v45 routes
GPIO 61 to CLK32 (ALT1, 0xA04D65B8, 0.136 s) and sets `CLK32K_EN` (0xA054EAA0) 15 µs before its
reset pulse, and never clears it ([../hw/bluetooth.md](../hw/bluetooth.md)).

## Minimal reproducer

Remove the CLK32 set-up from the Bluetooth power-up (a local edit) and run
`test/emu/bluetooth_test.py --board el71`: it passes; the phone doesn't answer.

## Effect on FW89

Only a phone run proves the slow-clock set-up.
