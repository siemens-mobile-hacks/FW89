# The virtual SIM card waits for RXB to be read: a slow reader never overruns

- Phone(s): el71, s75, s68
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: gsm-sim still waits for RXB (source). Filed on /workspace/pmb887x-emu,
  commit ef7555cf19 (qemu 96ef1208ad), binary build-fresh/pmb887x-emu
- Found by: the interrupt-driven SIM receive (D70, "The cap")
- Status: open

## What happens

`qemu/hw/smartcard/iso7816.c` `iso7816_card_tx()` sends the card's next byte only when the
interface's `can_receive` says so, and the SIM module's `sim_can_receive()`
(`qemu/hw/arm/pmb887x/sim.c` line 289) is false while a received byte waits in RXB. A card
answer therefore pauses, byte by byte, until the firmware reads RXB, however late. The
module's overrun path (`sim_receive()`, STAT OVRRUN) is reachable only from the T=0 engine.

## What should happen

A card sends its bytes at its own pace: one character every 12 ETU or so (about 138 µs after
the PPS at 32 clocks per ETU, [../hw/gsm-l1-calibration.md](../hw/gsm-l1-calibration.md)
facts 14-15). The ISO 7816 line has no flow control; a byte not read before the next one ends
is lost, and the module flags an overrun.

## Minimal reproducer

```sh
tools/emu/haltest.py --board el71 --suite sim --name gap-sim-rxb
```
The sim suite's "STATUS read after a 10 ms hold-off" sends a STATUS header and reads nothing for
10 ms (about 70 byte times) before reading the 26-byte answer. It passes with FW89's
interrupt-driven receive, and it also passes with the polled receive of commit e65b329
(`git show e65b329:hal/src/sim/sim.c`): on hardware the polled version would lose the answer.

## Effect on FW89

Nothing works around it. The emulator can't show that the receive interrupt (hal/src/sim) keeps
up with a real card while the reading thread is held off, only that it takes every byte and that
the line works at every cap. The SIM resets seen under the old 52 MHz cap (the AHB at 208 MHz and
the CPU divider / 4, D70) don't recur at the stock's 52 MHz state even with the polled receive and
no lift of the cap (8 of 8 EL71 boots clean, 2026-12-11), so the emulator can't tell the receive
interrupt and the lift apart either. Only the owner's hardware shows the overrun behaviour.
