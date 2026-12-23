# The USART's baud rate never has to match the host's

- Phones: all
- Status: open, seen in the source of 631b8405c5

## What happens

`qemu/hw/ifx/usart/usart.c` computes the rate from BG and FDV only to time bytes. The serial backend
passes every byte whatever rate the phone and the host have set. A rate the host's adapter can't
make, a fractional-divider error or a lost SET_SPEED request all work in the emulator. The missing
host side and autobauding are in
[2026-12-18-host-serial-speed-not-modelled.md](2026-12-18-host-serial-speed-not-modelled.md).

## What should happen

Both ends must agree within a few per cent. On the owner's S75 with an FT232R,
`boot.sh --speed 921600` failed once in one try and 460800 twice in three; 115200, which sends no
SET_SPEED, never failed ([../hw/uart-boot.md](../hw/uart-boot.md) facts 14–17).

## Minimal reproducer

```sh
FW89_FULLFLASH_S75=… python3 test/emu/ramboot_test.py --board s75 --payload bare
```

with any `--speed` in the test's boot.sh call, for example 1625000: it loads every time.

## Effect on FW89

The speed advice in [../ramboot.md](../ramboot.md) and the SET_SPEED race (uart-boot.md fact 17) can
be checked only on hardware.
