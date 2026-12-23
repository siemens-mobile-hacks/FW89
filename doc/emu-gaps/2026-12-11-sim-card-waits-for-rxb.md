# The virtual SIM card waits for RXB to be read: a slow reader never overruns

- Phones: all
- Status: open, seen in the source of 631b8405c5

## What happens

`iso7816_card_tx()` (`qemu/hw/smartcard/iso7816.c`) sends the card's next byte only when the
interface's `can_receive` says so, and `sim_can_receive()` (`qemu/hw/ifx/sim/sim.c`) is false while
a received byte waits in RXB. A card answer pauses, byte by byte, until the firmware reads RXB,
however late. The module's overrun path is reachable only from the T=0 engine.

## What should happen

A card sends its bytes at its own pace: one character every 12 ETU or so, about 138 µs after the PPS
at 32 clocks per ETU ([../hw/gsm-l1-calibration.md](../hw/gsm-l1-calibration.md) facts 14–15). ISO
7816 has no flow control; a byte not read before the next one ends is lost, and the module flags an
overrun.

## Minimal reproducer

```sh
tools/emu/haltest.py --board el71 --suite sim --name gap-sim-rxb
```

The suite's "STATUS read after a 10 ms hold-off" reads nothing for 10 ms (about 70 byte times)
before the 26-byte answer. It passes with the interrupt-driven receive, and also with a polled one,
which would lose the answer on hardware.

## Effect on FW89

The emulator can't show that the receive interrupt (`hal/src/sim`) keeps up with a real card while
the reading thread is held off, only that it takes every byte. Only a phone shows overruns.
