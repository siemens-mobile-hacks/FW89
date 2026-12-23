# S66: the emulator accepts an I²C register read that the real PMIC bus rejects

- Phones: s66
- Status: open, seen in the source of 631b8405c5 (`qemu/hw/ifx/i2c/i2c-v1.c`)

## What happens

A generic register read on the PMIC bus sends the register with CI=2 and SETBUM, waits for IRQD,
sets SETRSC, writes `ADDRESS | 1` to RTB, then sets CLRTRX, SETSTP and SETACKDIS, acknowledges each
received byte by clearing IRQD and reads RTB after the next IRQD. It doesn't check CO or LRB.

- **Emulator:** the read of register 00 returns FC, and writes with the same sequence succeed.
- **Owner's S66, hwid 333, cable RAM boot at 26 MHz:** every one of 10 attempts failed at the ID
  read, before any write, while in the same boot `s66_transfer()` on the same bus, address and
  register read FC and wrote 07/12/13/14 correctly.
- After several attempts with the generic sequence the next `s66_transfer()` calls failed in the
  `register` phase with `SYSCON=04880012`. The emulator never leaves the bus in a state
  `s66_transfer()` can't recover from.

Which step fails on hardware isn't known.

## What should happen

The emulator rejects what the hardware rejects. The stock's polling transfer (A1131B6C–A1131CC0,
[../hw/pmic-stock-writes.md](../hw/pmic-stock-writes.md)) works on the phone, and so does
`s66_transfer()`, which follows it: it checks CO and LRB after each phase, clears CI before the data
phase and acknowledges a received byte by accessing RTB. Clearing IRQD alone is not the receive
handshake.

## Minimal reproducer

Make the S66 speaker code read the PMIC's ID with the generic sequence above (a local edit), build
an S66 RAM payload and run

```sh
python3 test/emu/sgold_audio.py --board s66 --name s66-generic-i2c --ram --no-build
# emulator: the ID reads FC and the speaker works; hardware: the ID read fails
```

## Effect on FW89

FW89 uses only `s66_transfer()` for the S66's PMIC. The emulator can't catch a regression to the
generic sequence, which on the phone leaves the speaker silent, the switch-off request refused and
possibly the backlight dead for the rest of the session.
