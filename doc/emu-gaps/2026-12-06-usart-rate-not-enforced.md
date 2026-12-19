# The USART's baud rate never has to match the host's

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the USART model still ignores the rate (source). Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task H1 (first hardware run)
- Status: open

## What happens

`qemu/hw/arm/pmb887x/usart.c` computes the rate from BG and FDV (`usart_get_baud_rate()`, lines
122-144) only to time bytes. The serial backend passes every byte whatever rate the phone and the
host have set. A rate the host's adapter can't make (the bsp's default 1,625,000 on an FT232R),
a fractional-divider error, or a lost SET_SPEED request (the phone still at 115200, the host at
460800) all work in the emulator.

## What should happen

On hardware both ends must agree within a few per cent. On the owner's S75 with an FT232R,
`boot.sh --speed 921600` failed once in one try and 460800 twice in three; 115200, which sends no
SET_SPEED, never failed ([../hw/uart-boot.md](../hw/uart-boot.md) facts 14-17,
[../hw/s75-hardware-run-1.md](../hw/s75-hardware-run-1.md)).

## Minimal reproducer

```sh
FW89_FULLFLASH_S75=… python3 test/emu/ramboot_test.py --board s75 --payload bare
```

with any `--speed` in `test/emu/ramboot_test.py`'s boot.sh call, for example 1625000 or a rate
the FT232R can't make: it loads every time.

## Effect on FW89

The speed advice in [../ramboot.md](../ramboot.md) and the SET_SPEED race (uart-boot.md fact 17)
can only be checked on hardware.
